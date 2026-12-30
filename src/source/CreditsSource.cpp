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

#include "source/CreditsSource.hpp"

#include <graphics/vec4.h>
#include <obs-frontend-api.h>
#include <obs.hpp>
#include <plugin-support.h>

#include <QByteArray>
#include <QHash>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <string>
#include <tuple>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "model/CreditsModel.hpp"
#include "model/StyleLibrary.hpp"
#include "render/ChunkPipeline.hpp"
#include "render/FontResolution.hpp"
#include "render/RenderThread.hpp"
#include "render/RollCompositor.hpp"
#include "render/RollRenderer.hpp"
#include "render/RollTimeline.hpp"
#include "source/RollControl.hpp"
#include "util/NaturalOrder.hpp"
#include "ui/DesignerDialog.hpp"

namespace closingtime {

namespace {

/*
 * How often the style library is asked to look at its file, in seconds.
 *
 * The look is a `stat` and it happens on the render thread; this is only how often it is asked
 * for. A second is what makes a preset edited in another OBS window land in the roll while the
 * person editing it is still looking at it, which is the whole reason the poll exists.
 */
constexpr double kLibraryPollSeconds = 1.0;

/*
 * How much rasterized picture a source keeps on the render thread's side, in bytes.
 *
 * What a loop coming back round, a scrub, or a rebuild that changed one section draws from instead
 * of rasterizing again. A screenful at 1920 wide is about eight megabytes, so this is thirty or so
 * screens -- a long roll's worth of the pictures most likely to be wanted again -- and nothing like
 * the whole of a long roll, which is the point.
 */
constexpr qint64 kRasterCacheBytes = 256LL * 1024 * 1024;

/*
 * How far ahead of the frame pictures are asked for, in seconds of travel. Rasterizing a section
 * is a few milliseconds and the render thread runs a source's requests ahead of everything else,
 * so this is a wide margin -- the cost of being wrong in the other direction is a section that
 * arrives on screen a few frames after its own top edge did.
 */
constexpr double kLookaheadSeconds = 4.0;

/*
 * How long a texture may go unwanted before it is let go, in nanoseconds of video time. Long
 * enough that a scrub back and forth over the same few sections does not upload them on every
 * pass; short enough that a ten-minute roll holds only the part of itself near the frame.
 */
constexpr uint64_t kTextureGraceNs = 2'000'000'000;

/*
 * How long a rebuilt roll may wait for its pictures before it is put on screen anyway; see
 * stageLayout. In video time, because a source can be rendered several times a frame.
 */
constexpr uint64_t kMaxStagingNs = 500'000'000;

/* Where the roll is in its lifecycle. */
enum class Phase {
	/* Parked at the start position, waiting to be armed. */
	Idle,
	/* Armed, counting down the configured start delay. */
	Delaying,
	/* Under way: roll time runs, unless paused. What "finished" means is the timeline's to say. */
	Running,
};

/*
 * A page of the atlas. A roll is hundreds of small pictures -- a line of type each -- and a texture
 * apiece is a draw call apiece; packed into pages, everything on a page is drawn in one. Pictures are
 * put down in shelves, left to right and top to bottom, a clear pixel apart, and a place is never used
 * twice: a page goes all at once, when nothing on it has been wanted for a while. A roll moves one
 * way, so what shares a page was wanted together and stops being wanted together.
 */
constexpr int kPageWidth = 2048;
constexpr int kPageHeight = 1024;
/* Taller than this and a picture has a texture to itself: it would waste the shelf it stood on. */
constexpr int kPageTallest = 256;

struct AtlasPage {
	gs_texture_t *texture = nullptr;
	/* Where the next picture goes, and how tall the shelf it goes on has grown. */
	int x = 0;
	int y = 0;
	int shelf = 0;
	uint64_t lastWanted = 0;
};

/* One piece of one layer, on the GPU. */
struct ChunkTexture {
	/* The page it is on, or a texture of its own when `page` is -1. */
	gs_texture_t *texture = nullptr;
	int page = -1;
	/* Its rectangle in that texture. */
	QRect at;
	/* The video frame it was last wanted in; see kTextureGraceNs. */
	uint64_t lastWanted = 0;
	/*
	 * Where the texture sits in its chunk's full rectangle: a chunk is cut down to its ink before it
	 * is uploaded, so the texture is usually a small part of the canvas-wide rows it stands for.
	 */
	QPoint offset;
};

/*
 * One animated logo's textures: one for its frames and one for its shadow, each rewritten when the
 * frame changes rather than one per frame -- a thirty-second animation is thousands of frames and no
 * GPU wants thousands of small textures for one logo.
 */
struct LogoTextures {
	gs_texture_t *frame = nullptr;
	gs_texture_t *shadow = nullptr;
	int frameShown = -1;
	int shadowShown = -1;
};

/* A layout that has arrived from the render thread but is not on screen yet; see stageLayout. */
struct StagedLayout {
	RollLayoutPtr layout;
	RollTimeline timeline;
	/* The video frame it arrived in, for kMaxStagingNs. */
	uint64_t arrived = 0;
};

/*
 * Threading:
 *
 *   - `document` is written only by update(), which libobs defers to the graphics thread for video
 *     sources, and by create() before the source is visible to anyone else. The graphics thread can
 *     therefore read it without a lock.
 *   - Playback state is mutated from hotkey, proc-handler and websocket callbacks on other threads
 *     as well as from video_tick, so it lives behind `stateMutex`.
 *   - A finished layout crosses from the render thread through `pendingLayout` under
 *     `handoffMutex`, and rasterized chunks through the ChunkPipeline. Everything the GPU
 *     holds is only ever touched by the graphics thread.
 */
struct CreditsSourceData {
	obs_source_t *source = nullptr;
	/* Copied into every job posted to the render thread, which upgrades it before touching anything. */
	OBSWeakSource weakSelf;

	Document document;
	/*
	 * The content of the document the last rebuild was laid out from -- see Document::contentOnly.
	 * Compared against on every update, which a slider drag sends once a frame: a comparison of two
	 * documents that share almost all of their data, rather than a serialization of both.
	 * Graphics thread only.
	 */
	Document renderedFrom;

	/*
	 * Used only on the render thread: only jobs read or write them, and jobs run one at a time, so
	 * neither needs a lock. Shared with the picture pipeline, which draws from them too.
	 */
	std::shared_ptr<LogoCache> logos = std::make_shared<LogoCache>();
	std::shared_ptr<AnimatedLogoCache> animations = std::make_shared<AnimatedLogoCache>();
	/* What draws this source's chunks; see planPictures. */
	std::shared_ptr<ChunkPipeline> pictures;
	/* Families already reported, so a rebuild per keystroke does not spam the log. Render thread. */
	QSet<QString> warnedFonts;

	std::mutex handoffMutex;
	RollLayoutPtr pendingLayout;
	/* Asked once per render without the lock; written under it, beside the layout it describes. */
	std::atomic<bool> hasPendingLayout{false};
	/* Set while a rebuild is in flight so a burst of edits collapses into one layout. */
	bool rebuildInFlight = false;
	bool rebuildAgain = false;
	/*
	 * Bumped on every edit worth a rebuild. A layout in flight compares it against the number it was
	 * started for between sections, and abandons an edit that has already been overtaken.
	 */
	std::atomic<uint64_t> generation{0};

	/*
	 * Set when loading brought the document up to date against the library -- a preset renamed
	 * there, or a linked style edited -- and the settings the document came from are now behind
	 * it. The write-back happens on the next tick rather than inside update(), because writing
	 * settings from inside update() is how a source calls itself in a circle.
	 */
	bool settingsNeedWriteBack = false;

	/*
	 * The library as this roll last saw it, and how long it has been since anybody was asked to
	 * look at the file. A serial per source rather than the poll's own answer, because the poll has
	 * exactly one: whichever source's turn came up would consume the change and every other roll on
	 * the machine would go on rendering the style the library no longer holds. Graphics thread.
	 */
	quint64 librarySerial = 0;
	double libraryPollElapsed = 0.0;

	/* Graphics-thread state from here to the playback state. */
	RollLayoutPtr live;
	RollTimeline timeline;
	std::optional<StagedLayout> staged;

	/* The live layout's last draw list for the canvas, and what it was composed from; see liveList. */
	struct {
		RollLayoutPtr layout;
		RollFrame frame;
		int canvasHeight = 0;
		DrawList list;
	} composed;

	/* Chunks on the GPU, by chunk key -- shared between layouts, which is what makes a rebuild cheap. */
	QHash<quint64, ChunkTexture> textures;
	std::vector<AtlasPage> pages;
	/* How many draw calls the last frame took; read by get_state, for the tests. */
	std::atomic<int> draws{0};
	/* Chunks rasterized and waiting for their upload, by chunk key. */
	struct ReadyChunk {
		QImage image;
		uint64_t lastWanted = 0;
	};
	QHash<quint64, ReadyChunk> ready;
	/* Chunks the renderer could not draw at all, which are not asked for again. */
	QSet<quint64> failed;
	/* The live layout's animated logos, in the layout's order. */
	QVector<LogoTextures> logoTextures;

	/*
	 * The video frame the last large upload was made in. One a frame is the budget, per video frame
	 * rather than per call to video_render: a source in both panes of Studio Mode, a projector and
	 * the multiview is rendered several times a frame.
	 */
	uint64_t lastUploadFrame = UINT64_MAX;
	qint64 uploadedThisFrame = 0;
	/* Where a run of draws is put together before it is shown faded; see videoRender. */
	gs_texrender_t *scratch = nullptr;
	/* Set once a frame has gone out without a picture it needed, so it is logged once per layout. */
	bool fellBehind = false;
	/* The video frame the source was last drawn in, which is how a plan knows it is being looked at. */
	uint64_t lastRendered = 0;

	/*
	 * The one shader the source draws with, compiled the first time it is needed. Null when the
	 * device would not compile it, which costs the linear blending and the fades and nothing else.
	 */
	gs_effect_t *effect = nullptr;
	bool effectTried = false;
	/* The shader's parameters, looked up by name once rather than six times a frame. */
	gs_eparam_t *imageParam = nullptr;
	gs_eparam_t *alphaParam = nullptr;
	gs_eparam_t *fadeTopParam = nullptr;
	gs_eparam_t *fadeBottomParam = nullptr;
	gs_eparam_t *canvasHeightParam = nullptr;
	gs_eparam_t *fadeOnParam = nullptr;

	std::mutex stateMutex;
	Phase phase = Phase::Idle;
	/* Seconds of roll time: zero when the roll starts moving, standing still while it is paused. */
	double rollTime = 0.0;
	double delayRemaining = 0.0;
	/*
	 * The document's start delay, copied here by update(): a hotkey or a proc handler arms the roll
	 * from a thread of its own, and the document is the graphics thread's to rewrite under it.
	 */
	double startDelay = 0.0;
	bool paused = false;
	/* Set once the roll has finished and said so; reset when it is armed again. */
	bool finished = false;
	bool actionPending = false;
	/* Seconds since the roll finished, while any of its further ending actions is still to run; else -1. */
	double sinceFinish = -1.0;
	double actionRemaining = 0.0;
	/*
	 * Action sections. `cueClock` is the roll time the actions have been run up to -- negative before
	 * the roll has started, so that one due at the very first moment still runs. `cuesFired` is set
	 * once any of them has run since the roll was last armed, which is what says the journal may
	 * have something in it to put back.
	 */
	double cueClock = -1.0;
	bool cuesFired = false;
	/* What the actions changed, so a restart can put it back; see ActionJournal. */
	std::shared_ptr<ActionJournal> journal = std::make_shared<ActionJournal>();
	/*
	 * The live timeline's finish time, copied here whenever the timeline changes so that a thread
	 * other than the graphics thread can report it. Infinite for a loop or a hold that never ends.
	 */
	double duration = RollTimeline::kNever;

	obs_hotkey_id startHotkey = OBS_INVALID_HOTKEY_ID;
	obs_hotkey_id pauseHotkey = OBS_INVALID_HOTKEY_ID;
	obs_hotkey_id restartHotkey = OBS_INVALID_HOTKEY_ID;
	obs_hotkey_id designerHotkey = OBS_INVALID_HOTKEY_ID;
};

/* ------------------------------------------------------------------ timelines */

/*
 * The timeline for a layout, played at the document's current playback settings.
 *
 * The layout carries the document it was laid out from, but scroll speed and looping are playback
 * settings: changing them does not lay the roll out again, so they are taken from the document as
 * it is now rather than as it was then.
 */
RollTimeline timelineFor(const RollLayout &layout, const Document &current)
{
	TimelineInputs inputs = layout.timelineInputs();
	applyPlayback(&inputs, current);
	return RollTimeline(inputs);
}

/*
 * The frame to draw from a timeline right now.
 *
 * Under manual scroll it is the frame the scroll position implies, which is a share of the full
 * travel rather than a pixel offset or a number of seconds -- so it means the same thing after the
 * content is edited or the scroll speed is changed. Otherwise it is the frame at the roll's current
 * time, which is zero for a roll that is parked or counting down its delay.
 *
 * Graphics thread only.
 */
RollFrame currentFrame(CreditsSourceData *data, const RollTimeline &timeline)
{
	if (data->document.manualScroll) {
		const TimelineInputs &inputs = timeline.inputs();
		const double travel = static_cast<double>(inputs.canvasHeight + inputs.stripHeight);
		return timeline.evaluateScrubbed(travel * std::clamp(data->document.scrollPosition, 0.0, 100.0) /
						 100.0);
	}

	double t = 0.0;
	{
		std::lock_guard<std::mutex> lock(data->stateMutex);
		t = data->rollTime;
	}
	return timeline.evaluate(t);
}

/*
 * What the live layout draws on the canvas at `frame`. A tick plans from this list and the render
 * that follows draws it, so it is kept: composed again only when the layout, the frame or the canvas
 * is not what it was. Returned by value, which shares it, so a caller's list is its own whatever is
 * composed after. Graphics thread only.
 */
DrawList liveList(CreditsSourceData *data, const RollFrame &frame, int canvasHeight)
{
	auto &kept = data->composed;
	if (kept.layout != data->live || kept.canvasHeight != canvasHeight || !(kept.frame == frame))
		kept = {data->live, frame, canvasHeight,
			composeFrame(*data->live, frame, ComposeView::canvas(frame, canvasHeight))};
	return kept.list;
}

/*
 * Whether a later frame can show a piece the strip below the canvas does not hold: a card, which
 * comes up where the timeline puts it, a page, or a divider that has not begun to draw itself on.
 */
bool needsLookahead(const RollLayout &layout, const RollFrame &frame)
{
	return frame.paged || !layout.blocks.isEmpty() ||
	       std::any_of(layout.layers.begin(), layout.layers.end(),
			   [](const RollLayer &layer) { return layer.reveal.active(); });
}

/* ------------------------------------------------------------------ strip rebuilding */

void runRebuild(CreditsSourceData *data, const Document &document, const QString &sourceName, uint64_t generation,
		const RollLayoutPtr &previous);

void queueRebuild(CreditsSourceData *data)
{
	const uint64_t generation = ++data->generation;

	{
		std::lock_guard<std::mutex> lock(data->handoffMutex);
		if (data->rebuildInFlight) {
			/* The layout in flight sees the new generation and gives up; this one follows it. */
			data->rebuildAgain = true;
			return;
		}
		data->rebuildInFlight = true;
	}

	/*
	 * Copied rather than read back later, so the render thread never touches the source's state --
	 * the layout being replaced included, whose unchanged sections hand their keys straight on.
	 */
	RollLayoutPtr previous = data->staged ? data->staged->layout : data->live;
	postRenderJob([weak = data->weakSelf, data, document = data->document,
		       sourceName = QString::fromUtf8(obs_source_get_name(data->source)), generation,
		       previous = std::move(previous)] {
		OBSSourceAutoRelease source = obs_weak_source_get_source(weak);
		if (!source)
			return;
		runRebuild(data, document, sourceName, generation, previous);
	});
}

void runRebuild(CreditsSourceData *data, const Document &document, const QString &sourceName, uint64_t generation,
		const RollLayoutPtr &previous)
{
	/*
	 * The roll's own font files, registered before anything is measured against them. Doing it here
	 * rather than at load means it happens on the render thread, which is the one thread these
	 * documents are laid out on.
	 */
	for (const QString &family : installDocumentFonts(document)) {
		obs_log(LOG_INFO, "font '%s' is not installed; '%s' is rendering it from its own bundle",
			family.toUtf8().constData(), sourceName.toUtf8().constData());
	}

	/*
	 * A missing font is not fatal -- Qt substitutes one -- but it silently changes what goes to
	 * air, so each family is called out once per source in the OBS log. A family with a stand-in
	 * recorded for it is called out too, at a lower level: what it renders as is the designer's
	 * choice rather than Qt's, which makes it worth saying but not worth warning about.
	 */
	for (const QString &family : missingFontFamilies(document)) {
		if (data->warnedFonts.contains(family))
			continue;

		data->warnedFonts.insert(family);

		const QString substitute = document.fontSubstitute(family);
		if (substitute.isEmpty())
			obs_log(LOG_WARNING, "font '%s' is not installed; '%s' will render with a substitute",
				family.toUtf8().constData(), sourceName.toUtf8().constData());
		else
			obs_log(LOG_INFO, "font '%s' is not installed; '%s' will render it as '%s'",
				family.toUtf8().constData(), sourceName.toUtf8().constData(),
				substitute.toUtf8().constData());
	}

	const RollRenderer renderer(data->logos.get(), data->animations.get());
	RollLayoutPtr layout = renderer.layout(
		document, false, [data, generation] { return data->generation.load() != generation; }, previous.get());

	/*
	 * An abandoned layout hands nothing over. Either way an edit that arrived meanwhile is left in
	 * `rebuildAgain` for the next tick to queue, rather than queued from here: queueing copies the
	 * document, and the document belongs to the graphics thread.
	 */
	/* A finished layout has asked for every logo the roll uses now; what it did not ask for can go. */
	if (layout) {
		data->logos->endGeneration();
		data->animations->endGeneration();
	}

	std::lock_guard<std::mutex> lock(data->handoffMutex);
	if (layout) {
		data->pendingLayout = std::move(layout);
		data->hasPendingLayout.store(true, std::memory_order_release);
	}
	data->rebuildInFlight = false;
}

/* ------------------------------------------------------------------ pictures */

/*
 * Whether this video frame's large upload has already been made, and the call that spends it.
 *
 * A chunk that is being drawn this frame is uploaded whatever this says, because what reaches the
 * frame does not get to depend on the spreading. Everything done ahead of need asks first.
 *
 * Graphics thread only.
 */
/* A line of a roll is a few tens of kilobytes; a panel's band can be megabytes, and is the frame's one. */
constexpr qint64 kUploadAheadBytes = 512 * 1024;

bool uploadSpent(const CreditsSourceData *data)
{
	return data->lastUploadFrame == obs_get_video_frame_time() && data->uploadedThisFrame >= kUploadAheadBytes;
}

void spendUpload(CreditsSourceData *data, qint64 bytes)
{
	const uint64_t frame = obs_get_video_frame_time();
	if (data->lastUploadFrame != frame)
		data->uploadedThisFrame = 0;
	data->lastUploadFrame = frame;
	data->uploadedThisFrame += bytes;
}

/*
 * Graphics thread only; requires an active graphics context.
 *
 * `flags` is GS_DYNAMIC for a texture that will be written again -- an animation's frames go
 * through one texture rather than one apiece -- and nothing at all for a picture that goes up once
 * and is only ever drawn. Asking for a dynamic texture that is never rewritten buys the driver's
 * upload path for nothing.
 */
gs_texture_t *createTexture(const QImage &image, uint32_t flags)
{
	if (image.isNull())
		return nullptr;

	const uint8_t *bits = image.constBits();
	return gs_texture_create(static_cast<uint32_t>(image.width()), static_cast<uint32_t>(image.height()), GS_BGRA,
				 1, &bits, flags);
}

/*
 * Puts a picture on a page of the atlas, and says where. False when it has to have a texture of its
 * own: it is too big, or it has ink on its edge. A picture cut down to its ink keeps a clear pixel
 * round it, so one with ink on an edge was cut there -- a band of a tall panel, which meets the next
 * band exactly because sampling past its edge repeats the edge. On a page it would fade into the gap.
 *
 * Graphics thread only; requires an active graphics context.
 */
bool placeOnPage(CreditsSourceData *data, const QImage &image, ChunkTexture *placed)
{
	const int width = image.width();
	const int height = image.height();
	if (width > kPageWidth || height > kPageTallest || image.format() != QImage::Format_ARGB32_Premultiplied)
		return false;

	const auto *first = reinterpret_cast<const QRgb *>(image.constScanLine(0));
	const auto *last = reinterpret_cast<const QRgb *>(image.constScanLine(height - 1));
	for (int x = 0; x < width; ++x) {
		if (qAlpha(first[x]) || qAlpha(last[x]))
			return false;
	}
	for (int y = 0; y < height; ++y) {
		const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
		if (qAlpha(row[0]) || qAlpha(row[width - 1]))
			return false;
	}

	/* The first page with room; a page that is asked and has none on this shelf starts the next. */
	int index = -1;
	for (int at = 0; at < static_cast<int>(data->pages.size()) && index < 0; ++at) {
		AtlasPage &page = data->pages[at];
		if (!page.texture)
			continue;
		if (page.x + width > kPageWidth)
			page = AtlasPage{page.texture, 0, page.y + page.shelf + 1, 0, page.lastWanted};
		if (page.y + height <= kPageHeight)
			index = at;
	}

	if (index < 0) {
		const QByteArray clear(kPageWidth * kPageHeight * 4, '\0');
		const auto *bits = reinterpret_cast<const uint8_t *>(clear.constData());
		gs_texture_t *texture = gs_texture_create(kPageWidth, kPageHeight, GS_BGRA, 1, &bits, 0);
		if (!texture)
			return false;

		const auto free = std::find_if(data->pages.begin(), data->pages.end(),
					       [](const AtlasPage &page) { return !page.texture; });
		index = static_cast<int>(free - data->pages.begin());
		if (free == data->pages.end())
			data->pages.emplace_back();
		data->pages[index] = AtlasPage{texture};
	}

	gs_texture_t *picture = createTexture(image, 0);
	if (!picture)
		return false;

	AtlasPage &page = data->pages[index];
	gs_copy_texture_region(page.texture, static_cast<uint32_t>(page.x), static_cast<uint32_t>(page.y), picture, 0,
			       0, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
	gs_texture_destroy(picture);

	placed->texture = page.texture;
	placed->page = index;
	placed->at = QRect(page.x, page.y, width, height);
	page.x += width + 1;
	page.shelf = std::max(page.shelf, height);
	return true;
}

/* Takes whatever the render thread has finished off its hands. Graphics thread only. */
void receiveChunks(CreditsSourceData *data)
{
	if (!data->pictures->hasArrived())
		return;

	for (auto &[key, image] : data->pictures->takeArrived()) {
		if (image.isNull())
			data->failed.insert(key);
		else if (!data->textures.contains(key))
			data->ready.insert(key,
					   CreditsSourceData::ReadyChunk{std::move(image), obs_get_video_frame_time()});
	}
}

/*
 * Puts a chunk that has come back from the render thread on the GPU. A chunk wanted ahead of need
 * waits for a frame whose upload has not been spent; one being drawn now goes up regardless.
 *
 * Returns true when the chunk is on the GPU afterwards. Graphics thread only; requires an active
 * graphics context, and must not be called from inside a technique's pass.
 */
bool uploadChunk(CreditsSourceData *data, quint64 key, bool now)
{
	if (data->textures.contains(key))
		return true;

	const auto it = data->ready.find(key);
	if (it == data->ready.end())
		return false;
	if (!now && uploadSpent(data))
		return false;

	ChunkTexture placed;
	placed.lastWanted = obs_get_video_frame_time();
	placed.offset = it->image.offset();
	if (!placeOnPage(data, it->image, &placed)) {
		placed.texture = createTexture(it->image, 0);
		placed.at = QRect(QPoint(0, 0), it->image.size());
	}
	if (!placed.texture) {
		obs_log(LOG_ERROR, "failed to allocate a %dx%d credit roll texture", it->image.width(),
			it->image.height());
		/* Not asked for again: a roll too big for the GPU says so once, not once a frame. */
		data->failed.insert(key);
	}

	spendUpload(data, it->image.sizeInBytes());
	data->ready.erase(it);

	if (!placed.texture)
		return false;

	data->textures.insert(key, placed);
	return true;
}

/* The chunk key a draw refers to, or 0 for a draw that is not of a chunk. */
quint64 keyOf(const RollLayout &layout, const DrawSource &source)
{
	if (source.kind != DrawSource::Kind::Chunk || source.layer < 0 || source.layer >= layout.layers.size())
		return 0;
	return chunkKey(layout.layers.at(source.layer), source.chunk, 1.0);
}

/*
 * Puts on the GPU whatever a draw list uses that has come back -- every one of them when `now` says
 * the list is about to be drawn, one at most otherwise -- and returns true when every chunk the list
 * uses is on the GPU. Asking for what is missing is planPictures' job.
 *
 * Graphics thread only; requires an active graphics context.
 */
bool residentFor(CreditsSourceData *data, const RollLayout &layout, const DrawList &list, bool now)
{
	const uint64_t frameTime = obs_get_video_frame_time();
	bool resident = true;

	for (const DrawSource &chunk : chunksIn(list)) {
		const quint64 key = keyOf(layout, chunk);
		if (!key)
			continue;

		if (uploadChunk(data, key, now))
			data->textures[key].lastWanted = frameTime;
		else
			resident = false;
	}

	return resident;
}

/*
 * Works out which chunks this source wants and does not have, most urgent first, and hands the list
 * to the render thread.
 *
 * In order: what is on the canvas now, for the layout on screen and any layout waiting to replace
 * it; the strip from a little above the frame to several seconds of travel below it, each chunk as
 * urgent as it is near; the frame as it will be one, two and four seconds from now, which is what
 * catches a card about to come up or a block about to be let go; and, for a loop nearing the end of
 * its pass, the start of the next one.
 *
 * Only what is on the canvas now is asked for while nothing is looking at the source -- enough that
 * the frame it is shown in has its pictures, and no more than that drawn for a scene nobody is in.
 *
 * Graphics thread only. Draws nothing and touches no texture beyond marking it wanted, so it is safe
 * from video_tick.
 */
void planPictures(CreditsSourceData *data)
{
	if (!data->live && !data->staged)
		return;

	const uint64_t frameTime = obs_get_video_frame_time();
	const int canvasHeight = std::max(1, data->document.height);
	/* The speed really played at, which a fit may have worked out rather than the document saying. */
	const double speed = std::max(1.0, data->timeline.speedUsed());
	const bool looking = obs_source_showing(data->source) ||
			     (data->lastRendered != 0 && frameTime - data->lastRendered < kTextureGraceNs);

	std::vector<ChunkRequest> wanted;
	QSet<quint64> seen;

	/* Lists are considered most urgent first, so the first to name a chunk decides how urgent it is. */
	const auto consider = [&](const RollLayoutPtr &layout, const DrawList &list, double urgency, bool byPosition) {
		for (const DrawItem &item : list) {
			const quint64 key = keyOf(*layout, item.source);
			if (!key || seen.contains(key))
				continue;
			seen.insert(key);

			if (auto it = data->textures.find(key); it != data->textures.end()) {
				it->lastWanted = frameTime;
				continue;
			}
			if (auto it = data->ready.find(key); it != data->ready.end()) {
				it->lastWanted = frameTime;
				continue;
			}
			if (data->failed.contains(key))
				continue;

			double soon = urgency;
			if (byPosition)
				soon = item.target.top() > canvasHeight ? (item.target.top() - canvasHeight) / speed
									: 0.0;

			wanted.push_back(ChunkRequest{key, layout, item.source.layer, item.source.chunk, 1.0, soon});
		}
	};

	if (data->staged) {
		const RollFrame frame = currentFrame(data, data->staged->timeline);
		consider(data->staged->layout,
			 composeFrame(*data->staged->layout, frame, ComposeView::canvas(frame, canvasHeight)), 0.0,
			 false);
	}

	if (data->live) {
		const RollLayoutPtr &layout = data->live;
		const RollFrame frame = currentFrame(data, data->timeline);
		consider(layout, liveList(data, frame, canvasHeight), 0.0, false);

		if (looking) {
			ComposeView ahead = ComposeView::canvas(frame, canvasHeight);
			ahead.clipTop = -canvasHeight * 0.5;
			ahead.clipBottom = canvasHeight + std::max<double>(canvasHeight, speed * kLookaheadSeconds);
			consider(layout, composeFrame(*layout, frame, ahead), 0.0, true);

			double t = 0.0;
			bool running = false;
			{
				std::lock_guard<std::mutex> lock(data->stateMutex);
				t = data->rollTime;
				running = data->phase != Phase::Idle && !data->paused;
			}

			if (running && !data->document.manualScroll) {
				/* A roll that only scrolls is covered by the strip just asked for. */
				if (needsLookahead(*layout, frame)) {
					for (double seconds : {1.0, 2.0, kLookaheadSeconds}) {
						const RollFrame later = data->timeline.evaluate(t + seconds);
						consider(layout,
							 composeFrame(*layout, later,
								      ComposeView::canvas(later, canvasHeight)),
							 seconds, false);
					}
				}

				const double travel = data->timeline.travelTime();
				if (data->document.loop && std::isfinite(travel) && travel > 0.0) {
					const double left = travel - std::fmod(t, travel);
					if (left < kLookaheadSeconds) {
						const RollFrame next = data->timeline.evaluate(t + left);
						ComposeView opening = ComposeView::canvas(next, canvasHeight);
						opening.clipBottom =
							canvasHeight + std::max<double>(canvasHeight, speed);
						consider(layout, composeFrame(*layout, next, opening), left, false);
					}
				}
			}
		}
	}

	data->pictures->want(std::move(wanted));
}

/*
 * Puts one chunk that has come back, and is not on the canvas yet, on the GPU -- if this frame's
 * upload has not been spent on something else.
 *
 * Graphics thread only; requires an active graphics context.
 */
void uploadAhead(CreditsSourceData *data)
{
	while (!data->ready.isEmpty() && !uploadSpent(data))
		uploadChunk(data, data->ready.constBegin().key(), false);
}

/*
 * Finds, and with `release` lets go of, every texture nobody has wanted for a while and every picture
 * that came back for a piece nobody wants any more. A piece on a page is wanted as long as anything
 * on its page is: the page goes whole. Returns whether there was anything to let go of.
 *
 * Graphics thread only; with `release`, requires an active graphics context.
 */
bool sweep(CreditsSourceData *data, bool release)
{
	const uint64_t now = obs_get_video_frame_time();
	const auto old = [now](uint64_t wanted) {
		return now - wanted > kTextureGraceNs;
	};

	for (const ChunkTexture &chunk : std::as_const(data->textures)) {
		if (chunk.page >= 0)
			data->pages[chunk.page].lastWanted =
				std::max(data->pages[chunk.page].lastWanted, chunk.lastWanted);
	}
	const auto stale = [&](const ChunkTexture &chunk) {
		return old(chunk.page < 0 ? chunk.lastWanted : data->pages[chunk.page].lastWanted);
	};
	/* A picture still waiting for its upload once the roll has moved past it was wanted too late. */
	const auto late = [&](const CreditsSourceData::ReadyChunk &chunk) {
		return old(chunk.lastWanted);
	};

	const bool any = std::any_of(data->textures.cbegin(), data->textures.cend(), stale) ||
			 std::any_of(data->ready.cbegin(), data->ready.cend(), late);
	if (!any || !release)
		return any;

	data->textures.removeIf([&](auto it) {
		if (!stale(*it))
			return false;
		if (it->page < 0)
			gs_texture_destroy(it->texture);
		return true;
	});
	for (AtlasPage &page : data->pages) {
		if (page.texture && old(page.lastWanted)) {
			gs_texture_destroy(page.texture);
			page = AtlasPage();
		}
	}
	data->ready.removeIf([&](auto it) { return late(*it); });
	return true;
}

void evict(CreditsSourceData *data)
{
	sweep(data, true);
}

/*
 * The same, for a source nothing is drawing.
 *
 * video_render is where pictures are let go of, and a source in a scene nobody is in is ticked every
 * frame and never rendered -- which is how a credit roll spends nearly all of a broadcast. Without
 * this it would hold on to whatever it had the last time it was drawn, the lookahead of a roll that
 * has since been reset included, until it is next shown. What its canvas shows now is still marked
 * wanted every tick by planPictures, so that much stays and the frame it is next shown in has it.
 *
 * Graphics thread only; enters the graphics context itself, and only when there is something to
 * release, so on every tick but the odd one it is a walk over a short table.
 */
void evictUnrendered(CreditsSourceData *data)
{
	if (obs_get_video_frame_time() - data->lastRendered <= kTextureGraceNs || !sweep(data, false))
		return;

	obs_enter_graphics();
	sweep(data, true);
	obs_leave_graphics();
}

/* Graphics thread only; requires an active graphics context. */
void releaseLogoTextures(CreditsSourceData *data)
{
	for (LogoTextures &textures : data->logoTextures) {
		if (textures.frame)
			gs_texture_destroy(textures.frame);
		if (textures.shadow)
			gs_texture_destroy(textures.shadow);
	}
	data->logoTextures.clear();
}

/* Graphics thread only; requires an active graphics context. */
void releaseTextures(CreditsSourceData *data)
{
	for (ChunkTexture &chunk : data->textures) {
		if (chunk.page < 0)
			gs_texture_destroy(chunk.texture);
	}
	for (AtlasPage &page : data->pages)
		gs_texture_destroy(page.texture);
	data->textures.clear();
	data->pages.clear();
	data->ready.clear();
	releaseLogoTextures(data);
}

/*
 * Puts one frame of an animated logo -- or of its shadow -- on the GPU, allocating the texture the
 * first time. The frames of one animation are all the same size -- the decoder guarantees it -- so
 * the texture is allocated once and written over from then on.
 *
 * Graphics thread only; requires an active graphics context.
 */
void uploadLogo(CreditsSourceData *data, const DrawSource &source)
{
	if (source.logo < 0 || source.logo >= data->logoTextures.size())
		return;

	LogoTextures &textures = data->logoTextures[source.logo];
	const bool shadow = source.kind == DrawSource::Kind::LogoShadow;
	gs_texture_t *&texture = shadow ? textures.shadow : textures.frame;
	int &shown = shadow ? textures.shadowShown : textures.frameShown;

	if (shown == source.frame)
		return;

	const QImage image = logoImage(*data->live, source);
	if (image.isNull())
		return;

	if (!texture) {
		texture = createTexture(image, GS_DYNAMIC);
		if (!texture)
			obs_log(LOG_ERROR, "failed to allocate a %dx%d animated logo texture", image.width(),
				image.height());
	} else {
		gs_texture_set_image(texture, image.constBits(), static_cast<uint32_t>(image.bytesPerLine()), false);
	}

	/* Marked as shown even on a failure, so it is not retried once a frame for the whole roll. */
	shown = source.frame;
}

/*
 * Takes a finished layout off the render thread and stages it beside the one on screen.
 *
 * Graphics thread only.
 */
void adoptPendingLayout(CreditsSourceData *data)
{
	/* Asked once per render, answered without the lock on every frame but the one that matters. */
	if (data->hasPendingLayout.load(std::memory_order_acquire)) {
		RollLayoutPtr layout;
		{
			std::lock_guard<std::mutex> lock(data->handoffMutex);
			layout = std::move(data->pendingLayout);
			data->pendingLayout.reset();
			data->hasPendingLayout.store(false, std::memory_order_relaxed);
		}

		if (layout) {
			/* A layout arriving while another is still staged replaces it; that one never showed. */
			StagedLayout staged;
			staged.timeline = timelineFor(*layout, data->document);
			staged.layout = std::move(layout);
			staged.arrived = obs_get_video_frame_time();
			data->staged = std::move(staged);
		}
	}
}

/* Puts the staged layout on screen. Graphics thread only; requires an active graphics context. */
void commitStaged(CreditsSourceData *data)
{
	StagedLayout staged = std::move(*data->staged);
	data->staged.reset();

	/*
	 * The chunk textures stay: they are keyed by what they show, so every section the rebuild did
	 * not change is already on the GPU for the new layout, and the rest age out as nothing wants
	 * them. The logo textures belong to the old layout's list of logos and go with it.
	 */
	releaseLogoTextures(data);

	data->live = std::move(staged.layout);
	data->timeline = std::move(staged.timeline);
	data->logoTextures.resize(data->live->animatedLogos.size());
	data->fellBehind = false;

	std::lock_guard<std::mutex> lock(data->stateMutex);
	data->duration = data->timeline.finishTime();

	/*
	 * An edit re-arms the roll, and the layout for it lands a little after: anything this layout
	 * would have run in that moment is caught up on the next tick rather than skipped -- unless
	 * something has already run since the roll was armed, which can only have been the old layout's.
	 */
	if (!data->cuesFired)
		data->cueClock = -1.0;
}

/*
 * Moves a staged layout one frame closer to the screen, and puts it there once it is ready.
 *
 * Ready means every chunk it would show at the roll's current position is on the GPU. Until then it
 * spends frames' uploads on them and the old layout goes on being drawn, so the frame the new one
 * takes over in has nothing to upload. Since chunk textures are keyed by content, a rebuild that
 * changed one section usually finds everything but that section's chunks already there.
 *
 * Graphics thread only; requires an active graphics context, and must not be called from inside a
 * technique's pass.
 */
void stageLayout(CreditsSourceData *data)
{
	if (!data->staged)
		return;

	const StagedLayout &staged = *data->staged;
	const RollFrame frame = currentFrame(data, staged.timeline);
	const DrawList list =
		composeFrame(*staged.layout, frame, ComposeView::canvas(frame, std::max(1, data->document.height)));

	const bool resident = residentFor(data, *staged.layout, list, false);

	/* With nothing on screen there is nothing for the wait to be smoother than. */
	if (resident || !data->live || obs_get_video_frame_time() - staged.arrived >= kMaxStagingNs)
		commitStaged(data);
}

/* ------------------------------------------------------------------ playback control */

/* Callers must hold stateMutex. */
void resetRollLocked(CreditsSourceData *data)
{
	data->phase = Phase::Idle;
	data->rollTime = 0.0;
	data->delayRemaining = 0.0;
	data->paused = false;
	data->finished = false;
	data->actionPending = false;
	data->actionRemaining = 0.0;
	data->sinceFinish = -1.0;

	/*
	 * A roll going back to its start puts back what its Action sections changed: a restart is a
	 * fresh pass and should find things as the last one did. Queued behind any action still waiting
	 * to run, so nothing slips in after the revert.
	 */
	data->cueClock = -1.0;
	if (data->cuesFired) {
		data->cuesFired = false;
		data->journal->revert(data->journal);
	}
}

/* Callers must hold stateMutex. */
void armRollLocked(CreditsSourceData *data, double startDelay)
{
	resetRollLocked(data);
	data->delayRemaining = startDelay;
	data->phase = startDelay > 0.0 ? Phase::Delaying : Phase::Running;
}

/*
 * A roll started from the top, by whatever asked for it. Lists that follow a file or a sheet are read
 * again for each showing; see refreshLists. Callers must hold stateMutex.
 */
void startRollLocked(CreditsSourceData *data)
{
	refreshLists(data->source, data->document.listSources(true));
	armRollLocked(data, data->startDelay);
}

void armRoll(CreditsSourceData *data)
{
	std::lock_guard<std::mutex> lock(data->stateMutex);
	startRollLocked(data);
}

void resetRoll(CreditsSourceData *data)
{
	std::lock_guard<std::mutex> lock(data->stateMutex);
	resetRollLocked(data);
}

/*
 * How far to advance the roll for one tick, in seconds.
 *
 * `video_tick` reports the wall-clock gap since the last tick, and that gap jitters: a percent or
 * two either side of the frame interval on an idle machine, more whenever anything else on the
 * system takes a moment. Frames are composited on a fixed cadence regardless, so feeding the
 * measured gap straight into the scroll position moves the roll a slightly different distance in
 * each equally-spaced frame. On a page of type that reads as the roll catching -- appearing to
 * stall for an instant and then carry on -- because the eye tracks the text and sees the spacing
 * between successive positions change, not the clock the positions were derived from.
 *
 * A gap close enough to the video's own frame interval to be that jitter is therefore taken as
 * the interval, which lands equal distances on equally-spaced frames and is what makes the
 * movement read as smooth. A gap well outside that band is a real stall -- a dropped frame, a
 * scene collection loading -- and is used as measured, so the roll keeps its timing over anything
 * long enough to be worth keeping it over.
 */
double tickSeconds(float seconds)
{
	struct obs_video_info ovi;
	if (!obs_get_video_info(&ovi) || ovi.fps_num == 0 || ovi.fps_den == 0)
		return seconds;

	const double interval = static_cast<double>(ovi.fps_den) / static_cast<double>(ovi.fps_num);
	const bool withinJitter = seconds > interval * 0.5 && seconds < interval * 1.5;
	return withinJitter ? interval : static_cast<double>(seconds);
}

/*
 * Runs whatever Action sections the roll has reached since the last tick.
 *
 * Each action is a moment in roll time -- its marker crossing its line, plus its own delay -- so the
 * whole question is which moments the clock passed over, which the timeline answers. A loop that
 * went round puts back what the pass that ended changed before the new pass runs anything.
 *
 * Graphics thread only.
 */
void runCues(CreditsSourceData *data)
{
	if (!data->live || data->live->cues.isEmpty())
		return;

	double from = 0.0;
	double to = 0.0;
	{
		std::lock_guard<std::mutex> lock(data->stateMutex);
		if (data->phase != Phase::Running)
			return;
		from = data->cueClock;
		to = data->rollTime;
		data->cueClock = to;
	}

	if (to <= from)
		return;

	/* One moment per action, flattened, with the cue and action it came from beside it. */
	const QVector<ActionCuePlacement> &cues = data->live->cues;
	const QVector<double> &crossings = data->timeline.cueTimes();
	QVector<double> times;
	QVector<QPair<int, int>> owners;
	for (int cue = 0; cue < cues.size() && cue < crossings.size(); ++cue) {
		for (int action = 0; action < cues.at(cue).actions.size(); ++action) {
			const double at = crossings.at(cue);
			times.append(at == RollTimeline::kNever
					     ? at
					     : at + std::max(0.0, cues.at(cue).actions.at(action).delay));
			owners.append({cue, action});
		}
	}

	const CueSweep sweep = data->timeline.sweep(times, from, to);
	if (sweep.before.isEmpty() && sweep.after.isEmpty() && !sweep.wrapped)
		return;

	/* In the order they fall due, so two actions on one target land in the order the roll reached them. */
	const auto inOrder = [&times](QVector<int> hits) {
		std::stable_sort(hits.begin(), hits.end(),
				 [&times](int a, int b) { return times.at(a) < times.at(b); });
		return hits;
	};
	const auto fire = [&](const QVector<int> &hits) {
		for (int hit : inOrder(hits)) {
			const QPair<int, int> &owner = owners.at(hit);
			cues.at(owner.first).actions.at(owner.second).execute(data->source, data->journal);
		}
		if (!hits.isEmpty()) {
			std::lock_guard<std::mutex> lock(data->stateMutex);
			data->cuesFired = true;
		}
	};

	fire(sweep.before);
	if (sweep.wrapped) {
		bool revert = false;
		{
			std::lock_guard<std::mutex> lock(data->stateMutex);
			revert = data->cuesFired;
			data->cuesFired = false;
		}
		if (revert)
			data->journal->revert(data->journal);
	}
	fire(sweep.after);
}

/*
 * Moves the roll on by one tick and does whatever the roll finishing calls for.
 *
 * Where everything *is* is the timeline's business; this only keeps the clock. The roll finishing
 * is the moment roll time passes the timeline's finish -- the strip clearing with nothing holding
 * it open, or a sticky block whose release says so -- and from there the signal goes out and the
 * ending action counts down its delay. That countdown is in real time and runs through a pause, as
 * it always has: pausing a roll that has already ended is not a reason to hold its ending back.
 *
 * Graphics thread only.
 */
void advance(CreditsSourceData *data, double seconds)
{
	const Document &document = data->document;
	const double finishTime = data->timeline.finishTime();

	bool finishedNow = false;
	bool fireAction = false;
	/* The further ending actions whose delay ran out in this step: those in (after, upTo]. */
	double after = 0.0, upTo = -1.0;
	{
		std::lock_guard<std::mutex> lock(data->stateMutex);

		if (data->phase == Phase::Delaying) {
			data->delayRemaining -= seconds;
			if (data->delayRemaining <= 0.0) {
				data->delayRemaining = 0.0;
				data->phase = Phase::Running;
			}
		} else if (data->phase == Phase::Running && !data->paused) {
			data->rollTime += seconds;
		}

		/* Only a roll that has a layout can be over: before the first one lands there is no roll. */
		if (data->phase == Phase::Running && !data->finished && data->live && data->rollTime >= finishTime) {
			data->finished = true;
			finishedNow = true;
			data->sinceFinish = 0.0;
			after = -1.0;
			upTo = 0.0;

			if (document.endingAction.type != EndingActionType::None) {
				if (document.endingAction.delay <= 0.0) {
					fireAction = true;
				} else {
					data->actionPending = true;
					data->actionRemaining = document.endingAction.delay;
				}
			}
		} else if (data->actionPending) {
			data->actionRemaining -= seconds;
			if (data->actionRemaining <= 0.0) {
				data->actionPending = false;
				data->actionRemaining = 0.0;
				fireAction = true;
			}
		}

		if (!finishedNow && data->sinceFinish >= 0.0) {
			after = data->sinceFinish;
			upTo = data->sinceFinish += seconds;
		}
	}

	runCues(data);

	/* Signals and actions run outside the lock so their handlers can call back in. */
	if (finishedNow) {
		emitCreditsFinished(data->source);
		notifyRollFinished(data->source);
	}

	if (fireAction)
		document.endingAction.execute(data->source);

	bool waiting = false;
	for (const EndingActionConfig &action : document.endingActions) {
		const double delay = std::max(0.0, action.delay);
		if (delay > after && delay <= upTo)
			action.execute(data->source);
		waiting = waiting || delay > upTo;
	}
	if (upTo >= 0.0 && !waiting) {
		std::lock_guard<std::mutex> lock(data->stateMutex);
		data->sinceFinish = -1.0;
	}
}

/* ------------------------------------------------------------------------- callbacks */

const char *getName(void *)
{
	return obs_module_text("CreditsMarquee");
}

void getDefaults(obs_data_t *settings)
{
	Document::defaults(settings);
}

/*
 * Writes the in-memory document back to the source's settings.
 *
 * For migrations the source performs on its own: a style preset renamed in the library, whose new
 * name this roll's sections have just been re-pointed at. Without this the rename would be redone
 * from the old settings on every load, and would be lost the moment the library forgot it.
 *
 * Graphics thread only.
 */
void writeDocumentBack(CreditsSourceData *data)
{
	OBSDataAutoRelease settings = obs_source_get_settings(data->source);
	if (!settings)
		return;

	data->document.save(settings);
	/* Kept in step first: the update() this schedules must not read as a content change. */
	data->renderedFrom = data->document.contentOnly();
	obs_source_update(data->source, settings);
}

/* Everything a new timeline is built from without laying the roll out again; see applyPlayback. */
auto playbackOf(const Document &document)
{
	TimelineInputs inputs;
	applyPlayback(&inputs, document);
	return std::make_tuple(inputs.scrollSpeed, inputs.loop, inputs.mode, inputs.fitSeconds, inputs.pageHold,
			       inputs.pageTransition, inputs.pageTransitionTime, inputs.pageAnchor, inputs.pageMargin);
}

/*
 * What the roll takes from outside itself, asked about once a second: the variables OBS supplies, and
 * the length of the media source the roll is fitted to. A change to a variable lays the roll out again
 * only when it changes what is drawn; a change to the length is a new timeline over the same pictures.
 */
void refreshAmbient(CreditsSourceData *data)
{
	Document &document = data->document;
	const QVector<Variable> was = document.ambientVariables;
	if (document.refreshAmbientVariables(QString::fromUtf8(obs_source_get_name(data->source)))) {
		Document content = document.contentOnly();
		Document before = content;
		before.ambientVariables = was;
		const bool redraw = !(content.resolved() == before.resolved());
		data->renderedFrom = std::move(content);
		if (redraw)
			queueRebuild(data);
	}

	const auto previous = playbackOf(document);
	OBSSourceAutoRelease media = document.fitMediaSource.isEmpty()
					     ? nullptr
					     : obs_get_source_by_name(document.fitMediaSource.toUtf8().constData());
	document.fitMediaSeconds = media ? std::max<int64_t>(0, obs_source_media_get_duration(media)) / 1000.0 : 0.0;
	if (data->live && playbackOf(document) != previous) {
		RollTimeline next = timelineFor(*data->live, document);
		{
			std::lock_guard<std::mutex> lock(data->stateMutex);
			data->rollTime = data->timeline.rebase(data->rollTime, next);
			if (data->cueClock >= 0.0)
				data->cueClock = data->timeline.rebase(data->cueClock, next);
			data->duration = next.finishTime();
		}
		data->timeline = std::move(next);
		if (data->staged)
			data->staged->timeline = timelineFor(*data->staged->layout, document);
	}
}

void update(void *raw, obs_data_t *settings)
{
	auto *data = static_cast<CreditsSourceData *>(raw);

	const auto previousPlayback = playbackOf(data->document);

	/*
	 * `load` brings the document up to date against the library, which can rename a preset and
	 * every binding that named it. When it does, what is in `settings` is now the old shape of
	 * this document and has to be replaced -- on the next tick, since we are inside update() and
	 * writing settings from in here is how a source calls itself in a circle.
	 */
	bool migrated = false;
	data->document.load(settings, &migrated);
	if (migrated)
		data->settingsNeedWriteBack = true;

	/*
	 * Only a change to what the roll is made of is worth laying out again. Everything else arrives
	 * through the same call: a scrub sends one per frame of the drag.
	 */
	Document content = data->document.contentOnly();
	const bool contentChanged = !(content == data->renderedFrom);

	/*
	 * What reaches the roll from outside -- a variable set over obs-websocket, new rows for a bound
	 * list -- changes what is drawn and nothing else: the roll is laid out again under the frame and
	 * carries on from where it is.
	 */
	bool restart = false;
	if (contentChanged) {
		Document sameData = data->renderedFrom;
		sameData.variables = content.variables;
		sameData.takeBoundRows(content);
		restart = !(content == sameData);
	}
	if (contentChanged) {
		data->renderedFrom = std::move(content);
		queueRebuild(data);
	}

	/*
	 * A new speed or a loop switched is a new timeline for the same layout, not a new layout. The
	 * roll's time is carried across so the strip stays where it is -- a roll keeps its place when
	 * its speed is adjusted under it.
	 */
	if (!contentChanged && data->live && playbackOf(data->document) != previousPlayback) {
		RollTimeline next = timelineFor(*data->live, data->document);
		{
			std::lock_guard<std::mutex> lock(data->stateMutex);
			data->rollTime = data->timeline.rebase(data->rollTime, next);
			if (data->cueClock >= 0.0)
				data->cueClock = data->timeline.rebase(data->cueClock, next);
			data->duration = next.finishTime();
		}
		data->timeline = std::move(next);
		if (data->staged)
			data->staged->timeline = timelineFor(*data->staged->layout, data->document);
	}

	/*
	 * Content edits invalidate the current position, so a roll that is already running restarts
	 * instead of jumping to a stale time in new content. A playback setting changing is not that,
	 * and dragging the scrub slider does not re-arm the roll once per frame.
	 */
	std::lock_guard<std::mutex> lock(data->stateMutex);
	data->startDelay = data->document.startDelay;
	if (data->phase != Phase::Idle && restart)
		armRollLocked(data, data->startDelay);
}

void *create(obs_data_t *settings, obs_source_t *source)
{
	auto *data = new CreditsSourceData();
	data->source = source;
	data->pictures = ChunkPipeline::create(data->logos, data->animations, kRasterCacheBytes, RenderPriority::Live);
	{
		OBSWeakSourceAutoRelease weak = obs_source_get_weak_source(source);
		data->weakSelf = weak.Get();
	}

	signal_handler_add(obs_source_get_signal_handler(source), "void credits_finished(ptr source)");

	proc_handler_t *procs = obs_source_get_proc_handler(source);
	proc_handler_add(
		procs, "void restart()",
		[](void *param, calldata_t *) { armRoll(static_cast<CreditsSourceData *>(param)); }, data);
	/* What the Start hotkey does: arm a roll that is parked or over, carry on with one that is paused. */
	proc_handler_add(
		procs, "void start()",
		[](void *param, calldata_t *) {
			auto *self = static_cast<CreditsSourceData *>(param);
			std::lock_guard<std::mutex> lock(self->stateMutex);
			if (self->phase == Phase::Idle || self->finished)
				startRollLocked(self);
			else
				self->paused = false;
		},
		data);
	proc_handler_add(
		procs, "void pause()",
		[](void *param, calldata_t *) {
			auto *self = static_cast<CreditsSourceData *>(param);
			std::lock_guard<std::mutex> lock(self->stateMutex);
			self->paused = true;
		},
		data);
	proc_handler_add(
		procs, "void resume()",
		[](void *param, calldata_t *) {
			auto *self = static_cast<CreditsSourceData *>(param);
			std::lock_guard<std::mutex> lock(self->stateMutex);
			self->paused = false;
		},
		data);
	/* What the websocket vendor's GetState reports; see RollControl. */
	proc_handler_add(
		procs,
		"void get_state(out string phase, out float time, out float duration, out bool finished, out bool paused, out int draws)",
		[](void *param, calldata_t *call) {
			auto *self = static_cast<CreditsSourceData *>(param);
			std::lock_guard<std::mutex> lock(self->stateMutex);
			const char *phase = self->phase == Phase::Idle       ? "idle"
					    : self->phase == Phase::Delaying ? "delaying"
					    : self->finished                 ? "finished"
									     : "running";
			calldata_set_string(call, "phase", phase);
			calldata_set_float(call, "time", self->rollTime);
			calldata_set_float(call, "duration", self->duration);
			calldata_set_bool(call, "finished", self->finished);
			calldata_set_bool(call, "paused", self->paused);
			calldata_set_int(call, "draws", self->draws);
		},
		data);

	data->startHotkey = obs_hotkey_register_source(
		source, "ClosingTime.Start", obs_module_text("Hotkey.Start"),
		[](void *param, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
			if (!pressed)
				return;

			auto *self = static_cast<CreditsSourceData *>(param);
			std::unique_lock<std::mutex> lock(self->stateMutex);
			if (self->phase == Phase::Idle || self->finished)
				startRollLocked(self);
			else
				self->paused = false;
		},
		data);

	data->pauseHotkey = obs_hotkey_register_source(
		source, "ClosingTime.Pause", obs_module_text("Hotkey.Pause"),
		[](void *param, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
			if (!pressed)
				return;

			auto *self = static_cast<CreditsSourceData *>(param);
			std::lock_guard<std::mutex> lock(self->stateMutex);
			self->paused = !self->paused;
		},
		data);

	data->restartHotkey = obs_hotkey_register_source(
		source, "ClosingTime.Restart", obs_module_text("Hotkey.Restart"),
		[](void *param, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
			if (pressed)
				armRoll(static_cast<CreditsSourceData *>(param));
		},
		data);

	/*
	 * Opening the designer through the properties window means opening, and then closing, a
	 * window that has nothing to do with what is being edited. This is one of two ways round
	 * that: a hotkey per source, and the Tools menu entry registered below.
	 */
	data->designerHotkey = obs_hotkey_register_source(
		source, "ClosingTime.Designer", obs_module_text("Hotkey.Designer"),
		[](void *param, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
			if (pressed)
				openDesignerForAsync(static_cast<CreditsSourceData *>(param)->source);
		},
		data);

	update(data, settings);

	/*
	 * Where the library stood when this roll was read out of its settings, which the load inside
	 * update() has just brought it up to date against. Anything that moves it from here is a
	 * change this roll has not seen yet -- see the poll in videoTick.
	 */
	data->librarySerial = StyleLibrary::instance().serial();
	return data;
}

void destroy(void *raw)
{
	auto *data = static_cast<CreditsSourceData *>(raw);

	obs_hotkey_unregister(data->startHotkey);
	obs_hotkey_unregister(data->pauseHotkey);
	obs_hotkey_unregister(data->restartHotkey);
	obs_hotkey_unregister(data->designerHotkey);

	closeDesignerFor(data->source);

	obs_enter_graphics();
	releaseTextures(data);
	if (data->effect)
		gs_effect_destroy(data->effect);
	gs_texrender_destroy(data->scratch);
	obs_leave_graphics();

	delete data;
}

uint32_t getWidth(void *raw)
{
	return static_cast<uint32_t>(std::max(1, static_cast<CreditsSourceData *>(raw)->document.width));
}

uint32_t getHeight(void *raw)
{
	return static_cast<uint32_t>(std::max(1, static_cast<CreditsSourceData *>(raw)->document.height));
}

void onShow(void *raw)
{
	auto *data = static_cast<CreditsSourceData *>(raw);
	if (data->document.startOnShow)
		armRoll(data);
}

void onHide(void *raw)
{
	auto *data = static_cast<CreditsSourceData *>(raw);
	if (data->document.startOnShow)
		resetRoll(data);
}

void videoTick(void *raw, float seconds)
{
	auto *data = static_cast<CreditsSourceData *>(raw);

	if (data->settingsNeedWriteBack) {
		data->settingsNeedWriteBack = false;
		writeDocumentBack(data);
	}

	/* An edit that arrived while a layout was in flight; see runRebuild. */
	{
		bool again = false;
		{
			std::lock_guard<std::mutex> lock(data->handoffMutex);
			again = data->rebuildAgain && !data->rebuildInFlight;
			if (again)
				data->rebuildAgain = false;
		}
		if (again)
			queueRebuild(data);
	}

	/*
	 * A style the library changed underneath this roll -- edited in another OBS window, imported,
	 * or hand-edited -- is pulled in here. Before the manual-scroll branch below, because a roll
	 * parked for editing is exactly the one somebody is restyling.
	 *
	 * Asking the file whether it moved is a `stat`, so it is asked for on the render thread and
	 * this tick only compares the library's serial against the one this roll last saw.
	 */
	data->libraryPollElapsed += seconds;
	if (data->libraryPollElapsed >= kLibraryPollSeconds) {
		data->libraryPollElapsed = 0.0;
		refreshAmbient(data);

		/*
		 * One poll in the queue at a time for the whole machine. Every roll asks once a second,
		 * and the render thread can be busy for a while: without this the asks pile up behind it
		 * and are answered back to back, all of them the same answer.
		 */
		static std::atomic<bool> pollQueued{false};
		if (!pollQueued.exchange(true, std::memory_order_acq_rel)) {
			postRenderJob([] {
				pollQueued.store(false, std::memory_order_release);
				StyleLibrary::instance().pollForChanges();
			});
		}
	}

	if (const quint64 serial = StyleLibrary::instance().serial(); serial != data->librarySerial) {
		data->librarySerial = serial;

		/* A rebuild only when a style bound to *this* document actually moved. */
		if (data->document.refreshLinkedPresets()) {
			queueRebuild(data);
			/*
			 * Saved as well as redrawn. The refreshed copy is this roll's fallback on a
			 * machine without the library, and a rename it just followed has to survive a
			 * restart -- both of which mean the settings, not just the pictures.
			 */
			writeDocumentBack(data);
		}
	}

	/*
	 * Nothing moves while the roll is parked under manual scroll: the roll cannot finish and the
	 * ending action cannot fire. The phase is left exactly as playback set it, so switching the
	 * mode back off resumes from a state update() already knows how to re-arm.
	 */
	if (!data->document.manualScroll)
		advance(data, tickSeconds(seconds));

	/*
	 * Collected here as well as in video_render, because only a source something is showing is
	 * rendered and every source is ticked: a picture drawn for a roll nobody is looking at has to
	 * be taken off the pipeline's hands by somebody, or the plan below asks for it again every frame.
	 */
	receiveChunks(data);

	/* After the clock has moved, so the plan is for the frame about to be drawn. */
	planPictures(data);

	evictUnrendered(data);
}

/* ------------------------------------------------------------------------- drawing */

/*
 * The one shader the source draws with: a premultiplied texture, blended in linear light, at an
 * opacity.
 *
 * The pictures are drawn by QPainter, premultiplied, in sRGB -- the gamma-encoded values a screen
 * shows. The source is sRGB-aware, so OBS composites what it draws in linear light the way it does
 * its own sources, and onto an HDR canvas correctly. So each texel is unpremultiplied, decoded to
 * linear, premultiplied again and scaled by the draw's opacity; the framebuffer encodes it back on
 * the way out. The opacity scales all four channels because the colors are premultiplied: scaling
 * the alpha alone would leave the color at full strength on top of a background the blend no longer
 * takes away, which glows rather than fades.
 *
 * The edge fade is the same per-pixel ramp `edgeFadeAt` computes for the designer, worked out from
 * where each pixel lands on the canvas; `fade_on` is off for a draw that does not fade -- a card.
 *
 * Written out here rather than shipped as a .effect file because it is forty lines and because a
 * data file is one more thing that has to be found at runtime on three platforms.
 */
const char *const kRollEffectSource = R"(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform float alpha;
uniform float fade_top;
uniform float fade_bottom;
uniform float canvas_height;
uniform float fade_on;

sampler_state textureSampler {
	Filter   = Linear;
	AddressU = Clamp;
	AddressV = Clamp;
};

struct VertData {
	float4 pos : POSITION;
	float2 uv  : TEXCOORD0;
};

struct VertOut {
	float4 pos : POSITION;
	float2 uv  : TEXCOORD0;
	float2 canvas : TEXCOORD1;
};

VertOut VSDefault(VertData vert_in)
{
	VertOut vert_out;
	vert_out.pos = mul(float4(vert_in.pos.xyz, 1.0), ViewProj);
	vert_out.uv  = vert_in.uv;
	vert_out.canvas = vert_in.pos.xy;
	return vert_out;
}

float edge_ramp(float distance, float over)
{
	if (over <= 0.0)
		return 1.0;
	float p = saturate(distance / over);
	return p * p * (3.0 - 2.0 * p);
}

float srgb_to_linear_channel(float u)
{
	return (u <= 0.04045) ? (u / 12.92) : pow((u + 0.055) / 1.055, 2.4);
}

float4 PSDraw(VertOut vert_in) : TARGET
{
	float4 rgba = image.Sample(textureSampler, vert_in.uv);
	float3 straight = rgba.rgb / max(rgba.a, 0.0001);
	float3 linear_rgb = float3(srgb_to_linear_channel(straight.r), srgb_to_linear_channel(straight.g),
				   srgb_to_linear_channel(straight.b));
	float y = vert_in.canvas.y;
	float fade = lerp(1.0, edge_ramp(y, fade_top) * edge_ramp(canvas_height - y, fade_bottom), fade_on);
	return float4(linear_rgb * rgba.a, rgba.a) * (alpha * fade);
}

float4 PSComposite(VertOut vert_in) : TARGET
{
	float y = vert_in.canvas.y;
	float fade = lerp(1.0, edge_ramp(y, fade_top) * edge_ramp(canvas_height - y, fade_bottom), fade_on);
	return image.Sample(textureSampler, vert_in.uv) * (alpha * fade);
}

technique Draw
{
	pass
	{
		vertex_shader = VSDefault(vert_in);
		pixel_shader  = PSDraw(vert_in);
	}
}

technique Composite
{
	pass
	{
		vertex_shader = VSDefault(vert_in);
		pixel_shader  = PSComposite(vert_in);
	}
}
)";

/*
 * The shader, compiled on first use. Returns null when the device would not compile it, and only
 * tries once: a shader that failed to compile will not compile on the next frame either, and a
 * compiler error logged sixty times a second is a log nobody can read.
 *
 * Graphics thread only; requires an active graphics context.
 */
gs_effect_t *rollEffect(CreditsSourceData *data)
{
	if (data->effectTried)
		return data->effect;

	data->effectTried = true;

	char *errors = nullptr;
	data->effect = gs_effect_create(kRollEffectSource, "closing-time-roll.effect", &errors);
	if (!data->effect) {
		obs_log(LOG_ERROR, "could not compile the credit roll shader: %s",
			errors ? errors : "no error reported");
	} else {
		data->imageParam = gs_effect_get_param_by_name(data->effect, "image");
		data->alphaParam = gs_effect_get_param_by_name(data->effect, "alpha");
		data->fadeTopParam = gs_effect_get_param_by_name(data->effect, "fade_top");
		data->fadeBottomParam = gs_effect_get_param_by_name(data->effect, "fade_bottom");
		data->canvasHeightParam = gs_effect_get_param_by_name(data->effect, "canvas_height");
		data->fadeOnParam = gs_effect_get_param_by_name(data->effect, "fade_on");
	}

	bfree(errors);
	return data->effect;
}

double srgbToLinear(double u)
{
	return u <= 0.04045 ? u / 12.92 : std::pow((u + 0.055) / 1.055, 2.4);
}

void drawBackground(const QColor &color, int width, int height, bool linear)
{
	if (color.alpha() <= 0)
		return;

	gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	gs_eparam_t *colorParam = gs_effect_get_param_by_name(solid, "color");

	/* The color is chosen in sRGB; drawn into a linear framebuffer, it has to arrive linear. */
	const auto channel = [linear](double value) {
		return static_cast<float>(linear ? srgbToLinear(value) : value);
	};

	struct vec4 value;
	vec4_set(&value, channel(color.redF()), channel(color.greenF()), channel(color.blueF()),
		 static_cast<float>(color.alphaF()));
	gs_effect_set_vec4(colorParam, &value);

	while (gs_effect_loop(solid, "Solid"))
		gs_draw_sprite(nullptr, 0, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
}

/*
 * Draws textured quads, `target` in canvas pixels and `source` in the texture's own, sending those
 * that follow one another from the same texture -- the pieces on a page of the atlas -- as one draw.
 *
 * Built vertex by vertex rather than through gs_draw_sprite_subregion, because the scroll position
 * is fractional and that call is not: it takes whole texels, so a picture cut at the canvas's edge
 * would end short of it by the fraction that was dropped -- a sliver along the bottom that content
 * entering from below appears to pop through rather than slide into.
 *
 * Inside an effect's pass. `flush` before the pass ends.
 */
struct QuadBatch {
	gs_eparam_t *image = nullptr;
	gs_texture_t *texture = nullptr;
	int quads = 0;
	int draws = 0;

	void add(gs_texture_t *from, const QRectF &target, const QRectF &source)
	{
		const double width = gs_texture_get_width(from);
		const double height = gs_texture_get_height(from);
		if (width <= 0.0 || height <= 0.0 || target.isEmpty())
			return;

		/* libobs's immediate buffer holds 512 vertices. */
		if (from != texture || quads == 85)
			flush();
		if (!quads) {
			texture = from;
			gs_effect_set_texture(image, from);
			gs_render_start(false);
		}
		++quads;

		const auto x0 = static_cast<float>(target.left());
		const auto x1 = static_cast<float>(target.right());
		const auto y0 = static_cast<float>(target.top());
		const auto y1 = static_cast<float>(target.bottom());
		const auto u0 = static_cast<float>(source.left() / width);
		const auto u1 = static_cast<float>(source.right() / width);
		const auto v0 = static_cast<float>(source.top() / height);
		const auto v1 = static_cast<float>(source.bottom() / height);

		/* Two triangles, wound as libobs winds its own sprites: tl, tr, bl and bl, tr, br. */
		const float corners[6][4] = {{x0, y0, u0, v0}, {x1, y0, u1, v0}, {x0, y1, u0, v1},
					     {x0, y1, u0, v1}, {x1, y0, u1, v0}, {x1, y1, u1, v1}};
		for (const auto &corner : corners) {
			gs_texcoord(corner[2], corner[3], 0);
			gs_vertex2f(corner[0], corner[1]);
		}
	}

	void flush()
	{
		if (quads) {
			gs_render_stop(GS_TRIS);
			++draws;
		}
		quads = 0;
	}
};

/*
 * The texture a draw takes its pixels from, or null when it is not on the GPU, and `at`, the
 * rectangle of that texture they are in. `offset`, for a piece, comes back as where that rectangle
 * sits in the piece's full rows.
 */
gs_texture_t *textureFor(CreditsSourceData *data, const DrawSource &source, QPoint *offset, QRect *at)
{
	*offset = QPoint();

	if (source.kind == DrawSource::Kind::Chunk) {
		const auto it = data->textures.constFind(keyOf(*data->live, source));
		if (it == data->textures.constEnd())
			return nullptr;
		*offset = it->offset;
		*at = it->at;
		return it->texture;
	}

	if (source.logo < 0 || source.logo >= data->logoTextures.size())
		return nullptr;

	const LogoTextures &textures = data->logoTextures.at(source.logo);
	const bool shadow = source.kind == DrawSource::Kind::LogoShadow;
	gs_texture_t *texture = shadow ? textures.shadow : textures.frame;
	if (!texture || (shadow ? textures.shadowShown : textures.frameShown) != source.frame)
		return nullptr;
	*at = QRect(0, 0, static_cast<int>(gs_texture_get_width(texture)),
		    static_cast<int>(gs_texture_get_height(texture)));
	return texture;
}

void videoRender(void *raw, gs_effect_t *)
{
	auto *data = static_cast<CreditsSourceData *>(raw);

	adoptPendingLayout(data);
	receiveChunks(data);

	/*
	 * Everything this frame draws goes on the GPU before the pass that draws it is started, rather
	 * than being allocated part-way through one: a technique's pass is a poor place to create a
	 * resource, and gs_effect_loop may run its body more than once. A rebuilt roll is staged first,
	 * so that the frame it takes over in draws it rather than the one it replaced.
	 */
	stageLayout(data);

	const int canvasWidth = std::max(1, data->document.width);
	const int canvasHeight = std::max(1, data->document.height);

	gs_effect_t *effect = rollEffect(data);
	/* Without the shader there is no linear decode, so the framebuffer is left as it was. */
	const bool linear = effect != nullptr;
	const bool previousSrgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(linear);

	drawBackground(data->document.background, canvasWidth, canvasHeight, linear);

	if (!data->live || data->live->isEmpty()) {
		gs_enable_framebuffer_srgb(previousSrgb);
		return;
	}

	const RollFrame frame = currentFrame(data, data->timeline);
	const DrawList list = liveList(data, frame, canvasHeight);

	/*
	 * What is on the canvas now goes up now, whatever the budget says. A picture that is not back
	 * yet is simply not drawn this frame -- which, for a roll that is playing, is a section arriving
	 * a few frames after its own top edge, and worth a line in the log. A roll parked or scrubbed
	 * to somewhere new is expected to wait for its pictures, and says nothing.
	 */
	data->lastRendered = obs_get_video_frame_time();
	const bool resident = residentFor(data, *data->live, list, true);
	/* The plan from this frame's tick may predate a layout committed just now; make sure it is asked for. */
	if (!resident)
		planPictures(data);
	if (!resident && !data->fellBehind) {
		bool playing = false;
		{
			std::lock_guard<std::mutex> lock(data->stateMutex);
			playing = data->phase == Phase::Running && !data->paused && !data->document.manualScroll;
		}
		if (playing) {
			data->fellBehind = true;
			obs_log(LOG_WARNING,
				"'%s' drew a frame before all of its pictures were ready; rasterizing is behind",
				obs_source_get_name(data->source));
		}
	}

	uploadAhead(data);
	evict(data);

	for (const DrawItem &item : list) {
		if (item.source.kind != DrawSource::Kind::Chunk)
			uploadLogo(data, item.source);
	}

	/*
	 * The shader's own parameters were looked up when it compiled. The base effect is drawn from
	 * only when it did not, and has an image and nothing else: no opacity and no fade.
	 */
	gs_eparam_t *imageParam = data->imageParam;
	gs_eparam_t *const alphaParam = effect ? data->alphaParam : nullptr;
	gs_eparam_t *const fadeOnParam = effect ? data->fadeOnParam : nullptr;
	if (!effect) {
		effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		imageParam = gs_effect_get_param_by_name(effect, "image");
	}
	const bool fades = data->document.edgeFadeTop > 0 || data->document.edgeFadeBottom > 0;

	/*
	 * Premultiplied, because the pictures are -- see RollRenderer::rasterize. It is also what OBS
	 * itself expects of a source: a straight-alpha blend applied to the alpha channel as well writes
	 * alpha squared into any texture the source is first drawn into -- a filter, a nested scene, a
	 * transition -- and every antialiased edge comes out thinner there.
	 */
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);

	/* The pictures of one run, each over the ones before it, as they are. Inside an effect loop. */
	QuadBatch batch{imageParam};
	/* The draw to make of an item: null when it has no picture, or none of it falls on the picture. */
	const auto fit = [&](const DrawItem &item, QRectF *target, QRectF *source) -> gs_texture_t * {
		QPoint offset;
		QRect at;
		gs_texture_t *texture = textureFor(data, item.source, &offset, &at);
		/* A piece's picture is its ink alone; the draw is fitted to the part of the piece it covers. */
		*target = item.target;
		*source = item.sourceRect;
		if (!texture || (item.source.kind == DrawSource::Kind::Chunk &&
				 !fitToPicture(item, offset, at.size(), target, source)))
			return nullptr;
		source->translate(at.topLeft());
		return texture;
	};
	const auto drawRun = [&](const DrawRun &run) {
		for (int index = run.begin; index < run.end; ++index) {
			QRectF target;
			QRectF source;
			if (gs_texture_t *texture = fit(list.at(index), &target, &source))
				batch.add(texture, target, source);
		}
		batch.flush();
	};
	const auto setShown = [&](double alpha, bool fading) {
		if (alphaParam)
			gs_effect_set_float(alphaParam, static_cast<float>(alpha));
		/* All of them every time: an effect forgets what it was told when a technique ends. */
		if (fadeOnParam) {
			gs_effect_set_float(fadeOnParam, fading ? 1.0f : 0.0f);
			gs_effect_set_float(data->fadeTopParam, static_cast<float>(data->document.edgeFadeTop));
			gs_effect_set_float(data->fadeBottomParam, static_cast<float>(data->document.edgeFadeBottom));
			gs_effect_set_float(data->canvasHeightParam, static_cast<float>(canvasHeight));
		}
	};

	/*
	 * A roll is drawn piece by piece -- a line, a logo, a panel -- and pieces lie over one another.
	 * Drawn straight to the frame that is right as long as each is drawn whole. A run that is shown
	 * at less than full strength, or fades toward the frame's edges, is not: a faded line over a
	 * faded panel lets the panel through the line. So such a run is put together first, in linear
	 * light as the frame is, in a float target the size of the canvas, and that is shown faded --
	 * unless none of its pieces lies over another, when fading each as it is drawn is the same thing.
	 */
	const auto ink = [&](const DrawItem &item) {
		QRectF target;
		QRectF source;
		return fit(item, &target, &source) ? target : QRectF();
	};
	for (const DrawRun &run : drawRuns(list, fades, ink)) {
		const DrawItem &first = list.at(run.begin);
		if (!run.flatten || !alphaParam) {
			setShown(first.alpha, fades && first.edgeFade);
			while (gs_effect_loop(effect, "Draw"))
				drawRun(run);
			continue;
		}

		if (!data->scratch)
			data->scratch = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
		gs_texrender_reset(data->scratch);
		if (!gs_texrender_begin(data->scratch, static_cast<uint32_t>(canvasWidth),
					static_cast<uint32_t>(canvasHeight)))
			continue;

		struct vec4 clear;
		vec4_zero(&clear);
		gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
		gs_ortho(0.0f, static_cast<float>(canvasWidth), 0.0f, static_cast<float>(canvasHeight), -100.0f,
			 100.0f);
		setShown(1.0, false);
		while (gs_effect_loop(effect, "Draw"))
			drawRun(run);
		gs_texrender_end(data->scratch);

		gs_texture_t *flattened = gs_texrender_get_texture(data->scratch);
		setShown(first.alpha, fades && first.edgeFade);
		while (gs_effect_loop(effect, "Composite")) {
			batch.add(flattened, QRectF(0, 0, canvasWidth, canvasHeight),
				  QRectF(0, 0, canvasWidth, canvasHeight));
			batch.flush();
		}
	}
	data->draws = batch.draws;

	gs_blend_state_pop();
	gs_enable_framebuffer_srgb(previousSrgb);
}

/* ------------------------------------------------------------------------ properties */

bool onOpenDesigner(obs_properties_t *, obs_property_t *, void *raw)
{
	openDesignerFor(static_cast<CreditsSourceData *>(raw)->source);
	return false;
}

/*
 * The scrub position and its warning are only worth showing while the roll is actually parked;
 * with playback running they describe nothing.
 */
bool onManualScrollChanged(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	const bool manual = obs_data_get_bool(settings, "manual_scroll");

	for (const char *name : {"scroll_position", "manual_scroll_warning"}) {
		if (obs_property_t *property = obs_properties_get(props, name))
			obs_property_set_visible(property, manual);
	}

	return true;
}

/*
 * Shows the rows the playback settings leave meaningful: the speed only while nothing is fitting it
 * (and only when scrolling -- pages have no speed), the length only while fitting, and the page
 * settings only for a roll played as pages.
 */
bool onPlaybackChanged(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	const bool pages = playbackModeFromId(obs_data_get_string(settings, "playback_mode"), PlaybackMode::Scroll) ==
			   PlaybackMode::Pages;
	const bool fit = obs_data_get_bool(settings, "fit_duration");

	const auto setVisible = [props](const char *name, bool visible) {
		if (obs_property_t *property = obs_properties_get(props, name))
			obs_property_set_visible(property, visible);
	};
	setVisible("scroll_speed", !pages && !fit);
	setVisible("fit_seconds", fit);
	setVisible("fit_media_source", fit);
	setVisible("pages_group", pages);
	/* A fitted roll's pages hold for whatever the fit works out. */
	setVisible("page_hold", pages && !fit);
	return true;
}

/* Shows only the fields the selected ending action actually uses. */
bool onEndingActionChanged(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	const EndingActionType type =
		endingActionFromId(obs_data_get_string(settings, "ea_type"), EndingActionType::None);

	const auto setVisible = [props](const char *name, bool visible) {
		if (obs_property_t *property = obs_properties_get(props, name))
			obs_property_set_visible(property, visible);
	};

	setVisible("ea_scene", type == EndingActionType::SwitchScene);
	setVisible("ea_filter_source", type == EndingActionType::SetFilterEnabled);
	setVisible("ea_filter_name", type == EndingActionType::SetFilterEnabled);
	setVisible("ea_filter_mode", type == EndingActionType::SetFilterEnabled);
	setVisible("ea_hotkey", type == EndingActionType::FireHotkey);
	setVisible("ea_item_scene", type == EndingActionType::SetSourceVisible);
	setVisible("ea_item_source", type == EndingActionType::SetSourceVisible);
	setVisible("ea_item_mode", type == EndingActionType::SetSourceVisible);
	const bool cue = type == EndingActionType::GalleryCue;
	const QString command = QString::fromUtf8(obs_data_get_string(settings, "ea_gallery_command"));
	const bool leaves = cue && command != QLatin1String("clear");
	setVisible("ea_gallery_source", cue);
	setVisible("ea_gallery_command", cue);
	setVisible("ea_gallery_item", cue && command == QLatin1String("show"));
	setVisible("ea_gallery_end", leaves);
	setVisible("ea_gallery_seconds",
		   leaves && strcmp(obs_data_get_string(settings, "ea_gallery_end"), "fade") == 0);
	setVisible("ea_delay", type != EndingActionType::None);

	return true;
}

/* Adds every name to the list, in natural order -- "Scene 2" before "Scene 10". */
void addNamesInOrder(obs_property_t *list, QStringList names)
{
	naturalSort(names);
	for (const QString &name : names) {
		const QByteArray utf8 = name.toUtf8();
		obs_property_list_add_string(list, utf8.constData(), utf8.constData());
	}
}

void fillSceneList(obs_property_t *list)
{
	char **names = obs_frontend_get_scene_names();
	if (!names)
		return;

	QStringList scenes;
	for (char **name = names; *name; ++name)
		scenes.append(QString::fromUtf8(*name));
	bfree(names);

	addNamesInOrder(list, std::move(scenes));
}

/*
 * The names of the sources `accept` takes, from `obs_enum_all_sources` -- scenes included, which
 * `obs_enum_sources` leaves out.
 */
QStringList sourceNames(bool (*accept)(obs_source_t *))
{
	struct Walk {
		bool (*accept)(obs_source_t *);
		QStringList names;
	} walk{accept, {}};

	obs_enum_all_sources(
		[](void *param, obs_source_t *source) {
			auto *state = static_cast<Walk *>(param);
			const char *name = obs_source_get_name(source);
			if (name && *name && state->accept(source))
				state->names.append(QString::fromUtf8(name));
			return true;
		},
		&walk);

	return walk.names;
}

void fillFilterList(obs_property_t *list, const char *sourceName)
{
	if (!sourceName || !*sourceName)
		return;

	OBSSourceAutoRelease target = obs_get_source_by_name(sourceName);
	if (!target)
		return;

	obs_source_enum_filters(
		target,
		[](obs_source_t *, obs_source_t *filter, void *param) {
			if (const char *name = obs_source_get_name(filter))
				obs_property_list_add_string(static_cast<obs_property_t *>(param), name, name);
		},
		list);
}

bool onFilterSourceChanged(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	obs_property_t *list = obs_properties_get(props, "ea_filter_name");
	if (!list)
		return false;

	obs_property_list_clear(list);
	obs_property_list_add_string(list, "", "");
	fillFilterList(list, obs_data_get_string(settings, "ea_filter_source"));
	return true;
}

void fillHotkeyList(obs_property_t *list)
{
	obs_enum_hotkeys(
		[](void *param, obs_hotkey_id, obs_hotkey_t *hotkey) {
			auto *target = static_cast<obs_property_t *>(param);

			const QString name = QString::fromUtf8(obs_hotkey_get_name(hotkey));
			QString partner;
			QString label = QString::fromUtf8(obs_hotkey_get_description(hotkey));

			if (obs_hotkey_get_registerer_type(hotkey) == OBS_HOTKEY_REGISTERER_SOURCE) {
				auto *weak = static_cast<obs_weak_source_t *>(obs_hotkey_get_registerer(hotkey));
				OBSSourceAutoRelease owner = obs_weak_source_get_source(weak);
				if (owner) {
					partner = QString::fromUtf8(obs_source_get_name(owner));
					label = QStringLiteral("%1: %2").arg(partner, label);
				}
			}

			const QString value = EndingActionConfig::encodeHotkey(name, partner);
			obs_property_list_add_string(target, label.toUtf8().constData(), value.toUtf8().constData());
			return true;
		},
		list);
}

obs_properties_t *getProperties(void *raw)
{
	auto *data = static_cast<CreditsSourceData *>(raw);
	obs_properties_t *props = obs_properties_create();

	obs_properties_add_button2(props, "open_designer", obs_module_text("OpenDesigner"), onOpenDesigner, data);

	obs_properties_add_int(props, "width", obs_module_text("Width"), 16, 8192, 1);
	obs_properties_add_int(props, "height", obs_module_text("Height"), 16, 8192, 1);
	obs_properties_add_color_alpha(props, "background", obs_module_text("BackgroundColor"));

	/* How the roll is played: scrolled, or as pages that each hold and give way to the next. */
	obs_property_t *mode = obs_properties_add_list(props, "playback_mode", obs_module_text("PlaybackMode"),
						       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(mode, obs_module_text("PlaybackMode.Scroll"), "scroll");
	obs_property_list_add_string(mode, obs_module_text("PlaybackMode.Pages"), "pages");
	obs_property_set_long_description(mode, obs_module_text("PlaybackMode.Tip"));
	obs_property_set_modified_callback(mode, onPlaybackChanged);

	obs_property_t *speed =
		obs_properties_add_float(props, "scroll_speed", obs_module_text("ScrollSpeed"), 1.0, 2000.0, 1.0);
	obs_property_float_set_suffix(speed, " px/s");

	/*
	 * Fit to a length: the speed -- or, played as pages, the hold -- is worked out so the roll ends
	 * when the music does. The speed row goes away while it is on, since it is no longer the answer.
	 */
	obs_property_t *fit = obs_properties_add_bool(props, "fit_duration", obs_module_text("FitDuration"));
	obs_property_set_long_description(fit, obs_module_text("FitDuration.Tip"));
	obs_property_set_modified_callback(fit, onPlaybackChanged);
	obs_property_t *fitSeconds =
		obs_properties_add_float(props, "fit_seconds", obs_module_text("FitSeconds"), 1.0, 86400.0, 0.5);
	obs_property_float_set_suffix(fitSeconds, " s");
	obs_property_set_long_description(fitSeconds, obs_module_text("FitSeconds.Tip"));

	/* Or the length of a media source, asked of it as it plays, in place of a number typed here. */
	obs_property_t *fitMedia = obs_properties_add_list(props, "fit_media_source", obs_module_text("FitMediaSource"),
							   OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_set_long_description(fitMedia, obs_module_text("FitMediaSource.Tip"));
	obs_property_list_add_string(fitMedia, obs_module_text("FitMediaSource.None"), "");
	obs_enum_sources(
		[](void *list, obs_source_t *source) {
			if (obs_source_get_output_flags(source) & OBS_SOURCE_CONTROLLABLE_MEDIA)
				obs_property_list_add_string(static_cast<obs_property_t *>(list),
							     obs_source_get_name(source), obs_source_get_name(source));
			return true;
		},
		fitMedia);

	/* The pages' own settings, shown only for a roll played as pages. */
	obs_properties_t *pages = obs_properties_create();
	obs_property_t *hold =
		obs_properties_add_float(pages, "page_hold", obs_module_text("PageHold"), 0.0, 3600.0, 0.1);
	obs_property_float_set_suffix(hold, " s");
	obs_property_t *transition = obs_properties_add_list(pages, "page_transition",
							     obs_module_text("PageTransition"), OBS_COMBO_TYPE_LIST,
							     OBS_COMBO_FORMAT_STRING);
	for (const char *id : {"cut", "fade", "crossfade", "slide"}) {
		const std::string key = std::string("PageTransition.") + id;
		obs_property_list_add_string(transition, obs_module_text(key.c_str()), id);
	}
	obs_property_t *transitionTime = obs_properties_add_float(
		pages, "page_transition_time", obs_module_text("PageTransitionTime"), 0.0, 60.0, 0.05);
	obs_property_float_set_suffix(transitionTime, " s");
	obs_property_t *anchor = obs_properties_add_list(pages, "page_anchor", obs_module_text("PageAnchor"),
							 OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(anchor, obs_module_text("PageAnchor.Top"), "top");
	obs_property_list_add_string(anchor, obs_module_text("PageAnchor.Center"), "center");
	obs_property_list_add_string(anchor, obs_module_text("PageAnchor.Bottom"), "bottom");
	obs_property_t *margin =
		obs_properties_add_int(pages, "page_margin", obs_module_text("PageMargin"), 0, 4096, 4);
	obs_property_int_set_suffix(margin, " px");
	obs_property_set_long_description(margin, obs_module_text("PageMargin.Tip"));
	obs_properties_add_group(props, "pages_group", obs_module_text("PagesGroup"), OBS_GROUP_NORMAL, pages);

	/* A soft edge where the roll enters and leaves the frame, instead of a cut. */
	obs_property_t *fadeTop =
		obs_properties_add_int(props, "edge_fade_top", obs_module_text("EdgeFadeTop"), 0, 4096, 4);
	obs_property_int_set_suffix(fadeTop, " px");
	obs_property_set_long_description(fadeTop, obs_module_text("EdgeFade.Tip"));
	obs_property_t *fadeBottom =
		obs_properties_add_int(props, "edge_fade_bottom", obs_module_text("EdgeFadeBottom"), 0, 4096, 4);
	obs_property_int_set_suffix(fadeBottom, " px");
	obs_property_set_long_description(fadeBottom, obs_module_text("EdgeFade.Tip"));

	obs_properties_add_int(props, "lead_in", obs_module_text("LeadIn"), 0, 20000, 10);
	obs_properties_add_int(props, "lead_out", obs_module_text("LeadOut"), 0, 20000, 10);

	obs_properties_add_bool(props, "start_on_show", obs_module_text("StartOnShow"));
	obs_properties_add_float(props, "start_delay", obs_module_text("StartDelay"), 0.0, 600.0, 0.1);
	obs_properties_add_bool(props, "loop", obs_module_text("Loop"));

	/*
	 * Scrubbing by hand, for looking at a section in the middle of a long roll without waiting
	 * for the roll to scroll there. The slider is a share of the full travel rather than a pixel
	 * offset, so it keeps its meaning as the content underneath it is edited.
	 */
	obs_property_t *manual = obs_properties_add_bool(props, "manual_scroll", obs_module_text("ManualScroll"));
	obs_property_set_long_description(manual, obs_module_text("ManualScroll.Tip"));
	obs_property_set_modified_callback(manual, onManualScrollChanged);

	obs_property_t *position = obs_properties_add_float_slider(props, "scroll_position",
								   obs_module_text("ScrollPosition"), 0.0, 100.0, 0.1);
	obs_property_float_set_suffix(position, " %");
	obs_property_set_long_description(position, obs_module_text("ScrollPosition.Tip"));

	/*
	 * The setting saves with the scene collection like every other one here, so it is perfectly
	 * possible to leave it on and go live with a roll that never moves. Saying so is the whole
	 * of the guard: silently turning it off at some later moment would be its own surprise.
	 */
	obs_property_t *warning = obs_properties_add_text(props, "manual_scroll_warning",
							  obs_module_text("ManualScroll.Warning"), OBS_TEXT_INFO);
	obs_property_text_set_info_type(warning, OBS_TEXT_INFO_WARNING);

	obs_properties_t *ending = obs_properties_create();

	obs_property_t *actionList = obs_properties_add_list(ending, "ea_type", obs_module_text("EndingAction"),
							     OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	for (EndingActionType type : allEndingActionTypes())
		obs_property_list_add_string(actionList, endingActionName(type), endingActionId(type));
	obs_property_set_modified_callback(actionList, onEndingActionChanged);

	obs_property_t *sceneList = obs_properties_add_list(ending, "ea_scene", obs_module_text("EndingAction.Scene"),
							    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	fillSceneList(sceneList);

	obs_property_t *filterSource = obs_properties_add_list(ending, "ea_filter_source",
							       obs_module_text("EndingAction.FilterSource"),
							       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(filterSource, "", "");
	/* Inputs only, as it always has been: what `obs_enum_sources` walks. */
	addNamesInOrder(filterSource, sourceNames([](obs_source_t *source) {
				return obs_source_get_type(source) == OBS_SOURCE_TYPE_INPUT;
			}));
	obs_property_set_modified_callback(filterSource, onFilterSourceChanged);

	obs_properties_add_list(ending, "ea_filter_name", obs_module_text("EndingAction.Filter"), OBS_COMBO_TYPE_LIST,
				OBS_COMBO_FORMAT_STRING);

	obs_property_t *filterMode = obs_properties_add_list(ending, "ea_filter_mode",
							     obs_module_text("EndingAction.FilterMode"),
							     OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(filterMode, obs_module_text("EndingAction.FilterMode.Enable"), "enable");
	obs_property_list_add_string(filterMode, obs_module_text("EndingAction.FilterMode.Disable"), "disable");
	obs_property_list_add_string(filterMode, obs_module_text("EndingAction.FilterMode.Toggle"), "toggle");

	obs_property_t *hotkeyList = obs_properties_add_list(ending, "ea_hotkey",
							     obs_module_text("EndingAction.Hotkey"),
							     OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	fillHotkeyList(hotkeyList);

	obs_property_t *itemScene = obs_properties_add_list(ending, "ea_item_scene",
							    obs_module_text("EndingAction.ItemScene"),
							    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(itemScene, obs_module_text("EndingAction.ItemScene.All"), "");
	fillSceneList(itemScene);

	obs_property_t *itemSource = obs_properties_add_list(ending, "ea_item_source",
							     obs_module_text("EndingAction.ItemSource"),
							     OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(itemSource, "", "");
	/* Anything a scene item can be backed by: inputs, and scenes nested in other scenes. */
	addNamesInOrder(itemSource, sourceNames([](obs_source_t *source) {
				const obs_source_type type = obs_source_get_type(source);
				return type == OBS_SOURCE_TYPE_INPUT || type == OBS_SOURCE_TYPE_SCENE;
			}));

	obs_property_t *itemMode = obs_properties_add_list(ending, "ea_item_mode",
							   obs_module_text("EndingAction.ItemMode"),
							   OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(itemMode, obs_module_text("EndingAction.ItemMode.Show"), "enable");
	obs_property_list_add_string(itemMode, obs_module_text("EndingAction.ItemMode.Hide"), "disable");
	obs_property_list_add_string(itemMode, obs_module_text("EndingAction.FilterMode.Toggle"), "toggle");

	obs_property_t *gallery = obs_properties_add_list(ending, "ea_gallery_source",
							  obs_module_text("Designer.Action.Gallery"),
							  OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(gallery, "", "");
	addNamesInOrder(gallery, sourceNames([](obs_source_t *source) {
				return strcmp(obs_source_get_unversioned_id(source), kGallerySourceId) == 0;
			}));
	obs_property_t *command = obs_properties_add_list(ending, "ea_gallery_command",
							  obs_module_text("Designer.Action.GalleryCommand"),
							  OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	for (const char *id : {"show", "next", "clear"})
		obs_property_list_add_string(
			command, obs_module_text((std::string("Designer.Action.Gallery.") + id).c_str()), id);
	/* Typed or pasted: a path, as the gallery lists it. The designer's own editor offers a picker. */
	obs_properties_add_path(ending, "ea_gallery_item", obs_module_text("Designer.Action.GalleryItem"),
				OBS_PATH_FILE, nullptr, nullptr);
	obs_property_t *galleryEnd = obs_properties_add_list(ending, "ea_gallery_end", obs_module_text("Gallery.End"),
							     OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(galleryEnd, obs_module_text("Designer.Action.GalleryEnd.Default"), "");
	obs_property_list_add_string(galleryEnd, obs_module_text("Gallery.End.Hold"), "hold");
	obs_property_list_add_string(galleryEnd, obs_module_text("Gallery.End.Fade"), "fade");
	obs_property_float_set_suffix(obs_properties_add_float(ending, "ea_gallery_seconds",
							       obs_module_text("Gallery.Seconds"), 0.1, 3600.0, 0.1),
				      " s");
	for (obs_property_t *property : {command, galleryEnd})
		obs_property_set_modified_callback(property, onEndingActionChanged);

	obs_property_t *delay =
		obs_properties_add_float(ending, "ea_delay", obs_module_text("EndingAction.Delay"), 0.0, 600.0, 0.1);
	obs_property_float_set_suffix(delay, " s");

	obs_properties_add_group(props, "ending_action_group", obs_module_text("EndingActionGroup"), OBS_GROUP_NORMAL,
				 ending);

	return props;
}

struct obs_source_info creditsSourceInfo = {};

} // namespace

void registerCreditsSource()
{
	creditsSourceInfo.id = kCreditsSourceId;
	creditsSourceInfo.type = OBS_SOURCE_TYPE_INPUT;
	/*
	 * sRGB-aware: the source blends in linear light, the way OBS's own sources do, which is also what
	 * lets OBS put it on an HDR canvas correctly. See kRollEffectSource.
	 */
	creditsSourceInfo.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB;
	creditsSourceInfo.icon_type = OBS_ICON_TYPE_TEXT;
	creditsSourceInfo.get_name = getName;
	creditsSourceInfo.create = create;
	creditsSourceInfo.destroy = destroy;
	creditsSourceInfo.get_width = getWidth;
	creditsSourceInfo.get_height = getHeight;
	creditsSourceInfo.get_defaults = getDefaults;
	creditsSourceInfo.get_properties = getProperties;
	creditsSourceInfo.update = update;
	creditsSourceInfo.show = onShow;
	creditsSourceInfo.hide = onHide;
	creditsSourceInfo.video_tick = videoTick;
	creditsSourceInfo.video_render = videoRender;

	obs_register_source(&creditsSourceInfo);
}

} // namespace closingtime
