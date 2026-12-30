/*
Closing Time
Copyright (C) 2026 Voidscape Development <Eiondailey@live.com>

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#include "source/GallerySource.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.hpp>
#include <util/platform.h>

#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QStringList>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include "model/EndingAction.hpp"
#include "util/NaturalOrder.hpp"

/*
 * How it is put together.
 *
 * Two private transitions, Show and Hide, each Cut, Fade or a copy of one of the scene transitions
 * set up in OBS. Show takes whatever is up to the item a cue names; Hide takes it to nothing. One of
 * the two is on screen at a time (`cur`), and when a cue needs the other, what the first is showing
 * is handed over before the second starts. Both stay active children throughout, so an item passed
 * between them is never deactivated on the way.
 *
 * An item is a private image or media source made when it is cued and let go of once it is off
 * screen -- the transition holds it for as long as it draws it.
 *
 * Audio: a source that mixes its children (OBS_SOURCE_COMPOSITE) gets no fader in the mixer, so the
 * gallery is an ordinary audio source instead. A video item is kept out of the mix itself, its
 * samples are tapped as they are decoded, and the gallery passes them on as its own, faded in and
 * out alongside the picture.
 *
 * Two videos can be heard at once -- the one up and the one it replaced, fading out under it -- and
 * they arrive in chunks of their own, on threads of their own. Each is queued, and what both have
 * is summed and passed on under the newer one's timestamps. Nothing waits unless both are actually
 * delivering, so a video on its own goes straight through, and during a crossfade the newer one is
 * held for less than one chunk of the older.
 */

namespace closingtime {

namespace {

const QSet<QString> kImages = {"png", "jpg", "jpeg", "gif", "bmp", "tga", "psd", "webp", "jxr"};
const QSet<QString> kVideos = {"mp4", "mov", "mkv", "webm", "m4v", "avi", "flv", "ts", "mpg", "mpeg", "wmv"};

QString extensionOf(const QString &path)
{
	return QFileInfo(path).suffix().toLower();
}

/* The files a gallery's list comes to: a directory is every image and video in it, in natural order. */
QStringList itemsOf(obs_data_t *settings)
{
	QStringList items;
	OBSDataArrayAutoRelease files = obs_data_get_array(settings, "files");
	for (size_t i = 0; i < obs_data_array_count(files); ++i) {
		OBSDataAutoRelease entry = obs_data_array_item(files, i);
		const QString path = QString::fromUtf8(obs_data_get_string(entry, "value"));
		const QDir dir(path);
		if (path.isEmpty()) {
			continue;
		} else if (!QFileInfo(path).isDir()) {
			items.append(path);
			continue;
		}
		QStringList names = dir.entryList(QDir::Files);
		naturalSort(names);
		for (const QString &name : names)
			if (kImages.contains(extensionOf(name)) || kVideos.contains(extensionOf(name)))
				items.append(dir.filePath(name));
	}
	return items;
}

struct Slot {
	OBSSourceAutoRelease transition;
	/* What `transition` was made from, so it is only remade when that changes. */
	std::string made;
	uint32_t duration = 500;
	/* The scene transition it copies, watched for edits. */
	OBSSignal edited;
};

struct Gallery {
	obs_source_t *source = nullptr;
	/* Recursive: libobs may enumerate the children while one is being added. */
	std::recursive_mutex mutex;

	QStringList items;
	bool fade = false;
	double seconds = 5.0;
	QString videoEnd;
	uint32_t width = 0;
	uint32_t height = 0;

	Slot show;
	Slot hide;
	Slot *cur = &show;

	/* What is up, and the file it came from -- kept after it leaves, as where "next" counts from. */
	OBSSourceAutoRelease item;
	QString path;
	bool video = false;
	/* Seconds after which the item leaves by itself; negative for never. A video: at its end. */
	double leaveAfter = -1.0;
	bool leaveAtEnd = false;
	double elapsed = 0.0;

	/* The videos being heard: [0] the one up, [1] the one it replaced. Under `audioMutex`. */
	struct Stream {
		OBSSourceAutoRelease source;
		float gain = 0.0f;
		float target = 0.0f;
		float perSecond = 0.0f;
		/* Samples not passed on yet, gain applied; `timestamp` is the first one's. */
		std::vector<float> queue[MAX_AUDIO_CHANNELS];
		uint64_t timestamp = 0;
		uint64_t heardAt = 0;
		/* Seconds until one fading out is let go of; the picture side's to count. */
		double dropIn = 0.0;

		bool silent() const { return gain <= 0.0f && target <= 0.0f; }
		void fadeOut(uint32_t ms)
		{
			target = 0.0f;
			perSecond = 1000.0f / float(std::max(ms, 1u));
			dropIn = ms / 1000.0;
		}
	};
	Stream streams[2];
	/* A leaf: taken on the audio threads, and never held across a call that waits for one. */
	std::mutex audioMutex;
	std::vector<float> mixed[MAX_AUDIO_CHANNELS];

	obs_hotkey_id nextHotkey = OBS_INVALID_HOTKEY_ID;
	obs_hotkey_id clearHotkey = OBS_INVALID_HOTKEY_ID;

	void drop(Stream &stream);
	void listen(obs_source_t *to, uint32_t fadeMs);
	void go(Slot &to, obs_source_t *dest);
	void present(const QString &file, const QString &end, double after);
	void next(const QString &end, double after);
	void clear(bool cut);
	void syncSlot(Slot &slot, const char *key, obs_data_t *settings);
};

/* How long one stream waits on another that has gone quiet before going on without it. */
constexpr uint64_t kPatienceNs = 50'000'000;

void audioCapture(void *param, obs_source_t *source, const struct audio_data *audio, bool)
{
	auto *gallery = static_cast<Gallery *>(param);
	obs_audio_info info{};
	if (!obs_get_audio_info(&info) || !audio->frames)
		return;

	std::lock_guard lock(gallery->audioMutex);
	Gallery::Stream *streams = gallery->streams;
	Gallery::Stream *own = streams[0].source == source ? &streams[0] : &streams[1];
	if (own->source != source || own->silent())
		return;
	const Gallery::Stream &other = streams[own == streams ? 1 : 0];
	const size_t channels = get_audio_channels(info.speakers);

	const float step = own->perSecond * float(audio->frames) / float(info.samples_per_sec);
	const float from = own->gain;
	const float to = own->target > from ? std::min(own->target, from + step) : std::max(own->target, from - step);
	own->gain = to;
	if (own->queue[0].empty())
		own->timestamp = audio->timestamp;
	const uint64_t now = os_gettime_ns();
	own->heardAt = now;
	for (size_t channel = 0; channel < channels; ++channel) {
		const auto *in = reinterpret_cast<const float *>(audio->data[channel]);
		std::vector<float> &queue = own->queue[channel];
		for (uint32_t i = 0; i < audio->frames; ++i)
			queue.push_back(in ? in[i] * (from + (to - from) * float(i) / float(audio->frames)) : 0.0f);
	}

	/*
	 * Only what both have, while the other is delivering; all of it otherwise. An eighth of a second
	 * queued means the other is not keeping up, whatever it says.
	 */
	const size_t mine = own->queue[0].size();
	const size_t theirs = other.queue[0].size();
	const bool wait = mine < info.samples_per_sec / 8 &&
			  (theirs || (!other.silent() && now - other.heardAt < kPatienceNs));
	const size_t frames = wait ? std::min(mine, theirs) : mine;
	if (!frames)
		return;

	obs_source_audio out{};
	out.frames = uint32_t(frames);
	out.speakers = info.speakers;
	out.format = AUDIO_FORMAT_FLOAT_PLANAR;
	out.samples_per_sec = info.samples_per_sec;
	/* The one that is up keeps its own clock, so its sound stays with its picture. */
	out.timestamp = (streams[0].queue[0].empty() ? streams[1] : streams[0]).timestamp;
	for (size_t channel = 0; channel < channels; ++channel) {
		std::vector<float> &sum = gallery->mixed[channel];
		sum.assign(frames, 0.0f);
		for (Gallery::Stream *stream : {&streams[0], &streams[1]}) {
			std::vector<float> &queue = stream->queue[channel];
			const size_t taken = std::min(frames, queue.size());
			for (size_t i = 0; i < taken; ++i)
				sum[i] += queue[i];
			queue.erase(queue.begin(), queue.begin() + taken);
		}
		out.data[channel] = reinterpret_cast<const uint8_t *>(sum.data());
	}
	for (Gallery::Stream *stream : {&streams[0], &streams[1]})
		stream->timestamp += frames * 1'000'000'000ULL / info.samples_per_sec;
	obs_source_output_audio(gallery->source, &out);
}

/* Stops hearing a stream. The callback is taken off outside the lock: it may be waiting on it. */
void Gallery::drop(Stream &stream)
{
	Stream gone;
	{
		std::lock_guard lock(audioMutex);
		std::swap(gone, stream);
	}
	if (gone.source)
		obs_source_remove_audio_capture_callback(gone.source, audioCapture, this);
}

/* Hears `to` from here on, faded in over `fadeMs` while the one before it fades out; nobody new for null. */
void Gallery::listen(obs_source_t *to, uint32_t fadeMs)
{
	drop(streams[1]);
	{
		std::lock_guard lock(audioMutex);
		std::swap(streams[0], streams[1]);
		streams[1].fadeOut(fadeMs);
		streams[0].source = obs_source_get_ref(to);
		streams[0].gain = fadeMs ? 0.0f : 1.0f;
		streams[0].target = 1.0f;
		streams[0].perSecond = 1000.0f / float(std::max(fadeMs, 1u));
	}
	if (!to)
		return;
	obs_source_set_audio_mixers(to, 0);
	obs_source_add_audio_capture_callback(to, audioCapture, this);
}

/* Takes what is on screen to `dest` with `to`'s transition. */
void Gallery::go(Slot &to, obs_source_t *dest)
{
	if (!to.transition || !cur->transition)
		return;

	/* From whatever is up right now: the other slot's picture, or where this one was headed. */
	if (cur != &to || obs_transition_get_time(to.transition) < 1.0f) {
		OBSSourceAutoRelease showing = obs_transition_get_active_source(cur->transition);
		obs_transition_set(to.transition, showing);
		if (cur != &to)
			obs_transition_clear(cur->transition);
	}
	cur = &to;
	obs_transition_start(to.transition, OBS_TRANSITION_MODE_AUTO, to.duration, dest);
}

void Gallery::present(const QString &file, const QString &end, double after)
{
	const bool fades = end.isEmpty() ? fade : end == QLatin1String("fade");
	const bool isVideo = !kImages.contains(extensionOf(file));

	OBSDataAutoRelease settings = obs_data_create();
	obs_data_set_string(settings, isVideo ? "local_file" : "file", file.toUtf8().constData());
	obs_data_set_bool(settings, "looping", !fades && videoEnd == QLatin1String("loop"));
	/* Played from the cue rather than from when a transition happens to activate it, and left on its last frame. */
	obs_data_set_bool(settings, "restart_on_activate", false);
	obs_data_set_bool(settings, "clear_on_media_end", false);

	OBSSourceAutoRelease made = obs_source_create_private(isVideo ? "ffmpeg_source" : "image_source",
							      file.toUtf8().constData(), settings);
	if (!made)
		return;

	listen(isVideo ? made.Get() : nullptr, show.duration);
	go(show, made);
	item = std::move(made);
	path = file;
	video = isVideo;
	elapsed = 0.0;
	leaveAfter = fades ? (end.isEmpty() ? seconds : after) : -1.0;
	leaveAtEnd = fades || videoEnd == QLatin1String("fade");
}

void Gallery::next(const QString &end, double after)
{
	if (!items.isEmpty())
		present(items.at((items.indexOf(path) + 1) % items.size()), end, after);
}

void Gallery::clear(bool cut)
{
	if (cut) {
		/* A reset rather than an exit: nothing is animated, and "next" starts over. */
		for (Slot *slot : {&show, &hide})
			if (slot->transition)
				obs_transition_clear(slot->transition);
		for (Stream &stream : streams)
			drop(stream);
		path.clear();
	} else {
		go(hide, nullptr);
		std::lock_guard lock(audioMutex);
		streams[0].fadeOut(hide.duration);
	}
	item = nullptr;
}

/* Makes `slot`'s transition what the settings ask for. UI thread: the frontend's list is read here. */
void Gallery::syncSlot(Slot &slot, const char *key, obs_data_t *settings)
{
	const std::string name = key;
	const QString choice = QString::fromUtf8(obs_data_get_string(settings, (name + "_transition").c_str()));

	OBSSourceAutoRelease scene;
	if (choice.startsWith(QLatin1String("scene:"))) {
		obs_frontend_source_list list{};
		obs_frontend_get_transitions(&list);
		for (size_t i = 0; i < list.sources.num; ++i)
			if (choice.mid(6) == QString::fromUtf8(obs_source_get_name(list.sources.array[i])))
				scene = obs_source_get_ref(list.sources.array[i]);
		obs_frontend_source_list_free(&list);
	}

	/* A scene transition that is not there (yet: sources load before them) is a fade until it is. */
	const char *id = scene                            ? obs_source_get_unversioned_id(scene)
			 : choice == QLatin1String("cut") ? "cut_transition"
							  : "fade_transition";
	OBSDataAutoRelease made = scene ? obs_source_get_settings(scene) : obs_data_create();
	const std::string from = std::string(id) + '|' + obs_data_get_json(made);

	std::lock_guard lock(mutex);
	slot.duration = uint32_t(obs_data_get_int(settings, (name + "_duration").c_str()));
	if (slot.transition && slot.made == from)
		return;

	OBSSourceAutoRelease fresh = obs_source_create_private(id, nullptr, made);
	if (!fresh)
		return;
	obs_source_set_audio_mixers(fresh, 0);
	obs_transition_set_size(fresh, width, height);
	obs_transition_set_alignment(fresh, OBS_ALIGN_CENTER);
	obs_transition_set_scale_type(fresh, obs_transition_scale_type(obs_data_get_int(settings, "scale")));
	obs_source_add_active_child(source, fresh);

	/* Whatever the old one was showing stays up across the swap. */
	if (slot.transition) {
		OBSSourceAutoRelease showing = obs_transition_get_active_source(slot.transition);
		obs_transition_set(fresh, showing);
		obs_transition_clear(slot.transition);
		obs_source_remove_active_child(source, slot.transition);
	}
	slot.transition = std::move(fresh);
	slot.made = from;
	/* The copy follows the scene transition it was made from when that is edited. */
	slot.edited.Disconnect();
	if (scene)
		slot.edited.Connect(
			obs_source_get_signal_handler(scene), "update",
			[](void *param, calldata_t *) {
				obs_source_update(static_cast<obs_source_t *>(param), nullptr);
			},
			source);
}

/*
 * Brings both transitions in line with the settings, on the UI thread -- an update can come from
 * anywhere, and the frontend's transitions may only be read there. Holds the source for the trip.
 */
void queueSync(Gallery *gallery)
{
	/* Null once the source is on its way out, and then there is nothing left to bring in line. */
	if (!obs_source_get_ref(gallery->source))
		return;
	/* The gallery itself rather than the source's data: a task queued from create() runs before that is set. */
	obs_queue_task(
		OBS_TASK_UI,
		[](void *param) {
			auto *self = static_cast<Gallery *>(param);
			OBSSourceAutoRelease held = self->source;
			OBSDataAutoRelease settings = obs_source_get_settings(held);
			self->syncSlot(self->show, "show", settings);
			self->syncSlot(self->hide, "hide", settings);
		},
		gallery, false);
}

void update(void *data, obs_data_t *settings)
{
	auto *gallery = static_cast<Gallery *>(data);
	{
		std::lock_guard lock(gallery->mutex);
		gallery->items = itemsOf(settings);
		gallery->fade = strcmp(obs_data_get_string(settings, "end"), "fade") == 0;
		gallery->seconds = obs_data_get_double(settings, "seconds");
		gallery->videoEnd = QString::fromUtf8(obs_data_get_string(settings, "video_end"));
		gallery->width = uint32_t(obs_data_get_int(settings, "width"));
		gallery->height = uint32_t(obs_data_get_int(settings, "height"));
		for (Slot *slot : {&gallery->show, &gallery->hide}) {
			if (!slot->transition)
				continue;
			obs_transition_set_size(slot->transition, gallery->width, gallery->height);
			obs_transition_set_scale_type(slot->transition,
						      obs_transition_scale_type(obs_data_get_int(settings, "scale")));
		}
	}
	queueSync(gallery);
}

/* The scene transitions load after the sources that name them, and can be renamed or removed. */
void onFrontendEvent(enum obs_frontend_event event, void *)
{
	if (event != OBS_FRONTEND_EVENT_FINISHED_LOADING && event != OBS_FRONTEND_EVENT_TRANSITION_LIST_CHANGED)
		return;
	obs_enum_sources(
		[](void *, obs_source_t *source) {
			if (strcmp(obs_source_get_unversioned_id(source), kGallerySourceId) == 0)
				queueSync(static_cast<Gallery *>(obs_obj_get_data(source)));
			return true;
		},
		nullptr);
}

void *create(obs_data_t *settings, obs_source_t *source)
{
	auto *gallery = new Gallery;
	gallery->source = source;

	static const auto endOf = [](calldata_t *call) {
		return QString::fromUtf8(calldata_string(call, "end"));
	};

	proc_handler_t *procs = obs_source_get_proc_handler(source);
	proc_handler_add(
		procs, "void show(in string path, in string end, in float seconds)",
		[](void *data, calldata_t *call) {
			auto *self = static_cast<Gallery *>(data);
			std::lock_guard lock(self->mutex);
			self->present(QString::fromUtf8(calldata_string(call, "path")), endOf(call),
				      calldata_float(call, "seconds"));
		},
		gallery);
	proc_handler_add(
		procs, "void next(in string end, in float seconds)",
		[](void *data, calldata_t *call) {
			auto *self = static_cast<Gallery *>(data);
			std::lock_guard lock(self->mutex);
			self->next(endOf(call), calldata_float(call, "seconds"));
		},
		gallery);
	proc_handler_add(
		procs, "void clear(in bool cut)",
		[](void *data, calldata_t *call) {
			auto *self = static_cast<Gallery *>(data);
			std::lock_guard lock(self->mutex);
			self->clear(calldata_bool(call, "cut"));
		},
		gallery);
	/* The list as it plays, one path a line: what a cue's item picker offers. */
	proc_handler_add(
		procs, "void items(out string items)",
		[](void *data, calldata_t *call) {
			auto *self = static_cast<Gallery *>(data);
			std::lock_guard lock(self->mutex);
			calldata_set_string(call, "items", self->items.join(QLatin1Char('\n')).toUtf8().constData());
		},
		gallery);

	gallery->nextHotkey = obs_hotkey_register_source(
		source, "ClosingGallery.Next", obs_module_text("Gallery.Next"),
		[](void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
			auto *self = static_cast<Gallery *>(data);
			std::lock_guard lock(self->mutex);
			if (pressed)
				self->next(QString(), 0.0);
		},
		gallery);
	gallery->clearHotkey = obs_hotkey_register_source(
		source, "ClosingGallery.Clear", obs_module_text("Gallery.Clear"),
		[](void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
			auto *self = static_cast<Gallery *>(data);
			std::lock_guard lock(self->mutex);
			if (pressed)
				self->clear(false);
		},
		gallery);

	update(gallery, settings);
	return gallery;
}

void destroy(void *data)
{
	auto *gallery = static_cast<Gallery *>(data);
	for (Gallery::Stream &stream : gallery->streams)
		gallery->drop(stream);
	for (Slot *slot : {&gallery->show, &gallery->hide})
		if (slot->transition)
			obs_source_remove_active_child(gallery->source, slot->transition);
	delete gallery;
}

void videoTick(void *data, float seconds)
{
	auto *gallery = static_cast<Gallery *>(data);
	std::lock_guard lock(gallery->mutex);

	/* A video that has faded out is let go of, whether or not it was still sending anything to fade. */
	for (Gallery::Stream &stream : gallery->streams) {
		bool done = false;
		{
			std::lock_guard audio(gallery->audioMutex);
			done = stream.source && stream.target <= 0.0f && (stream.dropIn -= seconds) <= 0.0;
		}
		if (done)
			gallery->drop(stream);
	}
	if (!gallery->item)
		return;

	gallery->elapsed += seconds;
	bool leave = !gallery->video && gallery->leaveAfter >= 0.0 && gallery->elapsed >= gallery->leaveAfter;
	if (gallery->video && gallery->leaveAtEnd) {
		const obs_media_state state = obs_source_media_get_state(gallery->item);
		const int64_t left =
			obs_source_media_get_duration(gallery->item) - obs_source_media_get_time(gallery->item);
		/* Started early enough that the fade lands on the last frame, where the length is known. */
		leave = state == OBS_MEDIA_STATE_ENDED || state == OBS_MEDIA_STATE_ERROR ||
			(state == OBS_MEDIA_STATE_PLAYING && gallery->elapsed > 0.5 && left > 0 &&
			 left <= int64_t(gallery->hide.duration));
	}
	if (leave)
		gallery->clear(false);
}

void videoRender(void *data, gs_effect_t *)
{
	auto *gallery = static_cast<Gallery *>(data);
	OBSSource transition;
	{
		std::lock_guard lock(gallery->mutex);
		transition = gallery->cur->transition.Get();
	}
	if (transition)
		obs_source_video_render(transition);
}

void enumActive(void *data, obs_source_enum_proc_t callback, void *param)
{
	auto *gallery = static_cast<Gallery *>(data);
	std::lock_guard lock(gallery->mutex);
	for (Slot *slot : {&gallery->show, &gallery->hide})
		if (slot->transition)
			callback(gallery->source, slot->transition, param);
}

void defaults(obs_data_t *settings)
{
	obs_video_info video{};
	const bool known = obs_get_video_info(&video);
	obs_data_set_default_int(settings, "width", known ? video.base_width : 1920);
	obs_data_set_default_int(settings, "height", known ? video.base_height : 1080);
	obs_data_set_default_int(settings, "scale", OBS_TRANSITION_SCALE_ASPECT);
	obs_data_set_default_string(settings, "end", "hold");
	obs_data_set_default_double(settings, "seconds", 5.0);
	obs_data_set_default_string(settings, "video_end", "freeze");
	for (const char *key : {"show_transition", "hide_transition"})
		obs_data_set_default_string(settings, key, "fade");
	for (const char *key : {"show_duration", "hide_duration"})
		obs_data_set_default_int(settings, key, 500);
}

obs_properties_t *properties(void *data)
{
	auto *gallery = static_cast<Gallery *>(data);
	const auto text = [](const char *key) {
		return obs_module_text(key);
	};
	const auto list = [&](obs_properties_t *to, const char *name, const char *label,
			      std::initializer_list<std::pair<const char *, const char *>> choices) {
		obs_property_t *box =
			obs_properties_add_list(to, name, text(label), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		for (const auto &[choiceLabel, value] : choices)
			obs_property_list_add_string(box, text(choiceLabel), value);
		return box;
	};

	obs_properties_t *props = obs_properties_create();
	obs_properties_add_editable_list(props, "files", text("Gallery.Files"), OBS_EDITABLE_LIST_TYPE_FILES, nullptr,
					 nullptr);

	obs_property_t *end =
		list(props, "end", "Gallery.End", {{"Gallery.End.Hold", "hold"}, {"Gallery.End.Fade", "fade"}});
	obs_property_set_long_description(end, text("Gallery.End.Tip"));
	obs_property_set_modified_callback(end, [](obs_properties_t *all, obs_property_t *, obs_data_t *settings) {
		obs_property_set_visible(obs_properties_get(all, "seconds"),
					 strcmp(obs_data_get_string(settings, "end"), "fade") == 0);
		return true;
	});
	obs_property_float_set_suffix(
		obs_properties_add_float(props, "seconds", text("Gallery.Seconds"), 0.1, 3600.0, 0.1), " s");
	obs_property_set_long_description(list(props, "video_end", "Gallery.VideoEnd",
					       {{"Gallery.VideoEnd.Freeze", "freeze"},
						{"Gallery.VideoEnd.Loop", "loop"},
						{"Gallery.VideoEnd.Fade", "fade"}}),
					  text("Gallery.VideoEnd.Tip"));

	obs_frontend_source_list transitions{};
	obs_frontend_get_transitions(&transitions);
	OBSDataAutoRelease settings = obs_source_get_settings(gallery->source);
	for (const char *key : {"show", "hide"}) {
		const std::string name = key;
		obs_property_t *box = list(props, (name + "_transition").c_str(),
					   name == "show" ? "Gallery.Show" : "Gallery.Hide",
					   {{"Gallery.Transition.Cut", "cut"}, {"Gallery.Transition.Fade", "fade"}});
		QStringList listed;
		for (size_t i = 0; i < transitions.sources.num; ++i)
			listed.append(QString::fromUtf8(obs_source_get_name(transitions.sources.array[i])));
		/* One this OBS does not have right now is kept on offer rather than quietly dropped. */
		const QString current =
			QString::fromUtf8(obs_data_get_string(settings, (name + "_transition").c_str()));
		if (current.startsWith(QLatin1String("scene:")) && !listed.contains(current.mid(6)))
			listed.append(current.mid(6));
		for (const QString &scene : listed)
			obs_property_list_add_string(box, scene.toUtf8().constData(),
						     (QStringLiteral("scene:") + scene).toUtf8().constData());
		obs_property_int_set_suffix(obs_properties_add_int(props, (name + "_duration").c_str(),
								   text("Gallery.Duration"), 0, 20000, 50),
					    " ms");
	}
	obs_frontend_source_list_free(&transitions);

	obs_properties_add_int(props, "width", text("Gallery.Width"), 1, 16384, 1);
	obs_properties_add_int(props, "height", text("Gallery.Height"), 1, 16384, 1);
	obs_property_t *scale = obs_properties_add_list(props, "scale", text("Gallery.Scale"), OBS_COMBO_TYPE_LIST,
							OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(scale, text("Gallery.Scale.Fit"), OBS_TRANSITION_SCALE_ASPECT);
	obs_property_list_add_int(scale, text("Gallery.Scale.Stretch"), OBS_TRANSITION_SCALE_STRETCH);
	obs_property_list_add_int(scale, text("Gallery.Scale.DownOnly"), OBS_TRANSITION_SCALE_MAX_ONLY);

	/* For trying the list out without a roll to cue it. */
	obs_properties_add_button2(
		props, "next", text("Gallery.Next"),
		[](obs_properties_t *, obs_property_t *, void *self) {
			std::lock_guard lock(static_cast<Gallery *>(self)->mutex);
			static_cast<Gallery *>(self)->next(QString(), 0.0);
			return false;
		},
		gallery);
	obs_properties_add_button2(
		props, "clear", text("Gallery.Clear"),
		[](obs_properties_t *, obs_property_t *, void *self) {
			std::lock_guard lock(static_cast<Gallery *>(self)->mutex);
			static_cast<Gallery *>(self)->clear(false);
			return false;
		},
		gallery);
	return props;
}

obs_source_info galleryInfo{};

} // namespace

void registerGallerySource()
{
	galleryInfo.id = kGallerySourceId;
	galleryInfo.type = OBS_SOURCE_TYPE_INPUT;
	galleryInfo.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_AUDIO;
	galleryInfo.icon_type = OBS_ICON_TYPE_SLIDESHOW;
	galleryInfo.get_name = [](void *) {
		return obs_module_text("Gallery.Name");
	};
	galleryInfo.create = create;
	galleryInfo.destroy = destroy;
	galleryInfo.update = update;
	galleryInfo.get_defaults = defaults;
	galleryInfo.get_properties = properties;
	galleryInfo.get_width = [](void *data) {
		return static_cast<Gallery *>(data)->width;
	};
	galleryInfo.get_height = [](void *data) {
		return static_cast<Gallery *>(data)->height;
	};
	galleryInfo.video_tick = videoTick;
	galleryInfo.video_render = videoRender;
	galleryInfo.enum_active_sources = enumActive;
	obs_register_source(&galleryInfo);

	obs_frontend_add_event_callback(onFrontendEvent, nullptr);
}

} // namespace closingtime
