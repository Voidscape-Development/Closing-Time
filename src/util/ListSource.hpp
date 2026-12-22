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

#include "util/CsvParser.hpp"

namespace closingtime {

/*
 * Reads a delimited table from a file or from an http(s) address. A Google Sheets link is read
 * through the sheet's CSV export, so the link from the address bar works as it is for a sheet
 * anyone with the link can view. A null delimiter is guessed from the text. Blocks until the rows
 * are in or the read has failed, so it is for a dialog or a worker thread, never for a frame.
 */
bool readListSource(const QString &source, QChar delimiter, CsvTable *table, QString *error);

} // namespace closingtime
