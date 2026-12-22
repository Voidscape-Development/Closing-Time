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

#include <QImage>
#include <QStringList>

class QPainter;

namespace closingtime {

/*
 * The built-in icon pack: platform marks and general-purpose symbols, compiled into the module so a
 * roll that names one draws it on any machine. An icon is a silhouette -- it is drawn in the ink of
 * the text it sits beside -- and is named by its file: `icon:twitch` as a logo, `{icon:twitch}` in
 * text. See src/icons/README.md for where the artwork comes from.
 */

/* Every icon's name, sorted. */
const QStringList &iconNames();

/* The icon's width as a multiple of its height; 1 for a name that is not an icon. */
qreal iconAspect(const QString &name);

/*
 * Draws the icon filling `rect`. Only its shape is meant to be used: whoever draws one inks its
 * alpha, so the color a file happens to be drawn in never shows. Nothing for an unknown name.
 */
void paintIcon(QPainter *painter, const QString &name, const QRectF &rect);

/* The icon as a picture `height` pixels tall, or a null image for an unknown name. */
QImage iconImage(const QString &name, int height);

} // namespace closingtime
