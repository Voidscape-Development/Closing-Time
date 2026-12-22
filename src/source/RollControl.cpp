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

#include "source/RollControl.hpp"

#include <obs.hpp>
#include <plugin-support.h>

/* The API header uses both without including them. */
#include <cassert>
#include <cmath>
#include <cstring>

#include "model/CreditsModel.hpp"
#include "source/CreditsSource.hpp"
#include "third-party/obs-websocket-api.h"
#include "util/ListSource.hpp"

#include <QHash>
#include <QThreadPool>

namespace closingtime {

namespace {

obs_websocket_vendor vendor = nullptr;

/*
 * The credit roll a request names, or null with `response` already saying why. A source of any
 * other type is refused rather than poked: its proc handler may have a "restart" that means
 * something else entirely.
 */
OBSSourceAutoRelease rollFor(obs_data_t *request, obs_data_t *response)
{
	const char *name = obs_data_get_string(request, "sourceName");
	if (!name || !*name) {
		obs_data_set_bool(response, "ok", false);
		obs_data_set_string(response, "error", "sourceName is required");
		return nullptr;
	}

	OBSSourceAutoRelease source = obs_get_source_by_name(name);
	if (!source) {
		obs_data_set_bool(response, "ok", false);
		obs_data_set_string(response, "error", "no source by that name");
		return nullptr;
	}

	if (std::strcmp(obs_source_get_unversioned_id(source), kCreditsSourceId) != 0) {
		obs_data_set_bool(response, "ok", false);
		obs_data_set_string(response, "error", "that source is not a credit roll");
		return nullptr;
	}

	return source;
}

/* A request that is one call to the roll's own proc handler: start, pause, resume, restart. */
void callProc(obs_data_t *request, obs_data_t *response, const char *proc)
{
	OBSSourceAutoRelease source = rollFor(request, response);
	if (!source)
		return;

	calldata_t call = {};
	proc_handler_call(obs_source_get_proc_handler(source), proc, &call);
	calldata_free(&call);
	obs_data_set_bool(response, "ok", true);
}

void getState(obs_data_t *request, obs_data_t *response, void *)
{
	OBSSourceAutoRelease source = rollFor(request, response);
	if (!source)
		return;

	calldata_t call = {};
	proc_handler_call(obs_source_get_proc_handler(source), "get_state", &call);

	const char *phase = calldata_string(&call, "phase");
	const double duration = calldata_float(&call, "duration");

	obs_data_set_bool(response, "ok", true);
	obs_data_set_string(response, "phase", phase ? phase : "idle");
	obs_data_set_double(response, "time", calldata_float(&call, "time"));
	/* JSON has no infinity: a roll that never ends says so with -1. */
	obs_data_set_double(response, "duration", std::isfinite(duration) ? duration : -1.0);
	obs_data_set_bool(response, "finished", calldata_bool(&call, "finished"));
	obs_data_set_bool(response, "paused", calldata_bool(&call, "paused"));

	calldata_free(&call);
}

/*
 * The roll's own variables, read and written through its settings: that is where they are kept, and
 * an update is the one way in that OBS makes safe from any thread.
 */
void getVariables(obs_data_t *request, obs_data_t *response, void *)
{
	OBSSourceAutoRelease source = rollFor(request, response);
	if (!source)
		return;

	OBSDataAutoRelease settings = obs_source_get_settings(source);
	OBSDataAutoRelease values = obs_data_create();
	for (const Variable &variable : loadVariables(settings))
		obs_data_set_string(values, variable.name.toUtf8().constData(), variable.value.toUtf8().constData());
	obs_data_set_bool(response, "ok", true);
	obs_data_set_obj(response, "variables", values);
}

void setVariable(obs_data_t *request, obs_data_t *response, void *)
{
	OBSSourceAutoRelease source = rollFor(request, response);
	if (!source)
		return;

	OBSDataAutoRelease settings = obs_source_get_settings(source);
	Document document;
	document.variables = loadVariables(settings);
	const bool named = !QString::fromUtf8(obs_data_get_string(request, "name")).trimmed().isEmpty();
	if (named && document.setVariable(QString::fromUtf8(obs_data_get_string(request, "name")),
					  QString::fromUtf8(obs_data_get_string(request, "value")))) {
		saveVariables(settings, document.variables);
		obs_source_update(source, settings);
	}
	obs_data_set_bool(response, "ok", named);
	if (!named)
		obs_data_set_string(response, "error", "name is required");
}

/* A list's rows, pushed: every list of the roll bound to `feed:<feed>` takes them through its own mapping. */
void setList(obs_data_t *request, obs_data_t *response, void *)
{
	OBSSourceAutoRelease source = rollFor(request, response);
	if (!source)
		return;

	const QString feed = QString::fromUtf8(obs_data_get_string(request, "feed")).trimmed();
	const QString text = QString::fromUtf8(obs_data_get_string(request, "rows"));
	const CsvTable table = parseCsv(text, guessDelimiter(text.left(64 * 1024)));

	OBSDataAutoRelease settings = obs_source_get_settings(source);
	Document document;
	document.load(settings);
	const bool changed = !feed.isEmpty() &&
			     document.fillLists(
				     [&](const ListBinding &binding) {
					     return binding.feed().compare(feed, Qt::CaseInsensitive) == 0 ? &table
													   : nullptr;
				     },
				     obs_data_get_bool(request, "append"));
	if (changed) {
		document.save(settings);
		obs_source_update(source, settings);
	}
	obs_data_set_bool(response, "ok", !feed.isEmpty());
	obs_data_set_bool(response, "changed", changed);
	if (feed.isEmpty())
		obs_data_set_string(response, "error", "feed is required");
}

void refreshListsRequest(obs_data_t *request, obs_data_t *response, void *)
{
	OBSSourceAutoRelease source = rollFor(request, response);
	if (!source)
		return;

	OBSDataAutoRelease settings = obs_source_get_settings(source);
	Document document;
	document.load(settings);
	const QStringList sources = document.listSources(false);
	refreshLists(source, sources);
	obs_data_set_bool(response, "ok", true);
	obs_data_set_int(response, "sources", sources.size());
}

} // namespace

void refreshLists(obs_source_t *source, const QStringList &sources)
{
	if (sources.isEmpty())
		return;

	/*
	 * Off this thread, which may be the one drawing frames: a source can take seconds to answer.
	 * The roll is read again once the rows are in -- it may have been edited meanwhile -- and
	 * changed through an update, which is the one way in that OBS makes safe from any thread.
	 */
	QThreadPool::globalInstance()->start([roll = OBSSource(source), sources] {
		QHash<QString, CsvTable> tables;
		for (const QString &from : sources) {
			QString error;
			if (!readListSource(from, QChar(), &tables[from], &error)) {
				tables.remove(from);
				obs_log(LOG_WARNING, "'%s': could not read the list at %s: %s; keeping the rows it has",
					obs_source_get_name(roll), from.toUtf8().constData(),
					error.toUtf8().constData());
			}
		}

		OBSDataAutoRelease settings = obs_source_get_settings(roll);
		Document document;
		document.load(settings);
		const bool changed = document.fillLists([&](const ListBinding &binding) {
			const auto found = tables.constFind(binding.source);
			return found != tables.constEnd() ? &*found : nullptr;
		});
		if (changed) {
			document.save(settings);
			obs_source_update(roll, settings);
		}
	});
}

void finishListReads()
{
	QThreadPool::globalInstance()->waitForDone();
}

void registerRollControl()
{
	vendor = obs_websocket_register_vendor("closing-time");
	if (!vendor) {
		obs_log(LOG_INFO, "obs-websocket is not available; credit rolls cannot be driven over it");
		return;
	}

	obs_websocket_vendor_register_request(
		vendor, "Start",
		[](obs_data_t *request, obs_data_t *response, void *) { callProc(request, response, "start"); },
		nullptr);
	obs_websocket_vendor_register_request(
		vendor, "Pause",
		[](obs_data_t *request, obs_data_t *response, void *) { callProc(request, response, "pause"); },
		nullptr);
	obs_websocket_vendor_register_request(
		vendor, "Resume",
		[](obs_data_t *request, obs_data_t *response, void *) { callProc(request, response, "resume"); },
		nullptr);
	obs_websocket_vendor_register_request(
		vendor, "Restart",
		[](obs_data_t *request, obs_data_t *response, void *) { callProc(request, response, "restart"); },
		nullptr);
	obs_websocket_vendor_register_request(vendor, "GetState", getState, nullptr);
	obs_websocket_vendor_register_request(vendor, "GetVariables", getVariables, nullptr);
	obs_websocket_vendor_register_request(vendor, "SetVariable", setVariable, nullptr);
	obs_websocket_vendor_register_request(vendor, "SetList", setList, nullptr);
	obs_websocket_vendor_register_request(vendor, "RefreshLists", refreshListsRequest, nullptr);

	obs_log(LOG_INFO, "credit rolls can be driven over obs-websocket as vendor 'closing-time'");
}

void notifyRollFinished(obs_source_t *source)
{
	if (!vendor || !source)
		return;

	OBSDataAutoRelease event = obs_data_create();
	obs_data_set_string(event, "sourceName", obs_source_get_name(source));
	obs_websocket_vendor_emit_event(vendor, "RollFinished", event);
}

} // namespace closingtime
