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

namespace closingtime {

/*
 * Closing Gallery: a source that shows nothing until it is told to. An item -- an image or a video
 * out of its list -- comes in on a cue, and leaves on the next one or by itself after a time. What
 * cues it is the roll (an Action section's "Cue A Closing Gallery"), a hotkey, or anything that
 * can call a proc.
 */
void registerGallerySource();

} // namespace closingtime
