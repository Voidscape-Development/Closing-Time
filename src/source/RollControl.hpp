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

#pragma once

#include <obs.h>

#include <QStringList>

namespace closingtime {

/*
 * Driving a roll from outside OBS, through obs-websocket.
 *
 * Stream-control tools -- a Stream Deck, a show-control system, a script on another machine -- talk
 * to OBS over obs-websocket, and a roll is otherwise only reachable through hotkeys, which those
 * tools can fire but cannot ask anything of. So the plugin registers a vendor, `closing-time`, with:
 *
 *   Start, Pause, Resume, Restart   { "sourceName": "..." }
 *       What the hotkeys do. Start arms a roll that is parked or over and carries on with one that
 *       is paused.
 *   GetState                        { "sourceName": "..." }
 *       { "phase": "idle" | "delaying" | "running" | "finished", "time": seconds of roll time,
 *         "duration": seconds to the finish (-1 for a loop or a hold that never ends),
 *         "finished": bool, "paused": bool }
 *   SetList                         { "sourceName": "...", "feed": "name", "rows": "delimited text",
 *                                     "append": bool }
 *       Gives every list bound to `feed:name` these rows, one per line with its cells delimited as
 *       in a CSV file -- in place of the rows it has or, with append, after them. { "changed": bool }
 *   RefreshLists                    { "sourceName": "..." }
 *       Reads every list bound to a file or a link again, in the background. { "sources": count }
 *
 * and a vendor event, RollFinished { "sourceName": "..." }, beside the credits_finished signal.
 *
 * Every response carries "ok", and "error" when it is false -- a source that is not there, or not a
 * credit roll. obs-websocket is optional: without it none of this is registered and nothing else
 * changes.
 */

/* Registers the vendor. obs-websocket only accepts this from obs_module_post_load. */
void registerRollControl();

/*
 * Reads `sources` -- files or links that lists of the roll are bound to -- on a worker thread and
 * gives the roll their rows when they arrive. A source that cannot be read leaves its lists alone.
 */
void refreshLists(obs_source_t *source, const QStringList &sources);

/* Waits out any read still running; for unload, before this module's code is unmapped. */
void finishListReads();

/* Tells anyone listening over obs-websocket that `source` has finished. */
void notifyRollFinished(obs_source_t *source);

} // namespace closingtime
