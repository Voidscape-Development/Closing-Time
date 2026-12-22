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

#include "render/Icons.hpp"

#include <QDir>
#include <QHash>
#include <QMutex>
#include <QPainter>
#include <QSvgRenderer>

#include <memory>

namespace closingtime {

namespace {

const QString kIconRoot = QStringLiteral(":/closing-time/icons/");

/* One lock for the lot: icons are drawn from the render thread and from the designer's picker. */
QMutex iconLock;

/* The parsed icon, or null. Call with the lock held. */
QSvgRenderer *iconRenderer(const QString &name)
{
	static QHash<QString, std::shared_ptr<QSvgRenderer>> cache;
	auto it = cache.find(name);
	if (it == cache.end()) {
		auto renderer = std::make_shared<QSvgRenderer>();
		if (name.contains(QLatin1Char('/')) || !renderer->load(kIconRoot + name + QStringLiteral(".svg")))
			renderer.reset();
		it = cache.insert(name, renderer);
	}
	return it->get();
}

} // namespace

const QStringList &iconNames()
{
	static const QStringList names = [] {
		QStringList found;
		for (const QString &file :
		     QDir(kIconRoot).entryList({QStringLiteral("*.svg")}, QDir::Files, QDir::Name))
			found.append(file.chopped(4));
		return found;
	}();
	return names;
}

qreal iconAspect(const QString &name)
{
	const QMutexLocker locker(&iconLock);
	QSvgRenderer *renderer = iconRenderer(name);
	const QRectF box = renderer ? renderer->viewBoxF() : QRectF();
	return box.height() > 0.0 ? box.width() / box.height() : 1.0;
}

void paintIcon(QPainter *painter, const QString &name, const QRectF &rect)
{
	/* Straight from the vectors, at whatever size and offset the painter is working at. */
	const QMutexLocker locker(&iconLock);
	if (QSvgRenderer *renderer = iconRenderer(name))
		renderer->render(painter, rect);
}

QImage iconImage(const QString &name, int height)
{
	const QMutexLocker locker(&iconLock);
	QSvgRenderer *renderer = iconRenderer(name);
	if (!renderer || height < 1)
		return QImage();

	const QRectF box = renderer->viewBoxF();
	const int width = std::max(1, qRound(height * (box.height() > 0.0 ? box.width() / box.height() : 1.0)));
	QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
	image.fill(Qt::transparent);
	QPainter painter(&image);
	painter.setRenderHint(QPainter::Antialiasing);
	renderer->render(&painter, QRectF(0, 0, width, height));
	/* Whatever the file was drawn in, what is kept is its shape, in white. */
	painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
	painter.fillRect(image.rect(), Qt::white);
	return image;
}

} // namespace closingtime
