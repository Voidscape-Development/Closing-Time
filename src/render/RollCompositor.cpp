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

#include "render/RollCompositor.hpp"

#include <limits>

#include <QPainter>
#include <QtMath>

#include <algorithm>

namespace closingtime {

namespace {

/*
 * Adds a draw, cut to the view's rows. The source rectangle is cut by the same share as the target,
 * so a picture drawn at another size than its own -- a logo frame fitted to its box -- is cut in the
 * right place too.
 */
void addDraw(DrawList *list, const ComposeView &view, const DrawSource &source, const QRectF &target,
	     const QRectF &sourceRect, double alpha, double clipLeft = -std::numeric_limits<double>::infinity(),
	     double clipRight = std::numeric_limits<double>::infinity(), bool edgeFade = false)
{
	if (target.isEmpty() || sourceRect.isEmpty() || alpha <= 0.0)
		return;

	const double top = std::max(target.top(), view.clipTop);
	const double bottom = std::min(target.bottom(), view.clipBottom);
	if (bottom <= top)
		return;

	/* Cut across as well when asked -- a divider part way through drawing itself on. */
	const double left = std::max(target.left(), clipLeft);
	const double right = std::min(target.right(), clipRight);
	if (right <= left)
		return;

	const double perRow = sourceRect.height() / target.height();
	const double perColumn = sourceRect.width() / target.width();
	DrawItem item;
	item.source = source;
	item.target = QRectF(left, top, right - left, bottom - top);
	item.sourceRect = QRectF(sourceRect.left() + (left - target.left()) * perColumn,
				 sourceRect.top() + (top - target.top()) * perRow, (right - left) * perColumn,
				 (bottom - top) * perRow);
	item.alpha = std::min(1.0, alpha);
	item.edgeFade = edgeFade;
	list->append(item);
}

/*
 * The columns of the view a layer may be drawn into, as {clipLeft, clipRight}: everything, unless it
 * is a divider drawing itself on, which shows only the span drawn so far -- worked out from where its
 * middle is on the canvas. Only a view that is the canvas has a "so far": the roll laid end to end
 * shows every divider whole. Returns false when nothing of it is drawn yet.
 */
bool revealClip(const RollLayer &layer, const ComposeView &view, double *clipLeft, double *clipRight)
{
	*clipLeft = -std::numeric_limits<double>::infinity();
	*clipRight = std::numeric_limits<double>::infinity();
	if (!layer.reveal.active() || view.canvasHeight <= 0.0 || view.blocks != ComposeView::Blocks::Timeline)
		return true;

	const double anchorY = view.stripTop + layer.reveal.anchor * view.scale;
	const double progress = layer.reveal.progress(anchorY, view.canvasHeight);
	if (progress <= 0.0)
		return false;
	if (progress < 1.0) {
		const QPair<double, double> span = layer.reveal.drawnSpan(progress);
		*clipLeft = span.first * view.scale;
		*clipRight = span.second * view.scale;
	}
	return true;
}

/* Every chunk of one layer, with the layer's origin at `originTop` view pixels. */
void emitLayer(DrawList *list, const RollLayout &layout, int layerIndex, double originTop, const ComposeView &view,
	       double alpha, bool edgeFade)
{
	const RollLayer &layer = layout.layers.at(layerIndex);
	const double width = qCeil(layer.width * view.scale);

	/* A layer wholly off the view is most of a long roll: rejected whole, not piece by piece. */
	if (originTop + qFloor(layer.pictureTop * view.scale) >= view.clipBottom ||
	    originTop + qCeil((layer.pictureTop + layer.pictureHeight) * view.scale) <= view.clipTop)
		return;

	double clipLeft = 0.0;
	double clipRight = 0.0;
	if (!revealClip(layer, view, &clipLeft, &clipRight))
		return;

	for (int chunk = 0; chunk < layer.chunkCount(); ++chunk) {
		const ChunkRows rows = chunkRows(layer, chunk, view.scale);
		const double top = originTop + rows.top;
		/* Cheap rejection before any rectangle is built: most of a long roll is off the view. */
		if (top >= view.clipBottom || top + rows.height <= view.clipTop)
			continue;

		DrawSource source;
		source.kind = DrawSource::Kind::Chunk;
		source.layer = layerIndex;
		source.chunk = chunk;
		addDraw(list, view, source, QRectF(0.0, top, width, rows.height), QRectF(0.0, 0.0, width, rows.height),
			alpha, clipLeft, clipRight, edgeFade);
	}
}

/* One animated logo, its shadow under it, with its owner's origin at `originTop`. */
void emitLogo(DrawList *list, const RollLayout &layout, const RollFrame &frame, int index, double originTop,
	      double originStripTop, const ComposeView &view, double alpha, bool edgeFade)
{
	const AnimatedLogoPlacement &placement = layout.animatedLogos.at(index);
	if (!placement.animation || placement.animation->frames.isEmpty())
		return;

	const double elapsed = index < frame.logoElapsedMs.size() ? frame.logoElapsedMs.at(index) : 0.0;
	const int frameIndex = logoFrameAt(*placement.animation, elapsed, placement.playback.loop);
	if (frameIndex < 0 || frameIndex >= placement.animation->frames.size())
		return;

	/* An animated image in a divider drawing itself on is cut with the rest of it. */
	double clipLeft = -std::numeric_limits<double>::infinity();
	double clipRight = std::numeric_limits<double>::infinity();
	if (placement.block < 0) {
		for (const RollLayer &layer : layout.layers) {
			if (layer.kind == RollLayer::Kind::Section && layer.section == placement.section &&
			    layer.reveal.active()) {
				if (!revealClip(layer, view, &clipLeft, &clipRight))
					return;
				break;
			}
		}
	}

	const qreal scale = view.scale;
	/* A logo is placed in strip space; its owner's origin is where that space starts, here. */
	const double top = originTop + (placement.rect.top() - originStripTop) * scale;

	if (frameIndex < placement.shadowFrames.size()) {
		const QImage &shadow = placement.shadowFrames.at(frameIndex);
		DrawSource source;
		source.kind = DrawSource::Kind::LogoShadow;
		source.logo = index;
		source.frame = frameIndex;
		const QPointF at = placement.rect.topLeft() + placement.shadowOffset;
		addDraw(list, view, source,
			QRectF(at.x() * scale, top + placement.shadowOffset.y() * scale, shadow.width() * scale,
			       shadow.height() * scale),
			QRectF(QPointF(0, 0), shadow.size()), alpha, clipLeft, clipRight, edgeFade);
	}

	const QImage &image = placement.animation->frames.at(frameIndex).image;
	DrawSource source;
	source.kind = DrawSource::Kind::LogoFrame;
	source.logo = index;
	source.frame = frameIndex;
	addDraw(list, view, source,
		QRectF(placement.rect.left() * scale, top, placement.rect.width() * scale,
		       placement.rect.height() * scale),
		QRectF(QPointF(0, 0), image.size()), alpha, clipLeft, clipRight, edgeFade);
}

} // namespace

ComposeView ComposeView::canvas(const RollFrame &frame, int canvasHeight)
{
	ComposeView view;
	view.scale = 1.0;
	view.stripTop = canvasHeight - frame.offset;
	view.clipTop = 0.0;
	view.clipBottom = canvasHeight;
	view.blocks = Blocks::Timeline;
	view.canvasHeight = canvasHeight;
	return view;
}

double edgeFadeAt(const ComposeView &view, double y)
{
	const auto ramp = [](double distance, double over) {
		if (over <= 0.0)
			return 1.0;
		const double p = std::clamp(distance / over, 0.0, 1.0);
		return p * p * (3.0 - 2.0 * p);
	};
	return ramp(y - view.fadeEdgeTop, view.fadeTop) * ramp(view.fadeEdgeBottom - y, view.fadeBottom);
}

namespace {

/*
 * One page of a roll played as pages: every section laid out in its range of the strip, with its
 * logos, and every card whose slot is in it drawn in that slot -- at the page's own position and
 * opacity. A page is not cut to its range: what a section paints past its own box, a shadow or a
 * panel's outset, is drawn as it is in the scrolling roll, and nothing from another page is drawn.
 */
void emitPage(DrawList *list, const RollLayout &layout, const RollFrame &frame, const PageFrame &page,
	      const ComposeView &view, int group)
{
	const int first = list->size();
	const auto onPage = [&page](double stripY) {
		return stripY >= page.top && stripY < page.bottom;
	};

	ComposeView pageView = view;
	pageView.stripTop = page.stripTop * view.scale;

	QVector<int> sections;
	for (int index = 0; index < layout.layers.size(); ++index) {
		const RollLayer &layer = layout.layers.at(index);
		if (layer.kind != RollLayer::Kind::Section || !onPage(layer.sectionTop))
			continue;
		emitLayer(list, layout, index, pageView.stripTop, pageView, page.alpha, true);
		sections.append(layer.section);
	}

	for (int index = 0; index < layout.animatedLogos.size(); ++index) {
		const AnimatedLogoPlacement &placement = layout.animatedLogos.at(index);
		if (placement.block < 0 && sections.contains(placement.section))
			emitLogo(list, layout, frame, index, pageView.stripTop, 0.0, pageView, page.alpha, true);
	}

	for (int block = 0; block < layout.blocks.size(); ++block) {
		const StickyBlockPlacement &placement = layout.blocks.at(block);
		if (placement.layer < 0 || !onPage(placement.rect.top()))
			continue;

		const double top = pageView.stripTop + placement.rect.top() * view.scale;
		emitLayer(list, layout, placement.layer, top, pageView, page.alpha, true);
		for (int index = 0; index < layout.animatedLogos.size(); ++index) {
			if (layout.animatedLogos.at(index).block == block)
				emitLogo(list, layout, frame, index, top, placement.rect.top(), pageView, page.alpha,
					 true);
		}
	}
	/* A page and everything on it comes and goes as one. */
	for (int index = first; index < list->size(); ++index)
		(*list)[index].group = group;
}

} // namespace

DrawList composeFrame(const RollLayout &layout, const RollFrame &frame, const ComposeView &view)
{
	DrawList list;
	if (layout.isEmpty())
		return list;

	/* A roll played as pages, looked at as the canvas: the pages on show, oldest first. */
	if (frame.paged && view.blocks == ComposeView::Blocks::Timeline) {
		for (int page = 0; page < frame.pages.size(); ++page)
			emitPage(&list, layout, frame, frame.pages.at(page), view, page);
		return list;
	}

	/* The roll itself: every section, in order, then the logos playing in its holes. */
	for (int index = 0; index < layout.layers.size(); ++index) {
		if (layout.layers.at(index).kind == RollLayer::Kind::Section)
			emitLayer(&list, layout, index, view.stripTop, view, 1.0, true);
	}

	for (int index = 0; index < layout.animatedLogos.size(); ++index) {
		if (layout.animatedLogos.at(index).block < 0)
			emitLogo(&list, layout, frame, index, view.stripTop, 0.0, view, 1.0, true);
	}

	/*
	 * Then the blocks, over everything: a pinned card is what the rest of the roll runs behind.
	 * Each is followed by its own logos, at its own opacity, so a card fading up brings its
	 * artwork up with it.
	 */
	for (int block = 0; block < layout.blocks.size(); ++block) {
		const StickyBlockPlacement &placement = layout.blocks.at(block);
		if (placement.layer < 0)
			continue;

		double top = 0.0;
		double alpha = 1.0;
		/* A card fades at the edges only while it moves with the roll; held, it stands apart from it. */
		bool fades = true;
		if (view.blocks == ComposeView::Blocks::InSlots) {
			top = view.stripTop + placement.rect.top() * view.scale;
		} else {
			if (block >= frame.blocks.size() || !frame.blocks.at(block).showing)
				continue;
			top = frame.blocks.at(block).top * view.scale;
			alpha = frame.blocks.at(block).alpha;
			fades = !frame.blocks.at(block).held;
		}

		emitLayer(&list, layout, placement.layer, top, view, alpha, fades);

		for (int index = 0; index < layout.animatedLogos.size(); ++index) {
			if (layout.animatedLogos.at(index).block == block)
				emitLogo(&list, layout, frame, index, top, placement.rect.top(), view, alpha, fades);
		}
	}

	return list;
}

bool fitToPicture(const DrawItem &item, QPoint offset, QSize size, QRectF *target, QRectF *source)
{
	const QRectF picture{QPointF(offset), QSizeF(size)};
	const QRectF visible = item.sourceRect.intersected(picture);
	if (visible.isEmpty())
		return false;

	const double perX = item.target.width() / item.sourceRect.width();
	const double perY = item.target.height() / item.sourceRect.height();

	*target = QRectF(item.target.left() + (visible.left() - item.sourceRect.left()) * perX,
			 item.target.top() + (visible.top() - item.sourceRect.top()) * perY, visible.width() * perX,
			 visible.height() * perY);
	*source = visible.translated(-QPointF(offset));
	return true;
}

QVector<DrawSource> chunksIn(const DrawList &list)
{
	QVector<DrawSource> chunks;
	for (const DrawItem &item : list) {
		if (item.source.kind == DrawSource::Kind::Chunk && !chunks.contains(item.source))
			chunks.append(item.source);
	}
	return chunks;
}

QImage logoImage(const RollLayout &layout, const DrawSource &source)
{
	if (source.logo < 0 || source.logo >= layout.animatedLogos.size())
		return QImage();

	const AnimatedLogoPlacement &placement = layout.animatedLogos.at(source.logo);
	if (source.kind == DrawSource::Kind::LogoShadow)
		return source.frame >= 0 && source.frame < placement.shadowFrames.size()
			       ? placement.shadowFrames.at(source.frame)
			       : QImage();

	if (source.kind == DrawSource::Kind::LogoFrame && placement.animation && source.frame >= 0 &&
	    source.frame < placement.animation->frames.size())
		return placement.animation->frames.at(source.frame).image;

	return QImage();
}

namespace {

/* Whether any two rectangles overlap. Sorted by top, so each is tried only against those starting above its bottom. */
bool anyOverlap(QVector<QRectF> rects)
{
	std::sort(rects.begin(), rects.end(), [](const QRectF &a, const QRectF &b) { return a.top() < b.top(); });
	for (int i = 0; i < rects.size(); ++i) {
		for (int j = i + 1; j < rects.size() && rects.at(j).top() < rects.at(i).bottom(); ++j) {
			if (rects.at(i).intersects(rects.at(j)))
				return true;
		}
	}
	return false;
}

} // namespace

QVector<DrawRun> drawRuns(const DrawList &list, bool fades, const DrawInk &ink)
{
	QVector<DrawRun> runs = drawRuns(list, fades);
	for (DrawRun &run : runs) {
		if (!run.flatten)
			continue;
		QVector<QRectF> rects;
		for (int index = run.begin; index < run.end; ++index) {
			if (const QRectF rect = ink(list.at(index)); !rect.isEmpty())
				rects.append(rect);
		}
		run.flatten = anyOverlap(std::move(rects));
	}
	return runs;
}

QVector<DrawRun> drawRuns(const DrawList &list, bool fades)
{
	QVector<DrawRun> runs;
	for (int index = 0; index < list.size(); ++index) {
		const DrawItem &item = list.at(index);
		const DrawItem *before = index > 0 ? &list.at(index - 1) : nullptr;
		if (!before || before->group != item.group || before->alpha != item.alpha ||
		    before->edgeFade != item.edgeFade)
			runs.append(DrawRun{index, index, item.alpha < 1.0 || (fades && item.edgeFade)});
		runs.last().end = index + 1;
	}
	return runs;
}

namespace {

/* Draws [begin, end) of the list as it is, each picture over the ones before it. */
void paintRun(QPainter &painter, const DrawList &list, const DrawRun &run, const DrawImageLookup &image, QPointF origin)
{
	for (int index = run.begin; index < run.end; ++index) {
		const DrawItem &item = list.at(index);
		const QImage picture = image(item.source);
		if (picture.isNull())
			continue;

		QRectF target = item.target;
		QRectF source = item.sourceRect;
		if (item.source.kind == DrawSource::Kind::Chunk &&
		    !fitToPicture(item, picture.offset(), picture.size(), &target, &source))
			continue;
		painter.drawImage(target.translated(origin), picture, source);
	}
}

void paintRuns(QPainter &painter, const DrawList &list, const DrawImageLookup &image, const ComposeView *view,
	       QPointF origin)
{
	const double opacity = painter.opacity();
	for (const DrawRun &run : drawRuns(list, view && view->fades())) {
		if (!run.flatten) {
			paintRun(painter, list, run, image, origin);
			continue;
		}

		/* Put together in a buffer over the rows it covers, then shown at its strength. */
		QRectF covered;
		for (int index = run.begin; index < run.end; ++index)
			covered |= list.at(index).target;
		const QRect area = covered.toAlignedRect();
		if (area.isEmpty())
			continue;

		QImage buffer(area.size(), QImage::Format_ARGB32_Premultiplied);
		buffer.fill(Qt::transparent);
		{
			QPainter inner(&buffer);
			inner.setRenderHints(painter.renderHints());
			paintRun(inner, list, run, image, -QPointF(area.topLeft()));

			if (view && view->fades() && list.at(run.begin).edgeFade) {
				/* The fade as a mask: a column of alpha, stretched across. */
				QImage mask(1, area.height(), QImage::Format_ARGB32_Premultiplied);
				for (int row = 0; row < area.height(); ++row) {
					const int alpha = qRound(255.0 * edgeFadeAt(*view, area.top() + row + 0.5));
					mask.setPixel(0, row, qRgba(alpha, alpha, alpha, alpha));
				}
				inner.setCompositionMode(QPainter::CompositionMode_DestinationIn);
				inner.drawImage(QRect(QPoint(0, 0), area.size()), mask);
			}
		}
		painter.setOpacity(opacity * list.at(run.begin).alpha);
		painter.drawImage(QPointF(area.topLeft()) + origin, buffer);
		painter.setOpacity(opacity);
	}
}

} // namespace

void paintDrawList(QPainter &painter, const DrawList &list, const DrawImageLookup &image, QPointF origin)
{
	paintRuns(painter, list, image, nullptr, origin);
}

void paintDrawListFaded(QPainter &painter, const DrawList &list, const DrawImageLookup &image, const ComposeView &view,
			const QRect &, QPointF origin)
{
	paintRuns(painter, list, image, &view, origin);
}

QImage RasterCache::find(quint64 key)
{
	const auto it = index.constFind(key);
	if (it == index.constEnd())
		return QImage();

	const std::list<Entry>::iterator entry = *it;
	if (!fileStampsCurrent(entry->files)) {
		/* A logo or a piece of artwork changed on disk since this was drawn: it is wrong now. */
		used -= entry->image.sizeInBytes();
		entries.erase(entry);
		index.erase(it);
		return QImage();
	}

	entries.splice(entries.begin(), entries, entry);
	return entry->image;
}

void RasterCache::insert(quint64 key, const QImage &image, const FileStamps &files)
{
	if (image.isNull())
		return;

	const auto existing = index.constFind(key);
	if (existing != index.constEnd()) {
		used -= (*existing)->image.sizeInBytes();
		entries.erase(*existing);
		index.erase(existing);
	}

	entries.push_front(Entry{key, image, files});
	index.insert(key, entries.begin());
	used += image.sizeInBytes();
	trim();
}

void RasterCache::clear()
{
	entries.clear();
	index.clear();
	used = 0;
}

void RasterCache::trim()
{
	/* Never down to nothing: the entry just added is the one somebody is about to draw. */
	while (used > budget && entries.size() > 1) {
		const Entry &oldest = entries.back();
		used -= oldest.image.sizeInBytes();
		index.remove(oldest.key);
		entries.pop_back();
	}
}

QImage RasterCache::chunk(const RollRenderer &renderer, const RollLayout &layout, int layer, int chunkIndex,
			  qreal scale)
{
	if (layer < 0 || layer >= layout.layers.size())
		return QImage();

	const quint64 key = chunkKey(layout.layers.at(layer), chunkIndex, scale);
	QImage image = find(key);
	if (!image.isNull())
		return image;

	FileStamps files;
	image = renderer.rasterize(layout, layer, chunkIndex, scale, &files);
	insert(key, image, files);
	return image;
}

} // namespace closingtime
