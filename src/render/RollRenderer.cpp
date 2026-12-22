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

#include "render/RollRenderer.hpp"

#include <plugin-support.h>

#include <QDateTime>
#include <QFileInfo>
#include <QFont>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QImageReader>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QRawFont>
#include <QRegularExpression>
#include <QTextLayout>
#include <QTextOption>
#include <QtMath>

#include <QCryptographicHash>

#include <obs.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "render/BackgroundPainter.hpp"
#include "render/BridgeArtRenderer.hpp"
#include "render/DividerArtRenderer.hpp"
#include "render/FontResolution.hpp"
#include "render/Icons.hpp"
#include "render/ImageEffects.hpp"
#include "render/QrArt.hpp"

namespace closingtime {

namespace {

/*
 * Hard ceiling on the height of a rendered strip. A roll this long already runs for the
 * better part of an hour at the default speed; the cap exists so a runaway import cannot
 * try to allocate an unbounded pile of tiles.
 */
constexpr int kMaxStripHeight = 200000;

/* Drawn in place of a logo whose file is missing or undecodable. */
constexpr int kPlaceholderAspectNumerator = 2;

/*
 * A line width wide enough that nothing ever breaks against it, for the passes that want a
 * run's natural width rather than a wrapped one.
 */
constexpr qreal kUnboundedWidth = 1.0e7;

/* Largest buffer a logo's shadow is softened in, in pixels. A blur past this is drawn hard. */
constexpr qint64 kMaxLogoShadowPixels = 64 * 1024 * 1024;

QFont makeFont(const TextStyle &style)
{
	QFont font(style.family);
	/*
	 * Pixel sizing, not point sizing: the strip is laid out in video pixels and must come
	 * out identical regardless of the DPI of whatever screen OBS happens to be on.
	 */
	font.setPixelSize(std::max(1, style.pixelSize));
	font.setBold(style.bold);
	font.setItalic(style.italic);

	/*
	 * The exact face, but only on a machine that has it. Naming one switches off the synthetic
	 * bold and slant Qt applies to the flags above, so asking for a face that is not installed
	 * is worse than not asking: the roll would come out in the family's plain face rather than
	 * in the nearest weight to what was chosen. Asked first, so the flags are still standing
	 * when the answer is no.
	 */
	if (!style.styleName.isEmpty() && fontStyleAvailable(style.family, style.styleName))
		font.setStyleName(style.styleName);

	font.setUnderline(style.underline);
	font.setStrikeOut(style.strikeOut);

	if (style.letterSpacing != 0.0)
		font.setLetterSpacing(QFont::AbsoluteSpacing, style.letterSpacing);
	static const QFont::Capitalization kCases[] = {QFont::MixedCase, QFont::AllUppercase, QFont::AllLowercase,
						       QFont::Capitalize, QFont::SmallCaps};
	font.setCapitalization(kCases[static_cast<int>(style.textCase)]);
	return font;
}

/* An icon set inside a run of text: which one, and which character of the run holds its place. */
struct InlineIcon {
	int position = 0;
	QString name;
};

/* How tall an icon inside a line stands, against the capitals beside it, and the air either side. */
constexpr qreal kInlineIconScale = 1.25;
constexpr qreal kInlineIconPad = 0.12;

/*
 * A run of text as QTextLayout wants it, with the model's marks read out of it.
 *
 * QTextLayout only breaks on explicit line separators, not on the plain newlines the user types, so
 * everything that lays a run out -- measuring or painting -- has to go through the same
 * substitution or the two disagree about line count. The same goes for the marks: a bold or italic
 * span becomes a format over its characters, and an icon becomes one placeholder letter spaced out
 * to the icon's width and drawn in no color, which the painter then draws the icon over.
 */
struct PreparedText {
	QString content;
	QList<QTextLayout::FormatRange> formats;
	QVector<InlineIcon> icons;

	void apply(QTextLayout *layout) const
	{
		if (!formats.isEmpty())
			layout->setFormats(formats);
	}
};

qreal capHeightOf(const QFontMetricsF &metrics)
{
	return metrics.capHeight() > 0.0 ? metrics.capHeight() : metrics.ascent() * 0.7;
}

PreparedText prepareText(const QString &text, const QFont &font)
{
	PreparedText out;
	out.content.reserve(text.size());

	bool bold = false, italic = false;
	int spanStart = 0;
	const auto closeSpan = [&] {
		if ((bold || italic) && out.content.size() > spanStart) {
			QTextCharFormat format;
			/* A named face would outrank the weight and the slant asked for here. */
			format.setFontStyleName(QString());
			if (bold)
				format.setFontWeight(QFont::Bold);
			if (italic)
				format.setFontItalic(true);
			format.setFontCapitalization(font.capitalization());
			out.formats.append({spanStart, static_cast<int>(out.content.size()) - spanStart, format});
		}
		spanStart = out.content.size();
	};

	for (int i = 0; i < text.size(); ++i) {
		const QChar c = text.at(i);
		if (c == kMarkBold || c == kMarkItalic) {
			closeSpan();
			(c == kMarkBold ? bold : italic) ^= true;
		} else if (c == kMarkIconOpen) {
			const int close = text.indexOf(kMarkIconClose, i);
			if (close < 0)
				continue;
			closeSpan();

			const QFontMetricsF metrics(font);
			const qreal height = capHeightOf(metrics) * kInlineIconScale;
			const QString name = text.mid(i + 1, close - i - 1);
			QTextCharFormat format;
			format.setForeground(QBrush(Qt::transparent));
			format.setFontLetterSpacingType(QFont::AbsoluteSpacing);
			format.setFontLetterSpacing(height * (iconAspect(name) + kInlineIconPad * 2.0) -
						    metrics.horizontalAdvance(QLatin1Char('x')));
			out.icons.append({static_cast<int>(out.content.size()), name});
			out.formats.append({static_cast<int>(out.content.size()), 1, format});
			out.content += QLatin1Char('x');
			spanStart = out.content.size();
			i = close;
		} else {
			out.content += c == QLatin1Char('\n') ? QChar(QChar::LineSeparator) : c;
		}
	}
	closeSpan();
	return out;
}

qreal alignOffset(HAlign align, qreal available, qreal used)
{
	switch (align) {
	case HAlign::Left:
		return 0.0;
	case HAlign::Right:
		return available - used;
	case HAlign::Center:
	default:
		return (available - used) / 2.0;
	}
}

/*
 * The glyphs of a laid-out run as one filled path, positioned at `origin`.
 *
 * Only styles that need more than a pen color go through this: an outline has to be stroked
 * around the letterforms and a shadow has to be cast by their silhouette, neither of which
 * QTextLayout::draw() can be asked for. Going by way of QRawFont::pathForGlyph keeps the
 * shaping QTextLayout already did -- ligatures, marks and bidi runs all stay as laid out --
 * which reconstructing the path from the source string would not.
 */
QPainterPath glyphPath(const QTextLayout &layout, const QPointF &origin, const QVector<InlineIcon> &icons = {})
{
	QPainterPath path;
	path.setFillRule(Qt::WindingFill);

	/* Everything but the letters holding an icon's place, which are room and nothing else. */
	QList<QGlyphRun> runs;
	int from = 0;
	for (const InlineIcon &icon : icons) {
		if (icon.position > from)
			runs += layout.glyphRuns(from, icon.position - from);
		from = icon.position + 1;
	}
	if (icons.isEmpty())
		runs = layout.glyphRuns();
	else if (from < layout.text().size())
		runs += layout.glyphRuns(from, layout.text().size() - from);

	for (const QGlyphRun &run : runs) {
		const QRawFont font = run.rawFont();
		const QList<quint32> indexes = run.glyphIndexes();
		const QList<QPointF> positions = run.positions();

		const int count = std::min(indexes.size(), positions.size());
		for (int i = 0; i < count; ++i) {
			QPainterPath glyph = font.pathForGlyph(indexes.at(i));
			if (glyph.isEmpty())
				continue;

			glyph.translate(origin + positions.at(i));
			path.addPath(glyph);
		}
	}

	return path;
}

/*
 * The underline and the strike-out of a laid-out run, as rectangles positioned at `origin`.
 *
 * QTextLayout::draw() rules these itself from the font's own flags, and the plain path lets it.
 * The effects path never calls it -- it works from QRawFont::pathForGlyph, and a rule is not a
 * glyph -- so a struck-out heading drawn there would come out with an outlined, gradient-filled,
 * shadow-casting set of letters and a rule that had none of it, which reads as the outline being
 * broken rather than as a rule somebody forgot to draw.
 *
 * Measured off the style's own font rather than off each run's, so the rule stays one straight
 * line at one thickness across a row a fallback font supplied part of.
 */
QPainterPath textDecorations(const QTextLayout &layout, const QPointF &origin, const TextStyle &style)
{
	QPainterPath path;
	if (!style.underline && !style.strikeOut)
		return path;

	const QFontMetricsF metrics(layout.font());
	const qreal thickness = std::max(1.0, metrics.lineWidth());

	for (int index = 0; index < layout.lineCount(); ++index) {
		const QTextLine line = layout.lineAt(index);
		const qreal width = line.naturalTextWidth();
		if (width <= 0.0)
			continue;

		const qreal left = origin.x() + line.x();
		const qreal baseline = origin.y() + line.y() + line.ascent();

		/* Both are measured from the baseline: the underline below it, the strike-out above. */
		if (style.underline)
			path.addRect(QRectF(left, baseline + metrics.underlinePos(), width, thickness));
		if (style.strikeOut)
			path.addRect(QRectF(left, baseline - metrics.strikeOutPos(), width, thickness));
	}

	return path;
}

/* The pen an outline is stroked with, or a null pen when the style has no outline. */
QPen outlinePen(const TextStyle &style)
{
	if (!style.outline.enabled || style.outline.width <= 0.0)
		return QPen(Qt::NoPen);

	/*
	 * Twice the width the user asked for, because a stroke straddles the path it follows.
	 * The fill goes over the top afterwards and covers the inner half back up, which
	 * leaves exactly `width` pixels of outline outside the letterform.
	 */
	QPen pen(style.outline.color, style.outline.width * 2.0);
	pen.setJoinStyle(Qt::RoundJoin);
	pen.setCapStyle(Qt::RoundCap);
	return pen;
}

/* Largest shadow buffer we will allocate, in pixels. A blur past this is drawn hard instead. */
constexpr qint64 kMaxShadowPixels = 64 * 1024 * 1024;

void paintShadow(QPainter *painter, const QPainterPath &path, const TextStyle &style)
{
	const TextShadow &shadow = style.shadow;
	const QPen pen = outlinePen(style);
	/* The shadow is cast by the outline too, so it has to be grown by the same stroke. */
	const qreal grow = pen.style() == Qt::NoPen ? 0.0 : pen.widthF() / 2.0;

	const QPainterPath offset = path.translated(shadow.offsetX, shadow.offsetY);
	const QRectF shape = offset.boundingRect().adjusted(-grow, -grow, grow, grow);

	const int radius = std::clamp(qRound(shadow.blur / 2.0), 0, 100);
	if (radius < 1) {
		painter->save();
		painter->setPen(pen.style() == Qt::NoPen
					? QPen(Qt::NoPen)
					: QPen(shadow.color, pen.widthF(), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		painter->setBrush(shadow.color);
		painter->drawPath(offset);
		painter->restore();
		return;
	}

	/* Three passes of box radius r reach 3r, so that is the margin the blur needs. */
	const int margin = radius * 3 + 1;
	const QRect bounds = shape.toAlignedRect().adjusted(-margin, -margin, margin, margin);
	if (bounds.isEmpty())
		return;

	if (static_cast<qint64>(bounds.width()) * bounds.height() > kMaxShadowPixels) {
		obs_log(LOG_WARNING, "text shadow blur too large to buffer; drawing it hard instead");
		painter->save();
		painter->setBrush(shadow.color);
		painter->setPen(Qt::NoPen);
		painter->drawPath(offset);
		painter->restore();
		return;
	}

	QImage buffer(bounds.size(), QImage::Format_ARGB32_Premultiplied);
	buffer.fill(Qt::transparent);

	QPainter shadowPainter(&buffer);
	shadowPainter.setRenderHint(QPainter::Antialiasing);
	shadowPainter.translate(-bounds.topLeft());
	shadowPainter.setBrush(shadow.color);
	shadowPainter.setPen(pen.style() == Qt::NoPen
				     ? QPen(Qt::NoPen)
				     : QPen(shadow.color, pen.widthF(), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	shadowPainter.drawPath(offset);
	shadowPainter.end();

	blurImage(buffer, radius);

	painter->drawImage(bounds.topLeft(), buffer);
}

/*
 * Draws one laid-out run with everything its style asks for. `box` is the run's block, used
 * to map a gradient; see fillBrush.
 *
 * None of this changes where anything sits: an outline and a shadow paint outside the block
 * without growing it, the way a CSS text-shadow does. RollRenderer::render widens which
 * sections it visits per tile by the same amount, so a shadow cast across a tile boundary is
 * still drawn rather than cut off at the seam.
 */
void paintStyledLayout(QPainter *painter, const QTextLayout &layout, const TextStyle &style, const QPointF &origin,
		       const QRectF &box, const QVector<InlineIcon> &icons = {})
{
	/* Each icon over the letter holding its place: centered on the capitals, in the run's own ink. */
	for (const InlineIcon &icon : icons) {
		const QFontMetricsF metrics(layout.font());
		const qreal iconHeight = capHeightOf(metrics) * kInlineIconScale;
		const QTextLine line = layout.lineForTextPosition(icon.position);
		if (!line.isValid())
			continue;
		const qreal left = line.cursorToX(icon.position), right = line.cursorToX(icon.position + 1);
		const qreal width = iconHeight * iconAspect(icon.name);
		const QRectF rect(origin.x() + (left + right - width) / 2.0,
				  origin.y() + line.y() + line.ascent() - capHeightOf(metrics) / 2.0 - iconHeight / 2.0,
				  width, iconHeight);
		const qreal bleed = style.effectBleed() + 1.0;
		paintInkedArt(painter, rect.adjusted(-bleed, -bleed, bleed, bleed), style, box,
			      [&](QPainter *art) { paintIcon(art, icon.name, rect); });
	}

	if (!style.hasEffects()) {
		painter->setPen(style.color);
		layout.draw(painter, origin);
		return;
	}

	QPainterPath path = glyphPath(layout, origin, icons);

	/*
	 * United rather than added, and this is the one place in the renderer that pays for a
	 * boolean op. A rule added to the same path crosses the descenders it passes through, and
	 * two overlapping contours wound opposite ways cancel under any fill rule -- which would
	 * punch the shape of the rule out of the tail of every 'g' it crossed. Only a run that is
	 * both decorated and effected comes through here at all.
	 */
	const QPainterPath decorations = textDecorations(layout, origin, style);
	if (!decorations.isEmpty())
		path = path.united(decorations);

	if (path.isEmpty())
		return;

	painter->save();

	if (style.shadow.enabled)
		paintShadow(painter, path, style);

	const QPen pen = outlinePen(style);
	if (pen.style() != Qt::NoPen) {
		painter->setPen(pen);
		painter->setBrush(Qt::NoBrush);
		painter->drawPath(path);
	}

	painter->setPen(Qt::NoPen);
	painter->fillPath(path, textFillBrush(style, box));

	painter->restore();
}

/*
 * Lays `text` out into `width` pixels with an already-prepared font, optionally painting it
 * at (x, y), and returns the height it occupies. Passing a null painter measures without
 * rasterizing, which is how the two-pass layout keeps measurement and painting from
 * drifting apart.
 *
 * `font` and `align` are passed separately from `style` because the bridge of a Bridged
 * section is drawn in the section's style but with a stretched font and its own alignment.
 *
 * `wrap` is off for that bridge: a leader sized to the gap can round a fraction of a pixel
 * over it, and overflowing by that hair reads far better than silently becoming two rows of
 * dots.
 */
/* The widest line of `text` set in `font` with no wrapping imposed on it. */
qreal naturalWidthIn(const QString &text, const QFont &font)
{
	const PreparedText prepared = prepareText(text, font);
	QTextLayout layout(prepared.content, font);
	prepared.apply(&layout);
	QTextOption option;
	option.setWrapMode(QTextOption::NoWrap);
	layout.setTextOption(option);

	qreal widest = 0.0;
	layout.beginLayout();
	for (;;) {
		QTextLine line = layout.createLine();
		if (!line.isValid())
			break;

		line.setLineWidth(kUnboundedWidth);
		widest = std::max(widest, line.naturalTextWidth());
	}
	layout.endLayout();
	return widest;
}

/*
 * The font a run is really set in: `font`, or -- for a style that shrinks to fit -- a smaller one at
 * which its widest line fits `width`, down to half size. Everything that lays a run out into a
 * column goes through this, so a line is measured at the size it is drawn at.
 */
QFont fittedFont(const QString &text, const TextStyle &style, const QFont &font, qreal width)
{
	if (!style.shrinkToFit || width <= 0.0)
		return font;
	const qreal natural = naturalWidthIn(text, font);
	if (natural <= width)
		return font;

	const qreal factor = std::max(0.5, width / natural);
	QFont fitted = font;
	fitted.setPixelSize(std::max(1, qFloor(font.pixelSize() * factor)));
	if (style.letterSpacing != 0.0)
		fitted.setLetterSpacing(QFont::AbsoluteSpacing, style.letterSpacing * factor);
	return fitted;
}

int layoutPreparedText(QPainter *painter, const QString &text, const TextStyle &style, const QFont &base, HAlign align,
		       qreal x, qreal y, qreal width, bool wrap = true)
{
	if (text.isEmpty() || width <= 0.0)
		return 0;

	const QFont font = wrap ? fittedFont(text, style, base, width) : base;
	const QFontMetricsF metrics(font);

	const PreparedText prepared = prepareText(text, font);
	QTextLayout layout(prepared.content, font);
	prepared.apply(&layout);
	QTextOption option;
	option.setWrapMode(wrap ? QTextOption::WrapAtWordBoundaryOrAnywhere : QTextOption::NoWrap);
	/*
	 * Alignment is deliberately left off the text option and applied per line below.
	 * Setting both makes QTextLayout offset the line and then get offset again here,
	 * which pushes centered text a full half-width to the right.
	 */
	layout.setTextOption(option);

	const qreal step = metrics.lineSpacing() * style.lineSpacing;

	/* Tracked while laying out so a gradient spans what the lines cover, not the column. */
	qreal inkedLeft = width;
	qreal inkedRight = 0.0;

	qreal cursor = 0.0;
	layout.beginLayout();
	for (;;) {
		QTextLine line = layout.createLine();
		if (!line.isValid())
			break;

		line.setLineWidth(width);

		const qreal lineWidth = line.naturalTextWidth();
		const qreal lineX = alignOffset(align, width, lineWidth);
		line.setPosition(QPointF(lineX, cursor));

		inkedLeft = std::min(inkedLeft, lineX);
		inkedRight = std::max(inkedRight, lineX + lineWidth);

		cursor += step;
	}
	layout.endLayout();

	if (painter) {
		const QRectF box(x + inkedLeft, y, std::max(0.0, inkedRight - inkedLeft), cursor);
		paintStyledLayout(painter, layout, style, QPointF(x, y), box, prepared.icons);
	}

	return qCeil(cursor);
}

int layoutText(QPainter *painter, const QString &text, const TextStyle &style, qreal x, qreal y, qreal width)
{
	return layoutPreparedText(painter, text, style, makeFont(style), style.align, x, y, width);
}

/*
 * One paragraph of a Paragraph section, justified or not.
 *
 * Unjustified, it is exactly `layoutText`. Justified, every line is stretched to the column except
 * the last one and any line the user broke by hand -- the same two exceptions QTextLayout itself
 * makes, decided here by the same test so that a line's position and its spacing agree -- and those
 * keep the style's own alignment, which is what lets a justified block end flush left or centered.
 */
int layoutParagraph(QPainter *painter, const QString &text, const TextStyle &style, bool justify, qreal x, qreal y,
		    qreal width)
{
	if (!justify)
		return layoutText(painter, text, style, x, y, width);
	if (text.isEmpty() || width <= 0.0)
		return 0;

	const QFont font = makeFont(style);
	const QFontMetricsF metrics(font);
	const PreparedText prepared = prepareText(text, font);
	const QString &content = prepared.content;

	QTextLayout layout(content, font);
	prepared.apply(&layout);
	QTextOption option;
	option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
	/*
	 * Justify is the one alignment the option has to carry, since the stretching is done inside
	 * the layout. It offsets nothing, so the lines that are not stretched are still placed by hand.
	 */
	option.setAlignment(Qt::AlignJustify);
	layout.setTextOption(option);

	const qreal step = metrics.lineSpacing() * style.lineSpacing;
	qreal inkedLeft = width;
	qreal inkedRight = 0.0;
	qreal cursor = 0.0;

	layout.beginLayout();
	for (;;) {
		QTextLine line = layout.createLine();
		if (!line.isValid())
			break;

		line.setLineWidth(width);

		const int end = line.textStart() + line.textLength();
		const bool stretched = end < content.size() && end > 0 && content.at(end - 1) != QChar::LineSeparator;
		const qreal lineWidth = stretched ? width : line.naturalTextWidth();
		const qreal lineX = stretched ? 0.0 : alignOffset(style.align, width, lineWidth);
		line.setPosition(QPointF(lineX, cursor));

		inkedLeft = std::min(inkedLeft, lineX);
		inkedRight = std::max(inkedRight, lineX + lineWidth);
		cursor += step;
	}
	layout.endLayout();

	if (painter) {
		const QRectF box(x + inkedLeft, y, std::max(0.0, inkedRight - inkedLeft), cursor);
		paintStyledLayout(painter, layout, style, QPointF(x, y), box, prepared.icons);
	}

	return qCeil(cursor);
}

/*
 * A Paragraph section's text, broken at its blank lines. A line holding nothing but spaces counts
 * as blank, and a run of several is one break: the gap between paragraphs is the section's to set,
 * not the number of times Enter was pressed.
 */
QStringList paragraphsOf(const QString &text)
{
	static const QRegularExpression blankLine(QStringLiteral("\\n[ \\t]*(\\n[ \\t]*)+"));

	QStringList paragraphs;
	QString normalized = text;
	normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	for (QString paragraph : normalized.split(blankLine)) {
		while (paragraph.startsWith(QLatin1Char('\n')))
			paragraph.remove(0, 1);
		while (paragraph.endsWith(QLatin1Char('\n')))
			paragraph.chop(1);
		if (!paragraph.trimmed().isEmpty())
			paragraphs.append(paragraph);
	}
	return paragraphs;
}

/*
 * Width the text wants on its widest line, before any wrapping is imposed on it.
 *
 * Measured through the same QTextLayout the paint pass lays the run out with, rather than
 * through QFontMetricsF, and rounded up to a whole pixel. A column sized from this is handed
 * straight back to that layout as its line width, so a natural width landing a fraction of a
 * pixel under what the layout then asks for is enough to break the line -- text wrapping
 * inside a column measured to fit it, with the space it could have used sitting empty beside
 * it. Rounding up costs at most a pixel of column and cannot round the other way.
 */
qreal naturalTextWidth(const QString &text, const TextStyle &style)
{
	return text.isEmpty() ? 0.0 : std::ceil(naturalWidthIn(text, makeFont(style)));
}

/*
 * The width a title/subtitle pair wants before any wrapping is imposed on it: whichever of its
 * two lines is wider, since the two are laid out into the same column.
 */
qreal naturalPairWidth(const QString &title, const QString &subtitle, const TextStyle &titleStyle,
		       const TextStyle &subtitleStyle)
{
	return std::max(naturalTextWidth(title, titleStyle), naturalTextWidth(subtitle, subtitleStyle));
}

/*
 * Distance from the top of a run of this text down to the baseline of its first line, when laid
 * out into `width` pixels.
 *
 * Taken from the laid-out line rather than from QFontMetricsF::ascent(), because the line is
 * what the paint pass positions the glyphs against. The two agree for a run set entirely in the
 * family's own engine and part company as soon as anything else supplies a glyph -- a fallback
 * font for one character, a different engine picked for the run's script -- and a row whose
 * parts are measured against one ascent and drawn against another sits its sides a pixel or two
 * apart for no reason the document can explain.
 *
 * Empty text has no baseline to share and reports none, so a bridged row with one side blank is
 * anchored on the side that is actually there.
 */
qreal firstBaseline(const QString &text, const TextStyle &style, qreal width)
{
	if (text.isEmpty())
		return 0.0;

	const QFont font = fittedFont(text, style, makeFont(style), width);
	const PreparedText prepared = prepareText(text, font);
	QTextLayout layout(prepared.content, font);
	prepared.apply(&layout);
	QTextOption option;
	option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
	layout.setTextOption(option);

	layout.beginLayout();
	QTextLine line = layout.createLine();
	if (line.isValid())
		line.setLineWidth(std::max(0.0, width));
	layout.endLayout();

	/* A width too small to lay anything out into still has the font's own ascent to offer. */
	return line.isValid() ? line.ascent() : QFontMetricsF(font).ascent();
}

/* The size a logo will be drawn at once it is fitted into `available` pixels of width. */
QSize logoDrawSize(const QImage &image, const LogoRef &ref, int available)
{
	const int maxHeight = std::max(1, ref.maxHeight);

	if (image.isNull()) {
		/* Placeholder keeps the layout stable while artwork is still being chosen. */
		const int width = std::min(available, maxHeight * kPlaceholderAspectNumerator);
		return QSize(std::max(1, width), maxHeight);
	}

	QSize size = image.size();
	size.scale(QSize(std::max(1, available), maxHeight), Qt::KeepAspectRatio);
	return size;
}

/*
 * The shadow a logo casts, softened exactly the way the text's and the bridge art's are.
 *
 * The artwork is its own silhouette -- its alpha is the shape -- so there is no path to offset
 * here, only the image recolored to the shadow's ink at the size it is about to be drawn. Like
 * every other effect in the renderer this paints outside the section's box without growing it,
 * which is why `effectBleed` has to count the sections that place logos as well as the ones that
 * set text.
 *
 * Returned as an image rather than painted, because a shadow is wanted in two places that cannot
 * share a painter: baked into the strip behind a still logo, and handed to the source as a quad
 * of its own for an animated one whose shadow follows its frames. `offset` comes back as the
 * shadow's top-left relative to the artwork's own, blur margin and all.
 */
QImage logoShadowImage(const QImage &image, const QSize &size, const TextShadow &shadow, QPointF *offset)
{
	if (size.isEmpty() || image.isNull())
		return QImage();

	const QImage ink = tintedImage(image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
					       .convertToFormat(QImage::Format_ARGB32_Premultiplied),
				       shadow.color);
	if (ink.isNull())
		return QImage();

	const QPointF at(shadow.offsetX, shadow.offsetY);
	const int radius = std::clamp(qRound(shadow.blur / 2.0), 0, 100);

	if (radius < 1) {
		*offset = at;
		return ink;
	}

	/* Three passes of box radius r reach 3r, so that is the margin the blur needs. */
	const int margin = radius * 3 + 1;
	const QSize buffered(ink.width() + margin * 2, ink.height() + margin * 2);

	if (static_cast<qint64>(buffered.width()) * buffered.height() > kMaxLogoShadowPixels) {
		obs_log(LOG_WARNING, "logo shadow blur too large to buffer; drawing it hard instead");
		*offset = at;
		return ink;
	}

	QImage buffer(buffered, QImage::Format_ARGB32_Premultiplied);
	if (buffer.isNull())
		return QImage();

	buffer.fill(Qt::transparent);

	QPainter bufferPainter(&buffer);
	bufferPainter.drawImage(QPoint(margin, margin), ink);
	bufferPainter.end();

	blurImage(buffer, radius);

	*offset = at - QPointF(margin, margin);
	return buffer;
}

void paintLogoShadow(QPainter *painter, const QImage &image, const QRect &rect, const TextShadow &shadow)
{
	QPointF offset;
	const QImage buffer = logoShadowImage(image, rect.size(), shadow, &offset);
	if (buffer.isNull())
		return;

	painter->drawImage(QPointF(rect.topLeft()) + offset, buffer);
}

/*
 * A logo's artwork, however it is stored.
 *
 * `poster` is the frame the layout measures and, for a still, the frame it draws: an animation's
 * first frame is a still picture of exactly the size the animation will occupy, so every
 * measurement in the layout carries on being taken from one image and none of them has to learn
 * what a frame is. `animation` is non-null only when there is something to play.
 */
struct LogoArt {
	QImage poster;
	LogoAnimationPtr animation;
	/* A built-in icon: a silhouette, drawn in the ink of the style it sits beside. */
	bool icon = false;

	bool isAnimated() const { return animation && animation->isValid(); }
};

LogoArt resolveLogoArt(LogoCache *stills, AnimatedLogoCache *animations, const LogoRef &ref)
{
	LogoArt art;

	if (ref.isEmpty())
		return art;

	art.icon = ref.isIcon();
	if (animations && !art.icon) {
		art.animation = animations->get(ref.path, ref.maxHeight);
		if (art.animation && art.animation->isValid()) {
			art.poster = art.animation->frames.first().image;
			return art;
		}
		art.animation.reset();
	}

	if (stills)
		art.poster = stills->get(ref.path, ref.maxHeight);

	return art;
}

/*
 * Paints a logo into the strip.
 *
 * An animated logo paints its shadow and stops. The artwork itself is deliberately left out --
 * that hole is what the overlay quad is drawn into -- and the shadow is kept because the shadow
 * for artwork that holds its silhouette is the same shadow in every frame, so baking it costs one
 * blur at rebuild rather than one per frame for the length of the roll. A logo that asked for a
 * shadow that follows its frames paints nothing at all here: its shadow arrives with the
 * placement, frame by frame.
 */
void paintLogo(QPainter *painter, const LogoArt &art, const QRect &rect, const TextStyle &style,
	       const LogoPlayback &playback)
{
	if (!painter)
		return;

	if (art.poster.isNull()) {
		painter->save();
		QPen pen(QColor(160, 160, 160, 180));
		pen.setStyle(Qt::DashLine);
		pen.setWidth(2);
		painter->setPen(pen);
		painter->setBrush(Qt::NoBrush);
		painter->drawRect(rect.adjusted(1, 1, -1, -1));
		painter->restore();
		return;
	}

	if (art.icon) {
		const qreal bleed = style.effectBleed() + 1.0;
		paintInkedArt(painter, QRectF(rect).adjusted(-bleed, -bleed, bleed, bleed), style, QRectF(rect),
			      [&](QPainter *ink) { ink->drawImage(rect, art.poster); });
		return;
	}

	const bool animated = art.isAnimated();

	if (style.shadow.enabled && !(animated && playback.animatedShadow))
		paintLogoShadow(painter, art.poster, rect, style.shadow);

	if (!animated)
		painter->drawImage(rect, art.poster);
}

/*
 * Gathers the boxes the layout puts things in, for the designer's overlay.
 *
 * Null everywhere except the one measure pass that is asked for them, so the layout code can
 * report a rectangle without checking first whether anyone is listening, and the source's own
 * renders carry no cost for a feature only the designer uses.
 */
struct BoxCollector {
	LayoutBoxes *boxes = nullptr;
	int section = -1;

	void add(LayoutBox::Kind kind, const QRectF &rect)
	{
		/* Nothing was placed, so there is nothing to outline: an empty entry, a missing logo. */
		if (rect.width() <= 0.0 || rect.height() <= 0.0)
			return;

		boxes->append(LayoutBox{kind, section, rect});
	}
};

/*
 * Gathers the animated logos the layout placed, for whoever draws over the strip.
 *
 * Unlike the box collector this is not an optional extra the designer alone pays for: an animated
 * logo that is not reported is a hole in the roll with nothing drawn into it. It is filled during
 * the measure pass for the same reason the boxes are -- that pass visits each section once,
 * whatever tiles the section straddles.
 */
/*
 * Collects the sticky blocks the layout placed, the way AnimatedCollector collects animated logos.
 *
 * Only a caller that can actually draw a block over the strip asks for these -- the source and the
 * designer's preview. `measure()` passes nothing and rasterizes nothing, so asking a roll how tall
 * it is stays as cheap as it was.
 */
struct StickyCollector {
	QVector<StickyBlockPlacement> *placements = nullptr;
	int section = -1;
	/* The block the blocks being collected sit inside, or -1 for the roll. */
	int parent = -1;
};

/*
 * Collects the Action sections' markers, the way StickyCollector collects blocks. `block` is the
 * block the markers being collected travel with, or -1 for the roll.
 */
struct CueCollector {
	QVector<ActionCuePlacement> *placements = nullptr;
	int section = -1;
	int block = -1;
	/* The slot's top edge, for markers in a block, which are placed relative to it. */
	int origin = 0;

	void add(const Section &marker, int top)
	{
		if (!placements)
			return;

		ActionCuePlacement placement;
		placement.top = top - origin;
		placement.block = block;
		placement.line = std::clamp(marker.actionLine, 0.0, 1.0);
		placement.actions = marker.actions;
		placement.section = section;
		placements->append(std::move(placement));
	}
};

struct AnimatedCollector {
	QVector<AnimatedLogoPlacement> *placements = nullptr;
	int section = -1;
	/* The block the logos being collected are drawn inside, or -1 for the roll. */
	int block = -1;

	void add(const LogoArt &art, const LogoRef &ref, const QRect &rect, const TextStyle &style)
	{
		if (!placements || !art.isAnimated() || rect.isEmpty())
			return;

		AnimatedLogoPlacement placement;
		placement.rect = QRectF(rect);
		placement.animation = art.animation;
		placement.playback = ref.playback;
		placement.section = section;
		placement.block = block;

		if (style.shadow.enabled && ref.playback.animatedShadow) {
			/*
			 * One blur per frame, taken here so the compositor never has to. The frames
			 * are all the same size, so the offset the first one comes back with is the
			 * offset for all of them.
			 */
			placement.shadowFrames.reserve(art.animation->frames.size());
			for (const LogoFrame &frame : art.animation->frames) {
				QPointF offset;
				QImage shadow = logoShadowImage(frame.image, rect.size(), style.shadow, &offset);
				if (shadow.isNull()) {
					placement.shadowFrames.clear();
					break;
				}

				placement.shadowOffset = offset;
				placement.shadowFrames.append(
					shadow.convertToFormat(QImage::Format_ARGB32_Premultiplied));
			}
		}

		placements->append(placement);
	}
};

/*
 * Where a logo's artwork comes from: stills, animations, or neither.
 *
 * Carried as one thing rather than as two more parameters through a layout that already threads
 * five, and null-tolerant in both halves so a caller that has no animation cache -- the measure
 * that only wants a height, the test harness -- reads exactly like one that does.
 */
struct LogoSource {
	LogoCache *stills = nullptr;
	AnimatedLogoCache *animations = nullptr;

	LogoArt resolve(const LogoRef &ref) const { return resolveLogoArt(stills, animations, ref); }
};

/*
 * The panels one section draws, resolved once and carried to every place that puts content down.
 *
 * It exists because a panel goes *under* something whose rectangle is only known once that thing
 * has been measured, and measuring text twice is the most expensive thing this renderer could
 * casually start doing. So `wants` is asked first: a slot with nothing in it -- which is every slot
 * on every section of every roll that has not been given a panel -- costs one comparison and the
 * content is laid out exactly once, as it always was. Only a slot that will really paint pays for
 * the extra measure.
 *
 * It also holds the one rule that cannot live on the model: which of `Entry` and `EntryAlt` an
 * entry falls to. A list with no alternate draws `Entry` behind every row; a list that has one
 * draws it behind the odd-numbered rows, whether or not that alternate is set to draw anything --
 * which is how every other row is left bare.
 */
class SectionPanels {
public:
	SectionPanels(QPainter *painter, const Document &document, const Section &section, LogoCache *images)
		: painter(painter),
		  document(&document),
		  section(&section),
		  images(images),
		  alternating(section.hasBackground(BackgroundSlot::EntryAlt))
	{
	}

	/* True when this slot would paint, and therefore worth measuring a box for. */
	bool wants(BackgroundSlot slot) const
	{
		return painter && document->effectiveBackground(*section, slot).isVisible();
	}

	void paint(BackgroundSlot slot, const QRectF &box) const
	{
		paintBackgroundPanel(painter, document->effectiveBackground(*section, slot), box, images);
	}

	/* Which slot the entry at `index` in this section's list is paneled from. */
	BackgroundSlot entrySlot(int index) const
	{
		return alternating && (index % 2) == 1 ? BackgroundSlot::EntryAlt : BackgroundSlot::Entry;
	}

private:
	QPainter *painter;
	const Document *document;
	const Section *section;
	LogoCache *images;
	bool alternating;
};

/* Where the logo and text of a "... w/ Logo" row sit horizontally. */
struct LogoRow {
	qreal logoX = 0.0;
	qreal textX = 0.0;
	qreal textWidth = 0.0;
	qreal bridgeX = 0.0;
	qreal bridgeWidth = 0.0;
};

/*
 * Divides a "... w/ Logo" row between its logo and its text.
 *
 * The three placements differ in what the text is allowed to be wide: everything left over
 * (Edge), only what it needs (Hug), or only what it needs while parked against the far edge
 * (Bridged). Hug is the one that makes `logoGap` mean what it looks like it means, because
 * the pair is measured together and then aligned as a unit -- under Edge the text aligns
 * inside the whole remaining column instead, and drifts away from the logo.
 *
 * A Hug group is placed by the section's own placement, not by the text's alignment. Edge and
 * Bridged both consume the whole section box, so the box -- and therefore `sectionAlign` -- is
 * what says where they land; a Hug group is narrower than its box, and aligning it by the text
 * instead left the one setting named after placing a section unable to move it. The text's
 * alignment still does its own job inside the column, which is where a wrapped or multi-line
 * title needs it.
 *
 * What goes in the text column is the caller's business: `naturalWidth` is the width that column
 * would like and `hasText` whether there is anything in it to be held off the logo. A heading with
 * a subtitle under it hands over the wider of its two lines and is divided from its logo exactly
 * as a single line is, which is the whole of the difference between the two shapes.
 */
LogoRow placeLogoRow(const Section &section, qreal contentX, qreal contentWidth, qreal logoWidth, qreal naturalWidth,
		     bool hasText)
{
	const bool onLeft = section.logoSide == LogoSide::Left;
	/* Nothing to separate the logo from when there is no text. */
	const qreal gap = hasText ? section.logoGap : 0.0;

	LogoRow row;

	switch (section.logoPlacement) {
	case LogoPlacement::Edge:
		row.textWidth = std::max(0.0, contentWidth - logoWidth - gap);
		row.logoX = onLeft ? contentX : contentX + contentWidth - logoWidth;
		row.textX = onLeft ? contentX + logoWidth + gap : contentX;
		break;

	case LogoPlacement::Hug: {
		row.textWidth = std::min(naturalWidth, std::max(0.0, contentWidth - logoWidth - gap));

		const qreal groupWidth = logoWidth + gap + row.textWidth;
		const qreal groupX = contentX + alignOffset(section.sectionAlign, contentWidth, groupWidth);

		row.logoX = onLeft ? groupX : groupX + row.textWidth + gap;
		row.textX = onLeft ? groupX + logoWidth + gap : groupX;
		break;
	}

	case LogoPlacement::Bridged: {
		row.textWidth = std::min(naturalWidth, std::max(0.0, contentWidth - logoWidth));

		row.logoX = onLeft ? contentX : contentX + contentWidth - logoWidth;
		row.textX = onLeft ? contentX + contentWidth - row.textWidth : contentX;

		/* The gap becomes padding at each end, so the leader touches neither cap. */
		const qreal span = std::max(0.0, contentWidth - logoWidth - row.textWidth);
		row.bridgeWidth = std::max(0.0, span - gap * 2.0);
		row.bridgeX = (onLeft ? contentX + logoWidth : contentX + row.textWidth) + gap;
		break;
	}
	}

	return row;
}

/*
 * One side of a bridged row: the line, whatever is stacked under it, and the style of each.
 *
 * A side is a pair rather than a string because `rowSubtitles` lets either of them carry a second
 * line, and every question the row asks of a side -- how wide does it want to be, where is its top
 * line's baseline, is there anything in it at all -- has to be asked of both lines or of neither.
 * Threading four more parameters through the placement instead would leave each of those questions
 * free to answer for only half of the side, which is exactly the bug this shape cannot have.
 *
 * Pointers rather than copies because everything here is already owned by the entry or the section
 * being laid out, and a style is the larger half of what would otherwise be copied once per row.
 */
struct BridgedSide {
	const QString *text;
	const QString *subtitle;
	const TextStyle *style;
	const TextStyle *subtitleStyle;

	bool isEmpty() const { return text->isEmpty() && subtitle->isEmpty(); }

	/* The width the side wants: whichever of its two lines is wider, since they share a column. */
	qreal naturalWidth() const { return naturalPairWidth(*text, *subtitle, *style, *subtitleStyle); }
};

/* Where the three parts of one bridged row sit horizontally. */
struct BridgedRow {
	qreal leftX = 0.0;
	qreal leftWidth = 0.0;
	qreal bridgeX = 0.0;
	qreal bridgeWidth = 0.0;
	qreal rightX = 0.0;
	qreal rightWidth = 0.0;
};

/*
 * Divides one row's width between the two texts and the bridge.
 *
 * The two sizing modes differ only in how the text columns are measured; from there a
 * single placement path covers every combination. Whatever the columns leave over becomes
 * the bridge, and the row is then aligned within the section -- which only moves anything
 * for a Fixed bridge with Natural sizing, since every other combination has already
 * consumed the full width.
 */
BridgedRow placeBridgedRow(const Section &section, const BridgedSide &left, const BridgedSide &right, qreal contentX,
			   qreal contentWidth, qreal naturalBridge)
{
	qreal leftWidth = 0.0;
	qreal rightWidth = 0.0;

	/* An empty bridge is laid out as a Fixed one whatever the setting says; see the model. */
	const BridgeFill fill = effectiveBridgeFill(section);

	if (section.bridgeSizing == BridgeSizing::Split) {
		/*
		 * The ratio divides the space the two texts share rather than the whole width,
		 * so a Fixed bridge at the default 0.5 lands exactly where Bridged sections
		 * have always drawn it. With a filling bridge there is nothing to reserve, and
		 * the ratio becomes a plain tab stop for the leader to start at.
		 */
		const qreal reserved = fill == BridgeFill::Fixed ? naturalBridge : 0.0;
		leftWidth = section.bridgeSplit * std::max(0.0, contentWidth - reserved);

		if (fill == BridgeFill::Fixed) {
			rightWidth = std::max(0.0, contentWidth - leftWidth - naturalBridge);
		} else {
			rightWidth = std::min(right.naturalWidth(), std::max(0.0, contentWidth - leftWidth));

			/*
			 * With a filling bridge the split is a tab stop rather than a cap: there is
			 * nothing reserved on the other side of it, so a left text that overruns it
			 * takes what it needs and pushes the bridge along instead of wrapping inside
			 * its column with the gap beside it left empty. Rows that do fit still start
			 * their bridge at the same x, which is the whole point of the setting.
			 */
			leftWidth = std::clamp(left.naturalWidth(), leftWidth,
					       std::max(leftWidth, contentWidth - rightWidth));
		}
	} else {
		leftWidth = left.naturalWidth();
		rightWidth = right.naturalWidth();

		/*
		 * Overlong rows shrink both sides in proportion rather than letting whichever
		 * text comes first swallow the row and wrap the other one out of existence.
		 */
		const qreal wanted = leftWidth + rightWidth;
		if (wanted > contentWidth && wanted > 0.0) {
			leftWidth = contentWidth * (leftWidth / wanted);
			rightWidth = contentWidth - leftWidth;
		}
	}

	/*
	 * A side with nothing on it hands its column to the bridge, when asked to. Confined to
	 * a filling bridge: a fixed one has nothing to cover the freed space with, so all
	 * collapsing the column would do there is shorten the row. Keeping it out of that case
	 * is also what leaves Natural sizing with a Fixed bridge as the only way to get a row
	 * narrower than the section -- which is exactly where the row placement control shows.
	 */
	if (fill != BridgeFill::Fixed) {
		if (section.bridgeSpanEmpty && left.isEmpty())
			leftWidth = 0.0;
		if (section.bridgeSpanEmpty && right.isEmpty())
			rightWidth = 0.0;
	}

	const qreal slack = std::max(0.0, contentWidth - leftWidth - rightWidth);

	BridgedRow row;
	row.leftWidth = leftWidth;
	row.rightWidth = rightWidth;
	row.bridgeWidth = fill == BridgeFill::Fixed ? std::min(naturalBridge, slack) : slack;

	const qreal rowWidth = leftWidth + row.bridgeWidth + rightWidth;
	row.leftX = contentX + alignOffset(section.bridgeRowAlign, contentWidth, rowWidth);
	row.bridgeX = row.leftX + leftWidth;
	row.rightX = row.bridgeX + row.bridgeWidth;

	return row;
}

/*
 * The bridge as it will actually be drawn across a given gap.
 *
 * Both kinds of bridge end up here: a text bridge as the string and the font that makes it
 * span the gap, an art bridge as the tiles laid across it. Everything downstream -- where the
 * row's baseline lands, how tall the row is, what gets painted -- goes through this rather
 * than asking which kind it is, so the two stay interchangeable at every call site.
 */
struct PreparedBridge {
	QString text;
	QFont font;

	bool usesArt = false;
	BridgeArtLayout art;

	bool isEmpty() const { return usesArt ? art.isEmpty() : text.isEmpty(); }

	/*
	 * How far the bridge reaches above the row's baseline. Art rests on that baseline the way
	 * a run of leader dots does, raised by `bridgeOffset` when what the user wants is a rule
	 * running through the middle of the text instead; a text bridge shares the baseline with
	 * the words either side of it, as any other run of glyphs would.
	 */
	qreal ascent(const Section &section) const
	{
		if (isEmpty())
			return 0.0;

		return usesArt ? art.height + section.bridgeOffset : QFontMetricsF(font).ascent();
	}
};

PreparedBridge prepareTextBridge(const Section &section, const TextStyle &style, qreal width)
{
	PreparedBridge prepared;
	prepared.font = makeFont(style);

	if (section.bridge.isEmpty() || width <= 0.0)
		return prepared;

	const qreal unit = QFontMetricsF(prepared.font).horizontalAdvance(section.bridge);
	if (unit <= 0.0)
		return prepared;

	switch (section.bridgeFill) {
	case BridgeFill::Fixed:
		prepared.text = section.bridge;
		break;

	case BridgeFill::Repeat: {
		/*
		 * Whole copies only, centered in the gap by the caller. A partial copy would cut
		 * a leader mid-glyph, which reads as damage rather than design once the bridge
		 * is a word instead of a run of dots. The leftover is at most one copy wide, so
		 * a short bridge unit is what makes this look tight.
		 */
		const int copies = static_cast<int>(width / unit);
		if (copies > 0)
			prepared.text = section.bridge.repeated(copies);
		break;
	}

	case BridgeFill::Stretch:
		if (width < unit)
			break;

		prepared.text = section.bridge;
		/*
		 * Qt adds the spacing after every character including the last, so dividing by
		 * the full length lands the run's advance on `width` exactly instead of
		 * overshooting it by one gap.
		 */
		prepared.font.setLetterSpacing(QFont::AbsoluteSpacing,
					       (width - unit) / static_cast<qreal>(section.bridge.size()));
		break;
	}

	return prepared;
}

PreparedBridge prepareBridge(const Section &section, const TextStyle &style, BridgeArtCache *bridges, qreal width)
{
	if (bridgeTypeIsEmpty(section.bridgeType)) {
		/*
		 * Nothing to draw, and deliberately nothing to measure either: an empty bridge
		 * reports no ascent and no height, so the row is exactly as tall as its own texts
		 * and its baseline is theirs. The space it occupies is still real -- the columns
		 * were placed around `bridgeMinGap` before this was ever called.
		 */
		PreparedBridge prepared;
		prepared.font = makeFont(style);
		return prepared;
	}

	if (!bridgeTypeUsesArt(section.bridgeType))
		return prepareTextBridge(section, style, width);

	PreparedBridge prepared;
	prepared.font = makeFont(style);
	prepared.usesArt = true;
	prepared.art = layoutBridgeArt(section, bridges, width);
	return prepared;
}

/* The width one copy of the bridge wants, which is what a Fixed bridge reserves from a row. */
qreal naturalBridgeWidth(const Section &section, const TextStyle &style, BridgeArtCache *bridges)
{
	/*
	 * An empty bridge is nothing but its own width, which is the whole reason `bridgeMinGap`
	 * exists: it is what keeps the two texts of a naturally sized row off each other when
	 * there is no leader between them to do it.
	 */
	if (bridgeTypeIsEmpty(section.bridgeType))
		return std::max(0.0, section.bridgeMinGap);

	if (!bridgeTypeUsesArt(section.bridgeType))
		return naturalTextWidth(section.bridge, style);

	/* The gaps either end are part of what the art has to be given room for. */
	const qreal tile = bridgeTileWidth(section, bridges);
	return tile > 0.0 ? tile + std::max(0.0, section.bridgeGap) * 2.0 : 0.0;
}

/*
 * Draws the bridge with its top edge at `top` and returns the height it occupies. With a null
 * painter it only measures, like the rest of the layout.
 */
int paintBridge(QPainter *painter, const PreparedBridge &bridge, const Section &section, const TextStyle &style,
		BridgeArtCache *bridges, qreal x, qreal top, qreal width)
{
	if (bridge.isEmpty())
		return 0;

	if (!bridge.usesArt)
		return layoutPreparedText(painter, bridge.text, style, bridge.font, HAlign::Center, x, top, width,
					  false);

	if (painter) {
		/*
		 * A gradient is mapped over a line of the section's text rather than over the art's
		 * own few pixels of height, so a leader shows the same slice of the sweep as the
		 * words either side of it instead of the whole of it crammed into a run of dots.
		 */
		const QFontMetricsF metrics(bridge.font);
		const qreal baseline = top + bridge.ascent(section);
		const QRectF fillBox(x, baseline - metrics.ascent(), width, metrics.height());

		paintBridgeArt(painter, bridge.art, section, style, bridges, QPointF(x, top), fillBox);
	}

	return qCeil(bridge.art.height);
}

/*
 * One line of a stacked pair, as the pair's own drawing order leaves it.
 *
 * A pointer pair rather than a copy because both of them are already owned by the section or
 * the entry being laid out, and a style is the larger half of what would otherwise be copied
 * once per row of a long list.
 */
struct StackedLine {
	const QString *text;
	const TextStyle *style;
};

/*
 * The line of a title/subtitle pair that really is drawn on top.
 *
 * Ordinarily `subtitleFirst` decides it outright, but a pair with one of its two texts left
 * blank draws the other at the top of the block -- so anything anchoring on the top of a pair
 * from the outside, which is to say the leader of a bridged logo row, hangs off the line that is
 * there rather than off one that was skipped.
 *
 * A pair with nothing in it at all reports the line the order would have put second, which is
 * the title in the ordinary case: an empty run has no baseline to offer and the caller falls
 * back to the font's own ascent, so what matters is only which font it falls back to.
 */
StackedLine topStackedLine(const Section &section, const QString &title, const QString &subtitle,
			   const TextStyle &titleStyle, const TextStyle &subtitleStyle)
{
	const StackedLine first{section.subtitleFirst ? &subtitle : &title,
				section.subtitleFirst ? &subtitleStyle : &titleStyle};
	if (!first.text->isEmpty())
		return first;

	return StackedLine{section.subtitleFirst ? &title : &subtitle,
			   section.subtitleFirst ? &titleStyle : &subtitleStyle};
}

/*
 * One title/subtitle pair: two lines stacked inside the column they are given, separated by
 * `subtitleGap`, and returning the height the pair occupies.
 *
 * Takes the two texts rather than the thing holding them, because the same stack serves a list
 * entry and a section's own heading, and the two keep them in different places. Everything that
 * shapes the stack still comes off the section, which is where all of it lives.
 *
 * Each line is aligned by its own style within the full column rather than the two being
 * measured and placed as one group, which is what lets a title sit left with its subtitle
 * right, or either of them be centered against a run of names of differing lengths.
 *
 * `subtitleFirst` swaps only the placement. The title is still `title` drawn in `titleStyle`
 * and the subtitle still `subtitle` drawn in `subtitleStyle`, so flipping the order never
 * moves content between the two fields.
 */
template<typename Record>
int layoutTitleSubtitle(QPainter *painter, const Section &section, const TextStyle &titleStyle,
			const TextStyle &subtitleStyle, const QString &title, const QString &subtitle, qreal x, qreal y,
			qreal width, const Record &record, const SectionPanels *panels = nullptr)
{
	const QString &first = section.subtitleFirst ? subtitle : title;
	const QString &second = section.subtitleFirst ? title : subtitle;
	const TextStyle &firstStyle = section.subtitleFirst ? subtitleStyle : titleStyle;
	const TextStyle &secondStyle = section.subtitleFirst ? titleStyle : subtitleStyle;

	/*
	 * The slots follow the fields, not the placement. `subtitleFirst` swaps which line is drawn on
	 * top and nothing else, so the subtitle's panel goes behind the subtitle wherever the flip has
	 * put it -- exactly as its style does.
	 */
	const BackgroundSlot firstSlot = section.subtitleFirst ? BackgroundSlot::Subtitle : BackgroundSlot::Title;
	const BackgroundSlot secondSlot = section.subtitleFirst ? BackgroundSlot::Title : BackgroundSlot::Subtitle;

	/*
	 * A panel goes under a line whose height is not known until the line has been measured, so a
	 * slot that will paint measures first and then draws. A slot with nothing in it -- which is
	 * every slot until somebody sets one -- lays the line out exactly once, as it always did.
	 */
	const auto panelUnder = [&](BackgroundSlot slot, const QString &text, const TextStyle &style, qreal top) {
		if (!panels || !panels->wants(slot))
			return;

		const int height = layoutText(nullptr, text, style, x, top, width);
		if (height > 0)
			panels->paint(slot, QRectF(x, top, width, height));
	};

	qreal cursor = y;

	/*
	 * A line with no text has no height and takes no gap with it, so a pair carrying only
	 * one of its two texts occupies exactly what that one line does -- a heading row in an
	 * otherwise paired list sits where a single line would rather than reserving space for
	 * the line that is not there.
	 */
	panelUnder(firstSlot, first, firstStyle, cursor);
	const int firstHeight = layoutText(painter, first, firstStyle, x, cursor, width);
	if (firstHeight > 0) {
		record(LayoutBox::Kind::Text, QRectF(x, cursor, width, firstHeight));
		cursor += firstHeight + section.subtitleGap;
	}

	panelUnder(secondSlot, second, secondStyle, cursor);
	const int secondHeight = layoutText(painter, second, secondStyle, x, cursor, width);
	if (secondHeight > 0) {
		record(LayoutBox::Kind::Text, QRectF(x, cursor, width, secondHeight));
		cursor += secondHeight;
	} else if (firstHeight > 0) {
		cursor -= section.subtitleGap;
	}

	return qCeil(cursor - y);
}

/* Collects nothing, for the measure pass a caller makes before it knows where to place a pair. */
const auto kIgnoreBoxes = [](LayoutBox::Kind, const QRectF &) { /* deliberately nothing */ };

/*
 * Where one entry's own column starts, once its indent is counted in.
 *
 * The column is translated rather than narrowed, so every alignment steps by the same amount and
 * an indent means one thing whatever the list is set to -- see Entry::indent. A list with no
 * indents anywhere is arithmetic on a zero and lands exactly where it always did.
 */
qreal indentedX(const Section &section, const Entry &entry, qreal x)
{
	return x + entry.indent * section.indentStep;
}

/*
 * Turns the painter about a rectangle's center for as long as it is in scope, so a divider piece
 * drawn by the very helpers that draw a section's own title and its own logo comes out at the
 * angle its row asked for without either of them learning what an angle is.
 *
 * Nothing at all at zero degrees, which is what every piece in most rolls is set to.
 */
class TurnedPainter {
public:
	TurnedPainter(QPainter *painter, const QRectF &rect, qreal degrees)
		: target(painter && degrees != 0.0 ? painter : nullptr)
	{
		if (!target)
			return;

		target->save();
		target->translate(rect.center());
		target->rotate(degrees);
		target->translate(-rect.center());
	}

	~TurnedPainter()
	{
		if (target)
			target->restore();
	}

	TurnedPainter(const TurnedPainter &) = delete;
	TurnedPainter &operator=(const TurnedPainter &) = delete;

private:
	QPainter *target = nullptr;
};

/*
 * Where every part of one Section Divider goes, in strip space.
 *
 * The artwork is separated from the text and the logos because the three are painted by
 * different machinery: art goes through the divider renderer's stencil, while a word and a mark
 * in a divider are drawn by exactly the helpers that draw a section's own title and its own logo
 * -- which is the point of letting a divider hold them at all.
 */
struct DividerLayout {
	struct TextPiece {
		QString text;
		QRectF rect;
		/* Degrees clockwise about the rect's center; see DividerElement::rotation. */
		qreal rotation = 0.0;
		/* See DividerElement::ownColor. */
		bool ownColor = false;
		QColor color;
	};
	struct LogoPiece {
		LogoArt art;
		/* A copy: the row it came from is built for the layout and gone once it returns. */
		LogoRef ref;
		QRect rect;
		/* Degrees clockwise about the rect's center; see DividerElement::rotation. */
		qreal rotation = 0.0;
	};

	QVector<DividerArtPlacement> art;
	QVector<TextPiece> texts;
	QVector<LogoPiece> logos;

	/* The box the divider spans: its own length and alignment inside the content column. */
	QRectF box;
	/* Total height the divider occupies. Zero when it draws nothing at all. */
	qreal height = 0.0;
};

/* How tall a box reaches once it is turned about its center by `degrees`. */
qreal turnedHeight(const QSizeF &size, qreal degrees)
{
	if (degrees == 0.0)
		return size.height();

	const qreal radians = qDegreesToRadians(degrees);
	return std::abs(size.width() * std::sin(radians)) + std::abs(size.height() * std::cos(radians));
}

/* One element of a lane's drawn row, measured and, once the lane is laid out, placed. */
struct LaneItem {
	DividerElement element;
	/* A piece's own size. A line's height is its drawn thickness, and its width is decided by the lane. */
	QSizeF size;
	/* Image pieces only, resolved once here so the paint pass does not look it up again. */
	LogoArt art;
	qreal x = 0.0;
	/* Lines only: how long the lane made it. */
	qreal length = 0.0;

	bool isLine() const { return element.isLine(); }
	qreal width() const { return isLine() ? length : size.width(); }
};

/* A piece's drawn size at a lane's thickness. Null when it draws nothing -- an empty word, a missing file. */
QSizeF measureDividerPiece(const DividerElement &element, const TextStyle &style, const LogoSource &logos,
			   DividerArtCache *dividers, qreal thickness, qreal available, LogoArt *art)
{
	switch (element.kind) {
	case DividerElement::Kind::Shape:
		return dividerShapeSize(element.shape, element.svgPath, dividers, thickness, element.scale);

	case DividerElement::Kind::Text: {
		if (element.text.isEmpty())
			return QSizeF();
		/*
		 * Measured at its natural width and then laid out into exactly that, so the word occupies
		 * the room it needs and never wraps inside a divider: the lines are what the space around
		 * it is for.
		 */
		const qreal width = naturalTextWidth(element.text, style);
		return QSizeF(width, layoutText(nullptr, element.text, style, 0, 0, width));
	}

	case DividerElement::Kind::Image: {
		*art = logos.resolve(element.logo);
		return QSizeF(logoDrawSize(art->poster, element.logo, qRound(available)));
	}

	case DividerElement::Kind::Line:
		break;
	}
	return QSizeF();
}

/*
 * The join between two neighbours in a lane, already bounded.
 *
 * Two pieces are held `pieceGap` apart, which below zero pushes them into each other -- but never
 * further than halfway into the narrower, past which the row would reorder itself. A line keeps
 * `lineGap` clear of a piece beside it, or runs under it to its middle when it joins; two lines
 * side by side simply meet.
 */
qreal laneJoin(const LaneItem &before, const LaneItem &after, const Divider &divider)
{
	if (before.isLine() && after.isLine())
		return 0.0;

	if (!before.isLine() && !after.isLine()) {
		const qreal limit = std::min(before.size.width(), after.size.width()) / 2.0;
		return std::max<qreal>(divider.pieceGap, -limit);
	}

	const LaneItem &line = before.isLine() ? before : after;
	const LaneItem &piece = before.isLine() ? after : before;
	const qreal half = piece.size.width() / 2.0;
	return line.element.join ? -half : std::max<qreal>(divider.lineGap, -half);
}

/*
 * Shares `free` between the lines of a lane by weight, giving none less than its minimum length.
 *
 * Water-filled: a line whose share falls short of its minimum is given the minimum and taken out,
 * and what is left is shared again among the rest, until every remaining line's share holds. When
 * the minimums alone are more than there is, they are what is drawn and the lane overflows -- the
 * caller has already dropped whatever optional pieces it could.
 */
void shareLaneLength(QVector<LaneItem> &items, qreal free)
{
	QVector<int> active;
	for (int i = 0; i < items.size(); ++i) {
		if (items.at(i).isLine()) {
			items[i].length = 0.0;
			active.append(i);
		}
	}

	qreal remaining = std::max<qreal>(0.0, free);
	for (int pass = 0; pass <= items.size() && !active.isEmpty(); ++pass) {
		qreal weights = 0.0;
		for (int i : active)
			weights += items.at(i).element.weight;

		QVector<int> held;
		for (int i : active) {
			const qreal share = weights > 0.0 ? remaining * items.at(i).element.weight / weights : 0.0;
			if (share < items.at(i).element.minLength)
				held.append(i);
		}

		if (held.isEmpty()) {
			for (int i : active)
				items[i].length = weights > 0.0 ? remaining * items.at(i).element.weight / weights
								: 0.0;
			return;
		}

		for (int i : held) {
			items[i].length = items.at(i).element.minLength;
			remaining = std::max<qreal>(0.0, remaining - items.at(i).length);
			active.removeOne(i);
		}
	}
}

/* `span` with every interval in `cuts` taken out of it, left to right. */
QVector<QPair<qreal, qreal>> cutSpan(qreal from, qreal to, const QVector<QPair<qreal, qreal>> &cuts)
{
	QVector<QPair<qreal, qreal>> pieces = {{from, to}};
	for (const auto &cut : cuts) {
		QVector<QPair<qreal, qreal>> next;
		for (const auto &piece : pieces) {
			if (cut.second <= piece.first || cut.first >= piece.second) {
				next.append(piece);
				continue;
			}
			if (cut.first > piece.first)
				next.append({piece.first, cut.first});
			if (cut.second < piece.second)
				next.append({cut.second, piece.second});
		}
		pieces = next;
	}
	return pieces;
}

/*
 * Composes a divider inside the content column `x`..`x + width`, its top at `top`.
 *
 * Each lane is its own row: its pieces at their own sizes, its lines sharing out whatever room is
 * left by weight. The lanes are stacked about one midline by their own thicknesses, and a piece
 * set to span lanes cuts every other lane's lines around itself, which is how one ornament breaks
 * a stack of rules. Pieces may reach past their lane in any direction -- a diamond is taller than
 * the hairline it sits on -- so the divider's height is whatever everything in it actually covers.
 *
 * Nothing is painted here: the whole figure is measured and placed, and the caller paints from the
 * result. That is what keeps the measure pass and the render pass in agreement -- they are the same
 * call, and a divider whose height is reported as one thing and drawn as another would shift every
 * section under it by the difference.
 */
DividerLayout layoutDivider(const Section &section, const TextStyle &style, const LogoSource &logos,
			    DividerArtCache *dividers, qreal x, qreal top, qreal width)
{
	DividerLayout layout;
	const Divider &divider = section.divider;

	if (!dividers || width <= 0.0 || divider.lanes.isEmpty())
		return layout;

	const qreal span = width * std::clamp(divider.length, 0.01, 1.0);
	qreal left = x;
	if (divider.align == HAlign::Center)
		left = x + (width - span) / 2.0;
	else if (divider.align == HAlign::Right)
		left = x + width - span;

	const int laneCount = std::min(static_cast<int>(divider.lanes.size()), kMaxDividerLanes);

	/* --- Stack the lanes about a midline at y = 0 ---------------------------------------------- */

	qreal stackHeight = (laneCount - 1) * divider.laneGap;
	for (int i = 0; i < laneCount; ++i)
		stackHeight += divider.lanes.at(i).thickness;

	QVector<qreal> laneCenters;
	qreal cursorY = -stackHeight / 2.0;
	for (int i = 0; i < laneCount; ++i) {
		const DividerLane &lane = divider.lanes.at(i);
		laneCenters.append(cursorY + lane.thickness / 2.0 + lane.offsetY);
		cursorY += lane.thickness + divider.laneGap;
	}

	/* --- Lay each lane out along its own row -------------------------------------------------- */

	QVector<QVector<LaneItem>> laneItems(laneCount);

	for (int laneIndex = 0; laneIndex < laneCount; ++laneIndex) {
		const DividerLane &lane = divider.lanes.at(laneIndex);
		const qreal laneLeft = left + lane.inset;
		const qreal laneWidth = span - 2.0 * lane.inset;
		if (laneWidth <= 0.0)
			continue;

		QVector<LaneItem> items;
		for (const DividerElement &element : divider.drawnRow(lane)) {
			LaneItem item{element, QSizeF(), LogoArt()};
			if (element.isLine()) {
				item.size = QSizeF(0.0, lane.thickness * element.scale);
			} else {
				item.size = measureDividerPiece(element, style, logos, dividers, lane.thickness,
								laneWidth, &item.art);
				/* A piece that measures to nothing is dropped along with the joins beside it. */
				if (!(item.size.width() > 0.0 && item.size.height() > 0.0))
					continue;
			}
			items.append(item);
		}

		const auto fixedWidth = [&divider](const QVector<LaneItem> &row, qreal *minimums) {
			qreal fixed = 0.0;
			*minimums = 0.0;
			for (int i = 0; i < row.size(); ++i) {
				if (i > 0)
					fixed += laneJoin(row.at(i - 1), row.at(i), divider);
				if (row.at(i).isLine())
					*minimums += row.at(i).element.minLength;
				else
					fixed += row.at(i).size.width();
			}
			return fixed;
		};

		qreal minimums = 0.0;
		qreal fixed = fixedWidth(items, &minimums);

		/*
		 * Too narrow for the lines' own minimums: the pieces marked optional are the first to go,
		 * all together, so a lane loses its flourishes before its rule is crushed.
		 */
		if (laneWidth - fixed < minimums && std::any_of(items.cbegin(), items.cend(), [](const LaneItem &item) {
			    return item.element.optional;
		    })) {
			items.erase(std::remove_if(items.begin(), items.end(),
						   [](const LaneItem &item) {
							   return !item.isLine() && item.element.optional;
						   }),
				    items.end());
			fixed = fixedWidth(items, &minimums);
		}

		shareLaneLength(items, laneWidth - fixed);

		qreal total = fixed;
		for (const LaneItem &item : items) {
			if (item.isLine())
				total += item.length;
		}

		/*
		 * A lane whose lines take up the slack spans exactly its width. One with nothing to take it
		 * up -- no lines, or none with any weight -- is centered, and one too wide for itself
		 * overflows evenly either way rather than off one edge.
		 */
		qreal cursor = laneLeft + (laneWidth - total) / 2.0;
		for (int i = 0; i < items.size(); ++i) {
			if (i > 0)
				cursor += laneJoin(items.at(i - 1), items.at(i), divider);
			items[i].x = cursor;
			cursor += items.at(i).width();
		}

		laneItems[laneIndex] = items;
	}

	/* --- Where spanning pieces cut the other lanes ------------------------------------------- */

	QVector<QVector<QPair<qreal, qreal>>> cuts(laneCount);
	for (int laneIndex = 0; laneIndex < laneCount; ++laneIndex) {
		for (const LaneItem &item : laneItems.at(laneIndex)) {
			if (item.isLine() || !item.element.spanLanes)
				continue;
			const qreal clearance = std::max<qreal>(divider.lineGap, -item.size.width() / 2.0);
			const QPair<qreal, qreal> cut{item.x - clearance, item.x + item.size.width() + clearance};
			for (int other = 0; other < laneCount; ++other) {
				if (other != laneIndex)
					cuts[other].append(cut);
			}
		}
	}

	/* --- Place everything, lines first ------------------------------------------------------- */

	/*
	 * Lines go in before pieces, so a piece is drawn over the line it sits on. That makes no
	 * difference to tinted artwork -- it all goes into one silhouette -- but a custom picture left in
	 * its own colors is painted straight to the strip, and a rule across the front of it is not the
	 * ornament anybody placed.
	 */
	qreal minY = 0.0;
	qreal maxY = 0.0;
	bool any = false;
	const auto cover = [&](qreal topEdge, qreal bottomEdge) {
		minY = any ? std::min(minY, topEdge) : topEdge;
		maxY = any ? std::max(maxY, bottomEdge) : bottomEdge;
		any = true;
	};

	for (int laneIndex = 0; laneIndex < laneCount; ++laneIndex) {
		for (const LaneItem &item : laneItems.at(laneIndex)) {
			if (!item.isLine() || item.length <= 0.0)
				continue;

			const qreal thickness = item.size.height();
			const qreal lineTop = laneCenters.at(laneIndex) + item.element.offsetY - thickness / 2.0;
			/* Empty space still holds its room open, but has nothing to draw or to make the divider taller. */
			if (dividerShapeIsEmpty(item.element.lineShape))
				continue;
			cover(lineTop, lineTop + thickness);

			for (const auto &piece : cutSpan(item.x, item.x + item.length, cuts.at(laneIndex))) {
				const QVector<QRectF> tiles = layoutDividerArm(
					item.element.lineShape, item.element.lineSvgPath, dividers,
					QRectF(piece.first, lineTop, piece.second - piece.first, thickness));
				for (const QRectF &tile : tiles) {
					layout.art.append(DividerArtPlacement{
						tile, item.element.lineShape, item.element.lineSvgPath,
						item.element.flip, 0.0, item.element.ownColor, item.element.color});
				}
			}
		}
	}

	for (int laneIndex = 0; laneIndex < laneCount; ++laneIndex) {
		for (const LaneItem &item : laneItems.at(laneIndex)) {
			if (item.isLine())
				continue;

			const DividerElement &element = item.element;
			const qreal centerY = laneCenters.at(laneIndex) + element.offsetY;
			const QRectF box(item.x, centerY - item.size.height() / 2.0, item.size.width(),
					 item.size.height());
			const qreal reach = turnedHeight(item.size, element.rotation) / 2.0;
			cover(centerY - reach, centerY + reach);

			/*
			 * Artwork is truly mirrored when flipped; a word and a picture are never set backwards,
			 * so their lean is reflected instead -- which keeps a tilted year at one end the answering
			 * figure to the one at the other.
			 */
			const qreal lean = element.flip ? -element.rotation : element.rotation;

			switch (element.kind) {
			case DividerElement::Kind::Shape:
				layout.art.append(DividerArtPlacement{box, element.shape, element.svgPath, element.flip,
								      element.rotation, element.ownColor,
								      element.color});
				break;
			case DividerElement::Kind::Text:
				layout.texts.append(DividerLayout::TextPiece{element.text, box, lean, element.ownColor,
									     element.color});
				break;
			case DividerElement::Kind::Image:
				layout.logos.append(
					DividerLayout::LogoPiece{item.art, element.logo, box.toRect(), lean});
				break;
			case DividerElement::Kind::Line:
				break;
			}
		}
	}

	if (!any || maxY <= minY)
		return DividerLayout();

	/* --- Move the whole figure down so its highest point is the top of the section ------------- */

	const qreal shift = top - minY;
	for (DividerArtPlacement &placement : layout.art)
		placement.rect.translate(0.0, shift);
	for (DividerLayout::TextPiece &piece : layout.texts)
		piece.rect.translate(0.0, shift);
	for (DividerLayout::LogoPiece &piece : layout.logos)
		piece.rect.translate(0, qRound(shift));

	layout.height = maxY - minY;
	layout.box = QRectF(left, top, span, layout.height);
	return layout;
}

/* How far outside its own box one section can paint. Zero for a section that draws nothing. */
double sectionBleed(const Document &document, const Section &section)
{
	if (!section.visible)
		return 0.0;

	/*
	 * A panel's outset reaches outside the box it was given exactly as a shadow does, and is
	 * counted first because it is the one thing here a section of *any* type can carry -- a
	 * Spacer with a band of color across it draws nothing else at all, and a bleed taken only
	 * from the styles would cut that band off at the nearest tile seam.
	 */
	double bleed = 0.0;
	for (const SectionBackground &entry : section.backgrounds)
		bleed = std::max(bleed, document.effectiveBackground(section, entry.slot).bleed());

	/* A container paints what its children paint, a block's included: its picture is theirs. */
	for (const Section &child : section.children)
		bleed = std::max(bleed, sectionBleed(document, child));

	/*
	 * Logos cast the style's shadow as well, so a section that only places art counts
	 * too -- and a divider counts whatever its center holds, since its rule is inked by
	 * the same style and can carry the same shadow with nothing but artwork in it.
	 */
	if (!(sectionUsesText(section.type) || sectionUsesLogos(section.type) ||
	      section.type == SectionType::SectionDivider))
		return bleed;

	bleed = std::max({bleed, document.effectiveStyle(section).effectBleed(),
			  document.effectiveSecondaryStyle(section).effectBleed()});
	/*
	 * A bridge inked separately can carry a heavier shadow than either text beside it, and
	 * it is counted for every section rather than only the bridged shapes: the override
	 * costs nothing to resolve for a section that never draws a bridge, and the alternative
	 * is this predicate and the layout switch's having to agree on which types those are.
	 */
	return std::max(bleed, document.effectiveBridgeStyle(section).effectBleed());
}

int pictureMargin(const Document &document, const Section &section);

/*
 * The height of every row of one section's list, as the layout pass measured them.
 *
 * Recorded once, when the roll is laid out, and handed back to every chunk of the section that is
 * painted afterwards -- so a chunk skips the rows it cannot see by their heights rather than by
 * laying each of them out again. Without it, a list of four hundred names measured all four hundred
 * once per chunk, which is the cost of the list's length squared moved from painting into measuring.
 * Indexed by entry, or by grid row for a list in columns; the passes walk the rows in the same order
 * because they are the same code.
 */
struct RowLedger {
	QVector<int> *record = nullptr;
	const QVector<int> *replay = nullptr;
	/* Where this section's own rows start. Past 0 only for a section inside a container. */
	int base = 0;

	void note(int height) const
	{
		if (record)
			record->append(height);
	}

	/* The recorded height of a row, or -1 when there is none to hand. */
	int height(int row) const
	{
		return replay && row >= 0 && base + row < replay->size() ? replay->at(base + row) : -1;
	}

	/*
	 * A container's ledger is its children's, end to end, each led by two numbers: how many entries
	 * the child took, and how tall it came out. That is what lets a chunk of a group skip the
	 * children it cannot see, and a list inside one skip its rows, exactly as at the top level.
	 * `at` is where the child's stretch starts; a container counts it up from its own base.
	 */
	RowLedger open(int at) const
	{
		if (!record)
			return RowLedger{nullptr, replay, at + 2};
		record->append({0, 0});
		return RowLedger{record, nullptr, static_cast<int>(record->size())};
	}

	void close(const RowLedger &child, int height, int *at) const
	{
		if (record) {
			(*record)[child.base - 2] = static_cast<int>(record->size()) - child.base;
			(*record)[child.base - 1] = height;
		} else {
			skim(at);
		}
	}

	/* The height recorded for the child whose stretch starts at `*at`, which moves past it; -1 for none. */
	int skim(int *at) const
	{
		if (!replay || *at < 0 || *at + 1 >= replay->size())
			return -1;
		const int height = replay->at(*at + 1);
		*at += 2 + replay->at(*at);
		return height;
	}
};

/*
 * The rows of a list a painter can actually see.
 *
 * A section is painted a chunk at a time, and a list of four hundred names is a section many chunks
 * tall. Painting every row into every chunk -- and leaving the clip to throw nearly all of it away --
 * made a long list cost its length squared. Laying a row out is cheap and painting it is not, so a
 * row is measured first and painted only when it reaches the band the painter can see; every row is
 * still measured, which is what keeps every row below it exactly where it was.
 *
 * The band is the painter's clip grown by everything the section can paint outside a row's own box,
 * so a shadow or an outset reaching in from a row outside it is still drawn. Inactive -- every row
 * reaches -- for a painter with no clip, and for no painter at all.
 */
struct RowCull {
	bool active = false;
	qreal top = 0.0;
	qreal bottom = 0.0;

	bool reaches(qreal y, qreal height) const { return !active || (y + height >= top && y <= bottom); }
};

RowCull rowCull(QPainter *painter, const Document &document, const Section &section)
{
	if (!painter || !painter->hasClipping())
		return RowCull();

	const QRectF clip = painter->clipBoundingRect();
	const qreal pad = pictureMargin(document, section);
	return RowCull{true, clip.top() - pad, clip.bottom() + pad};
}

/*
 * Both passes of the layout run through this one function. With `painter` set it draws
 * into the current tile; with `painter` null it only reports the height. `top` is the
 * section's Y position in strip space, which is also painter space -- callers translate
 * the painter by the tile offset before drawing.
 *
 * `boxes`, when given, collects the rectangles things were placed in for the designer's layout
 * overlay. Only the measure pass is ever asked for them -- see BoxCollector.
 */
/*
 * The part of the canvas a section is laid out in: all of it, a group's box, or a cell of a row.
 * `fill` gives the section the whole of it whatever its own width says -- in a row that width is
 * the cell's share, and has already been spent.
 */
struct Frame {
	int x = 0;
	/* 0 is the canvas. */
	int width = 0;
	bool fill = false;
};

/* The entry a grid shows in a cell, or `count` for a cell with nothing in it. */
int gridIndex(const Section &section, int row, int column, int rows, int columns, int count)
{
	if (section.fillAcross)
		return row * columns + column;
	if (!section.balanceColumns)
		return column * rows + row;

	/* Evened out: the columns that must hold a full run come first, and the rest are one short. */
	const int full = count % columns == 0 ? columns : count % columns;
	const int before = column <= full ? column * rows : full * rows + (column - full) * (rows - 1);
	return row < (column < full ? rows : rows - 1) ? before + row : count;
}

int layoutSection(QPainter *painter, const Section &section, const Document &document, const LogoSource &logos,
		  BridgeArtCache *bridges, DividerArtCache *dividers, int top, BoxCollector *boxes = nullptr,
		  AnimatedCollector *animated = nullptr, StickyCollector *sticky = nullptr,
		  const RowLedger &ledger = RowLedger(), CueCollector *cues = nullptr, const Frame &frame = Frame());

/*
 * Lays a container's children out, one under the next, and returns the height they come to.
 *
 * The children go through the very same layout call every other section does -- they *are* sections
 * -- so a block or a group holds whatever the roll holds and nothing here has to know what any of it
 * is.
 */
int layoutChildren(QPainter *painter, const Section &parent, const Document &document, const LogoSource &logos,
		   BridgeArtCache *bridges, DividerArtCache *dividers, int top, BoxCollector *boxes,
		   AnimatedCollector *animated, StickyCollector *sticky, CueCollector *cues, const Frame &frame,
		   const RowLedger &ledger = RowLedger())
{
	const bool clipped = painter && painter->hasClipping();
	const QRectF clip = clipped ? painter->clipBoundingRect() : QRectF();

	int y = top;
	int at = ledger.base;
	for (const Section &child : parent.children) {
		if (!child.visible)
			continue;

		/* A child the painter cannot reach is known by its recorded height and not laid out at all. */
		int probe = at;
		int height = clipped ? ledger.skim(&probe) : -1;
		if (height >= 0) {
			const int margin = pictureMargin(document, child);
			if (y + height + margin >= clip.top() && y - margin <= clip.bottom())
				height = -1;
		}

		const RowLedger rows = ledger.open(at);
		if (height < 0)
			height = layoutSection(painter, child, document, logos, bridges, dividers, y, boxes, animated,
					       sticky, rows, cues, frame);
		ledger.close(rows, height, &at);
		y += height;
	}

	return y - top;
}

int layoutSection(QPainter *painter, const Section &section, const Document &document, const LogoSource &logos,
		  BridgeArtCache *bridges, DividerArtCache *dividers, int top, BoxCollector *boxes,
		  AnimatedCollector *animated, StickyCollector *sticky, const RowLedger &ledger, CueCollector *cues,
		  const Frame &frame)
{
	const int frameX = frame.x;
	const int frameWidth = frame.width > 0 ? frame.width : document.width;

	/*
	 * An Action section is a marker and nothing else: no height, no padding, no panel, no picture.
	 * Reported before anything below can measure it, so that it cannot take up room by accident.
	 */
	if (section.type == SectionType::Action || section.type == SectionType::PageBreak) {
		/* A page break is a marker too: drawn by the overlay as a line, and read by the pages timeline. */
		if (boxes && boxes->boxes)
			boxes->boxes->append(
				LayoutBox{LayoutBox::Kind::Action, boxes->section, QRectF(frameX, top, frameWidth, 0)});
		if (cues && section.type == SectionType::Action)
			cues->add(section, top);
		return 0;
	}

	/* Reads as one call at every site whether or not anyone is collecting. */
	const auto record = [boxes](LayoutBox::Kind kind, const QRectF &rect) {
		if (boxes)
			boxes->add(kind, rect);
	};

	/*
	 * Every logo goes through here: it is what keeps the overlay's box and the animated logo's
	 * hole in agreement, since neither can be reported without the other.
	 */
	const auto recordLogo = [&record, animated](const LogoArt &art, const LogoRef &ref, const QRect &box,
						    const TextStyle &ink) {
		record(LayoutBox::Kind::Logo, QRectF(box));
		if (animated)
			animated->add(art, ref, box, ink);
	};

	/*
	 * The section's box: a share of the canvas width, placed within it by `sectionAlign`, with
	 * `marginX` taken off each of the box's own edges. A margin alone can only ever center the
	 * content, since it insets both sides equally; the box is what lets a section sit against
	 * one edge of the canvas with the margin still holding it clear of that edge.
	 *
	 * At the defaults -- the full width, centered -- the box is the canvas and this is exactly
	 * the inset from both edges that it has always been.
	 */
	/*
	 * A sticky block is the exception: it spans the canvas whatever these say, because what it
	 * holds is whole sections and each of them carries a box of its own. Two nested shares of the
	 * width would be two settings for one thing, and the inner one is the one that can already
	 * say everything the outer one could.
	 */
	const bool spansCanvas = section.type == SectionType::StickyBlock;

	const qreal boxWidth = spansCanvas || frame.fill ? frameWidth
							 : std::clamp(section.sectionWidth, 0.0, 1.0) * frameWidth;
	const int boxX = spansCanvas ? frameX
				     : frameX + qRound(alignOffset(section.sectionAlign, frameWidth, boxWidth));

	/*
	 * The nudge is added to the content's left edge and taken out of nothing: the whole of what
	 * the section draws slides with it, keeping the arrangement inside the box rather than
	 * reflowing into a narrower one. A block spans the canvas and its children carry offsets of
	 * their own, so it takes none of its own -- see Section::contentOffsetX.
	 */
	const int contentX = spansCanvas ? frameX : boxX + section.marginX + section.contentOffsetX;
	const int contentWidth = spansCanvas ? frameWidth : std::max(1, qRound(boxWidth) - section.marginX * 2);

	/* Resolved once here so nothing below can accidentally bypass a preset binding. */
	const TextStyle &style = document.effectiveStyle(section);

	const SectionPanels panels(painter, document, section, logos.stills);
	const RowCull cull = rowCull(painter, document, section);

	/*
	 * The section's own panel, which sits behind everything below and therefore has to go down
	 * before any of it -- and needs the section's finished height, which is not known until all of
	 * it has been laid out. So the section measures itself once and then draws.
	 *
	 * The recursion terminates on the painter: the measuring call passes none, and a call with no
	 * painter paints no panel and so never measures again. It costs a second pass over one
	 * section, and only over a section that has actually been given a panel.
	 *
	 * A sticky block is the exception. It leaves a hole in the strip rather than drawing into it,
	 * so a panel painted here would be a card hanging in the roll where the block used to be; its
	 * panel goes into the block's own picture instead, down in the branch below.
	 */
	if (section.type != SectionType::StickyBlock && panels.wants(BackgroundSlot::Section)) {
		const int measured = layoutSection(nullptr, section, document, logos, bridges, dividers, top);
		panels.paint(BackgroundSlot::Section, QRectF(boxX, top, boxWidth, measured));
	}

	int y = top + section.paddingTop;
	const int contentTop = y;

	switch (section.type) {
	case SectionType::Spacer:
		y += section.spacerHeight;
		break;

	/* Never reached: a marker -- an Action or a Page Break -- returns at the top of this call. */
	case SectionType::Action:
	case SectionType::PageBreak:
		break;

	case SectionType::StickyBlock: {
		/*
		 * The block takes up its slot in the roll exactly as its content would have inline, so
		 * everything above and below it sits where it always did and the slot goes on scrolling
		 * after the block has detached from it. What it does *not* do is draw into the roll: with
		 * a painter this leaves the slot empty, and the block is a layer of its own -- see
		 * paintBlockPicture, which is what draws it.
		 *
		 * Its children report their animated logos as the block's, so that they are drawn over
		 * the block's picture wherever the block goes rather than over the slot it left behind.
		 */
		/*
		 * The block's place among the placements is taken before its children are laid out, so that
		 * a block inside it can name it as the block it rides with.
		 */
		const int index = sticky && sticky->placements ? static_cast<int>(sticky->placements->size()) : -1;
		if (index >= 0)
			sticky->placements->append(StickyBlockPlacement());
		StickyCollector inner{index >= 0 ? sticky->placements : nullptr, index >= 0 ? sticky->section : -1,
				      index};

		AnimatedCollector blockLogos;
		AnimatedCollector *childLogos = nullptr;
		if (animated && index >= 0) {
			blockLogos = AnimatedCollector{animated->placements, animated->section, index};
			childLogos = &blockLogos;
		}

		/* Markers inside a block travel with the block, measured from its slot like its logos. */
		CueCollector blockCues;
		CueCollector *childCues = nullptr;
		if (cues && index >= 0) {
			blockCues = CueCollector{cues->placements, cues->section, index, y};
			childCues = &blockCues;
		}

		const int cuesBefore = childCues ? static_cast<int>(childCues->placements->size()) : 0;
		const int height = layoutChildren(nullptr, section, document, logos, bridges, dividers, y, boxes,
						  childLogos, index >= 0 ? &inner : nullptr, childCues, frame);

		/*
		 * A block that holds nothing but markers has no slot and is never placed, so there is no
		 * block for them to travel with: they go with the roll instead, from where the block was.
		 */
		if (childCues && height <= 0) {
			for (int i = cuesBefore; i < childCues->placements->size(); ++i) {
				ActionCuePlacement &cue = (*childCues->placements)[i];
				cue.block = sticky->parent;
				cue.top += y;
			}
		}
		record(LayoutBox::Kind::Sticky, QRectF(frameX, y, frameWidth, height));

		/* Nothing inside a block with no height can have been placed after it, so it is the last. */
		if (index >= 0 && height <= 0)
			sticky->placements->removeLast();

		if (index >= 0 && height > 0) {
			/*
			 * The picture is grown at top and bottom by whatever the block and its children can
			 * paint outside the slot -- a shadow cast by the first or last child, the panel's
			 * outset. Unlike a section, whose neighbors' pictures would catch it anyway, there is
			 * nothing outside this picture to catch it in.
			 */
			StickyBlockPlacement placement;
			placement.rect = QRectF(0, y, document.width, height);
			placement.source = &section;
			placement.section = sticky->section;
			placement.parent = sticky->parent;
			placement.frameX = frameX;
			placement.frameWidth = frameWidth;
			placement.entrance = section.stickyEntrance;
			placement.fadeIn = section.stickyFadeIn;
			placement.anchor = section.stickyAnchor;
			placement.canvasPosition = section.stickyCanvasPosition;
			placement.offset = section.stickyOffset;
			placement.hold = section.stickyHold;
			placement.holdForever = section.stickyHoldForever;
			placement.release = section.stickyRelease;
			placement.margin = qCeil(sectionBleed(document, section));
			(*sticky->placements)[index] = placement;
		}

		y += height;
		break;
	}

	case SectionType::Group:
		/* A folder: its children one under the next, inside whatever box the group was given. */
		y += layoutChildren(painter, section, document, logos, bridges, dividers, y, boxes, animated, sticky,
				    cues, Frame{contentX, contentWidth}, ledger);
		break;

	case SectionType::Row: {
		/*
		 * Each child in a cell of its own, side by side. A cell's share of the width is the child's
		 * own section width against its neighbors'; markers take no cell and fire at the row's top.
		 */
		QVector<const Section *> cells;
		double weights = 0.0;
		for (const Section &child : section.children) {
			if (!child.visible)
				continue;
			if (child.type == SectionType::Action || child.type == SectionType::PageBreak) {
				layoutSection(nullptr, child, document, logos, bridges, dividers, y, nullptr, nullptr,
					      nullptr, RowLedger(), cues);
				continue;
			}
			cells.append(&child);
			weights += std::max(0.01, child.sectionWidth);
		}
		if (cells.isEmpty())
			break;

		const double room = std::max(1.0, contentWidth - (cells.size() - 1.0) * section.columnGap);
		QVector<Frame> frames;
		double used = 0.0;
		for (const Section *cell : std::as_const(cells)) {
			const double share = std::max(0.01, cell->sectionWidth) / weights * room;
			frames.append(Frame{contentX + qRound(used + frames.size() * section.columnGap),
					    std::max(1, qRound(share)), true});
			used += share;
		}

		/*
		 * Cells lined up at the top need no height but their own, so they are laid out once. Any
		 * other alignment needs every height first: read back from the ledger when a chunk is being
		 * painted, measured otherwise.
		 */
		const bool aligned = section.cellAlign != StickyAnchor::Top;
		QVector<int> heights(cells.size(), 0);
		int rowHeight = 0;
		for (int i = 0, peek = ledger.base; aligned && i < cells.size(); ++i) {
			const int known = ledger.skim(&peek);
			heights[i] = known >= 0 ? known
						: layoutSection(nullptr, *cells.at(i), document, logos, bridges,
								dividers, y, nullptr, nullptr, nullptr, RowLedger(),
								nullptr, frames.at(i));
			rowHeight = std::max(rowHeight, heights.at(i));
		}

		/* The pass that draws, reports and records -- and, for cells at the top, measures as well. */
		if (!aligned || painter || boxes || animated || sticky || cues || ledger.record) {
			for (int i = 0, at = ledger.base; i < cells.size(); ++i) {
				const int cellTop = y + qRound((rowHeight - heights.at(i)) *
							       stickyAnchorFraction(section.cellAlign));
				const RowLedger rows = ledger.open(at);
				const int height = layoutSection(painter, *cells.at(i), document, logos, bridges,
								 dividers, aligned ? cellTop : y, boxes, animated,
								 sticky, rows, cues, frames.at(i));
				ledger.close(rows, height, &at);
				if (!aligned)
					rowHeight = std::max(rowHeight, height);
			}
		}
		y += rowHeight;
		break;
	}

	case SectionType::Table: {
		/* Columns share the width by weight; a table with none declared is one column of first texts. */
		QVector<TableColumn> columns = section.tableColumns;
		if (columns.isEmpty())
			columns.append(TableColumn());
		double weights = 0.0;
		for (const TableColumn &column : columns)
			weights += std::max(0.01, column.weight);

		const double room = std::max(1.0, contentWidth - (columns.size() - 1.0) * section.columnGap);
		const TextStyle &headerStyle = document.effectiveSecondaryStyle(section);
		QVector<QRect> cells;
		QVector<TextStyle> cellStyles, headerStyles;
		double used = 0.0;
		for (int i = 0; i < columns.size(); ++i) {
			const double share = std::max(0.01, columns.at(i).weight) / weights * room;
			cells.append(QRect(contentX + qRound(used + i * section.columnGap), 0,
					   std::max(1, qRound(share)), 0));
			used += share;
			/* A cell is set in the section's style and its column's alignment. */
			cellStyles.append(style);
			cellStyles.last().align = columns.at(i).align;
			headerStyles.append(headerStyle);
			headerStyles.last().align = columns.at(i).align;
		}

		/* One row, laid out and -- with a target -- drawn; `entry` null is the header row. */
		const auto layoutRow = [&](QPainter *target, const Entry *entry, int rowTop) {
			int height = 0;
			for (int i = 0; i < columns.size(); ++i) {
				const QString &text = entry ? entry->cell(i) : columns.at(i).header;
				const int cell = layoutText(target, text, entry ? cellStyles.at(i) : headerStyles.at(i),
							    cells.at(i).x(), rowTop, cells.at(i).width());
				if (target == painter)
					record(LayoutBox::Kind::Text,
					       QRectF(cells.at(i).x(), rowTop, cells.at(i).width(), cell));
				height = std::max(height, cell);
			}
			return height;
		};
		const auto paintedRow = [&](BackgroundSlot slot, const Entry *entry) {
			if (panels.wants(slot))
				panels.paint(slot, QRectF(contentX, y, contentWidth, layoutRow(nullptr, entry, y)));
			return layoutRow(painter, entry, y);
		};

		const bool headed = section.tableHeader &&
				    std::any_of(columns.begin(), columns.end(),
						[](const TableColumn &column) { return !column.header.isEmpty(); });
		if (headed)
			y += paintedRow(BackgroundSlot::Title, nullptr) + section.entryGap;

		for (int index = 0; index < section.entries.size(); ++index) {
			const Entry &entry = section.entries.at(index);
			if (cull.active) {
				const int known = ledger.height(index);
				const int measured = known >= 0 ? known : layoutRow(nullptr, &entry, y);
				if (!cull.reaches(y, measured)) {
					y += measured + section.entryGap;
					continue;
				}
			}
			const int height = paintedRow(panels.entrySlot(index), &entry);
			ledger.note(height);
			y += height + section.entryGap;
		}
		if (headed || !section.entries.isEmpty())
			y -= section.entryGap;
		break;
	}

	case SectionType::SectionDivider: {
		const DividerLayout divider = layoutDivider(section, style, logos, dividers, contentX, y, contentWidth);

		if (painter && divider.height > 0.0) {
			const QRectF fillBox = divider.box;

			/*
			 * The divider's own panel, over the box its artwork occupies rather than the
			 * section's -- which is the narrower and shorter of the two, since a divider set
			 * shorter than its section sits inside it. Down before the art, so a rule drawn on
			 * a band reads as being on it.
			 */
			panels.paint(BackgroundSlot::Divider, fillBox);

			/*
			 * The artwork takes the bridge's ink override, because "color the art
			 * apart from the words" is one want with two names: a divider whose rule
			 * carries the title's gold sweep while its own label stays white is the
			 * same edit as yellow leader dots under white names.
			 */
			paintDividerArt(painter, divider.art, section.divider.tint,
					document.effectiveBridgeStyle(section), dividers, fillBox);

			/*
			 * A word and a mark in a divider go through the very helpers that draw a
			 * section's own title and its own logo, so they pick up the style's gradient,
			 * outline and shadow without a second implementation of any of it.
			 */
			for (const DividerLayout::TextPiece &piece : divider.texts) {
				const TurnedPainter turned(painter, piece.rect, piece.rotation);
				layoutText(painter, piece.text,
					   piece.ownColor ? dividerInkIn(style, piece.color) : style, piece.rect.left(),
					   piece.rect.top(), piece.rect.width());
			}

			for (const DividerLayout::LogoPiece &piece : divider.logos) {
				const TurnedPainter turned(painter, piece.rect, piece.rotation);
				paintLogo(painter, piece.art, piece.rect, style, piece.ref.playback);
			}
		}

		for (const DividerLayout::TextPiece &piece : divider.texts)
			record(LayoutBox::Kind::Text, piece.rect);
		for (const DividerLayout::LogoPiece &piece : divider.logos)
			recordLogo(piece.art, piece.ref, piece.rect, style);

		if (divider.height > 0.0)
			record(LayoutBox::Kind::Divider, divider.box);
		y += qRound(divider.height);
		break;
	}

	case SectionType::Title:
	case SectionType::Header: {
		/* Measured before it is drawn only when there is a panel to go under it; see SectionPanels. */
		if (panels.wants(BackgroundSlot::Title)) {
			const int measured = layoutText(nullptr, section.text, style, contentX, y, contentWidth);
			if (measured > 0)
				panels.paint(BackgroundSlot::Title, QRectF(contentX, y, contentWidth, measured));
		}

		const int height = layoutText(painter, section.text, style, contentX, y, contentWidth);
		record(LayoutBox::Kind::Text, QRectF(contentX, y, contentWidth, height));
		y += height;
		break;
	}

	case SectionType::TitleWithSubtitle:
	case SectionType::HeaderWithSubtitle: {
		/*
		 * The section's own pair, through the very stack a title/subtitle list lays each of its
		 * entries out with. A heading with a line under it and a list of one pair are the same
		 * geometry, so `subtitleGap`, `subtitleFirst` and the empty-line courtesy come across
		 * whole rather than being written a second time and drifting from it.
		 */
		y += layoutTitleSubtitle(painter, section, style, document.effectiveSecondaryStyle(section),
					 section.text, section.secondaryText, contentX, y, contentWidth, record,
					 &panels);
		break;
	}

	case SectionType::LogoTitle:
	case SectionType::LogoHeader: {
		const LogoArt art = logos.resolve(section.logo);
		const QSize size = logoDrawSize(art.poster, section.logo, contentWidth);
		const int x = contentX + qRound(alignOffset(style.align, contentWidth, size.width()));
		const QRect box(QPoint(x, y), size);
		/*
		 * Behind the artwork's own box rather than the column it was placed in, so a card sits
		 * under the wordmark rather than running the width of the section. The outset is what
		 * takes it wider when that is what is wanted.
		 */
		panels.paint(BackgroundSlot::Logo, QRectF(box));
		paintLogo(painter, art, box, style, section.logo.playback);
		recordLogo(art, section.logo, box, style);
		y += size.height();
		break;
	}

	case SectionType::TitleWithLogo:
	case SectionType::HeaderWithLogo:
	case SectionType::TitleWithSubtitleAndLogo:
	case SectionType::HeaderWithSubtitleAndLogo: {
		/*
		 * The four shapes differ in what goes in the text column and in nothing else: the column
		 * is measured, divided from the logo and centered against it the same way whether it holds
		 * one line or a pair. That is why they share a branch rather than a second copy of the
		 * placement -- the alternative is two logo rows that agree until one of them is edited.
		 *
		 * A single-line type is the pair with an empty subtitle, which the stack already draws as
		 * the one line at the one height, taking no gap with it. So the plain shapes go through
		 * the same call and come out where they always did.
		 */
		const TextStyle &subtitleStyle = document.effectiveSecondaryStyle(section);
		const QString subtitle = sectionUsesSubtitles(section.type) ? section.secondaryText : QString();
		const bool hasText = !section.text.isEmpty() || !subtitle.isEmpty();

		const LogoArt art = logos.resolve(section.logo);
		const int logoBudget = std::max(1, contentWidth / 3);
		const QSize logoSize = logoDrawSize(art.poster, section.logo, logoBudget);

		const LogoRow row = placeLogoRow(section, contentX, contentWidth, logoSize.width(),
						 naturalPairWidth(section.text, subtitle, style, subtitleStyle),
						 hasText);

		/*
		 * Measured with nothing collected, because where the block goes is not known until its
		 * height is: the boxes are recorded by the placing pass below, at the top the row
		 * actually gives it.
		 */
		const int textHeight = layoutTitleSubtitle(nullptr, section, style, subtitleStyle, section.text,
							   subtitle, 0, 0, row.textWidth, kIgnoreBoxes);
		const int rowHeight = std::max(logoSize.height(), textHeight);
		const qreal textTop = y + (rowHeight - textHeight) / 2.0;

		/* The logo and the text block are centered against each other within the row. */
		const QRect logoBox(QPoint(qRound(row.logoX), y + (rowHeight - logoSize.height()) / 2), logoSize);
		panels.paint(BackgroundSlot::Logo, QRectF(logoBox));
		paintLogo(painter, art, logoBox, style, section.logo.playback);
		recordLogo(art, section.logo, logoBox, style);

		/* Records the box of each line it actually draws, so the overlay is the stack's own. */
		layoutTitleSubtitle(painter, section, style, subtitleStyle, section.text, subtitle, row.textX, textTop,
				    row.textWidth, record, &panels);

		if (section.logoPlacement == LogoPlacement::Bridged) {
			/*
			 * The bridge's own ink over the row's own font, so recoloring a leader cannot
			 * move the row it runs through. Resolved here rather than beside `style`
			 * because it is a merge and costs a copy, which only the two bridged shapes
			 * have any use for.
			 */
			const TextStyle bridgeStyle = document.effectiveBridgeStyle(section);
			const PreparedBridge bridge = prepareBridge(section, bridgeStyle, bridges, row.bridgeWidth);
			/*
			 * Hung off the text's own baseline, so a leader lands on it whatever the
			 * bridge is made of: text in the same font needs no offset at all, and art
			 * sits on the same line rather than on the top of the text's box. A row with
			 * no text at all still has the font's own ascent to hang it from.
			 *
			 * With a subtitle it is the baseline of whichever line is drawn on top, so
			 * adding a second line under a bridged heading leaves the leader exactly where
			 * it was -- and flipping the stack moves it to the line that took the top.
			 */
			const StackedLine top = topStackedLine(section, section.text, subtitle, style, subtitleStyle);
			const qreal textAscent = top.text->isEmpty()
							 ? QFontMetricsF(makeFont(*top.style)).ascent()
							 : firstBaseline(*top.text, *top.style, row.textWidth);
			const qreal baseline = textTop + textAscent;
			const qreal bridgeTop = baseline - bridge.ascent(section);

			/*
			 * The leader's own panel. Measured first for the same reason a line of text is:
			 * how tall a bridge draws depends on what it is made of.
			 */
			if (panels.wants(BackgroundSlot::Bridge)) {
				const int measured = paintBridge(nullptr, bridge, section, bridgeStyle, bridges,
								 row.bridgeX, bridgeTop, row.bridgeWidth);
				if (measured > 0) {
					panels.paint(BackgroundSlot::Bridge,
						     QRectF(row.bridgeX, bridgeTop, row.bridgeWidth, measured));
				}
			}

			const int bridgeHeight = paintBridge(painter, bridge, section, bridgeStyle, bridges,
							     row.bridgeX, bridgeTop, row.bridgeWidth);
			record(LayoutBox::Kind::Bridge, QRectF(row.bridgeX, bridgeTop, row.bridgeWidth, bridgeHeight));
		}

		y += rowHeight;
		break;
	}

	case SectionType::Bridged: {
		const TextStyle &rightStyle = document.effectiveSecondaryStyle(section);
		/*
		 * The two subtitles, and the empty string that stands in for them when the section
		 * does not draw any. Standing one in rather than testing the flag at each use is what
		 * makes a row without subtitles go through the very same code as one with them: an
		 * empty line takes no height and no gap, so the pair collapses to exactly the single
		 * line a bridged row has always been, measured and placed identically.
		 */
		const TextStyle &leftSubtitleStyle = document.effectiveRowSubtitleStyle(section);
		const TextStyle &rightSubtitleStyle = document.effectiveRowSecondarySubtitleStyle(section);
		const QString noSubtitle;
		/*
		 * The bridge's own ink over the row's own font. Everything below measures from the
		 * fields the merge leaves alone -- the string is set in the row's face at the row's
		 * size -- so a leader given a color of its own reserves exactly the width it did.
		 */
		const TextStyle bridgeStyle = document.effectiveBridgeStyle(section);
		const qreal naturalBridge = naturalBridgeWidth(section, bridgeStyle, bridges);

		for (int index = 0; index < section.entries.size(); ++index) {
			const Entry &entry = section.entries.at(index);
			const BridgedSide left{&entry.text, section.rowSubtitles ? &entry.subtitle : &noSubtitle,
					       &style, &leftSubtitleStyle};
			const BridgedSide right{&entry.secondaryText,
						section.rowSubtitles ? &entry.secondarySubtitle : &noSubtitle,
						&rightStyle, &rightSubtitleStyle};

			const BridgedRow row = placeBridgedRow(
				section, left, right, indentedX(section, entry, contentX), contentWidth, naturalBridge);
			const PreparedBridge bridge = prepareBridge(section, bridgeStyle, bridges, row.bridgeWidth);

			/*
			 * The three parts share a baseline rather than a top edge, which is what
			 * keeps a leader running through the middle of the text when the two
			 * sides are set at different sizes. It is anchored on whichever part
			 * reaches lowest, so nothing climbs above the row into the one before it.
			 *
			 * A side carrying a subtitle is anchored on the line that ends up on *top* of
			 * its stack -- the same rule a bridged logo row follows, and for the same reason:
			 * adding a subtitle under a row should leave the leader exactly where it was
			 * rather than dragging it down to the middle of a two-line block.
			 */
			const StackedLine leftTopLine =
				topStackedLine(section, *left.text, *left.subtitle, *left.style, *left.subtitleStyle);
			const StackedLine rightTopLine = topStackedLine(section, *right.text, *right.subtitle,
									*right.style, *right.subtitleStyle);

			const qreal leftAscent = firstBaseline(*leftTopLine.text, *leftTopLine.style, row.leftWidth);
			const qreal rightAscent =
				firstBaseline(*rightTopLine.text, *rightTopLine.style, row.rightWidth);
			const qreal bridgeAscent = bridge.ascent(section);
			const qreal baseline = std::max({leftAscent, rightAscent, bridgeAscent});

			const qreal leftTop = y + baseline - leftAscent;
			const qreal rightTop = y + baseline - rightAscent;
			const qreal bridgeTop = y + baseline - bridgeAscent;

			/*
			 * How tall the row comes to, given what its three parts came to. Written once
			 * because the row's own panel needs the answer *before* anything is drawn, and a
			 * second copy of it would be a panel that fits the row until one of the three
			 * grows.
			 */
			const auto rowExtent = [&](int leftHeight, int rightHeight, int bridgeHeight) {
				int rowHeight = 1;
				const auto extend = [&rowHeight, y](qreal partTop, int height) {
					/* An empty part has no height and must not push the row down. */
					if (height > 0)
						rowHeight = std::max(rowHeight, qCeil(partTop - y) + height);
				};

				extend(leftTop, leftHeight);
				extend(rightTop, rightHeight);
				extend(bridgeTop, bridgeHeight);
				return rowHeight;
			};

			if (cull.active) {
				const int known = ledger.height(index);
				const int measured =
					known >= 0
						? known
						: rowExtent(layoutTitleSubtitle(nullptr, section, *left.style,
										*left.subtitleStyle, *left.text,
										*left.subtitle, row.leftX, leftTop,
										row.leftWidth, kIgnoreBoxes),
							    layoutTitleSubtitle(nullptr, section, *right.style,
										*right.subtitleStyle, *right.text,
										*right.subtitle, row.rightX, rightTop,
										row.rightWidth, kIgnoreBoxes),
							    paintBridge(nullptr, bridge, section, bridgeStyle, bridges,
									row.bridgeX, bridgeTop, row.bridgeWidth));
				if (!cull.reaches(y, measured)) {
					y += measured + section.entryGap;
					continue;
				}
			}

			/*
			 * The row's panel spans the section's full width rather than hugging the two
			 * texts: what a striped list is striping is the row, and a band that stopped at
			 * the ink would leave a ragged edge down the middle of the leader.
			 */
			const BackgroundSlot entrySlot = panels.entrySlot(index);
			if (panels.wants(entrySlot)) {
				const int measured = rowExtent(
					layoutTitleSubtitle(nullptr, section, *left.style, *left.subtitleStyle,
							    *left.text, *left.subtitle, row.leftX, leftTop,
							    row.leftWidth, kIgnoreBoxes),
					layoutTitleSubtitle(nullptr, section, *right.style, *right.subtitleStyle,
							    *right.text, *right.subtitle, row.rightX, rightTop,
							    row.rightWidth, kIgnoreBoxes),
					paintBridge(nullptr, bridge, section, bridgeStyle, bridges, row.bridgeX,
						    bridgeTop, row.bridgeWidth));

				panels.paint(entrySlot,
					     QRectF(indentedX(section, entry, contentX), y, contentWidth, measured));
			}

			if (panels.wants(BackgroundSlot::Bridge)) {
				const int measured = paintBridge(nullptr, bridge, section, bridgeStyle, bridges,
								 row.bridgeX, bridgeTop, row.bridgeWidth);
				if (measured > 0) {
					panels.paint(BackgroundSlot::Bridge,
						     QRectF(row.bridgeX, bridgeTop, row.bridgeWidth, measured));
				}
			}

			/*
			 * Here the two text slots are the row's two *columns*, not the two lines of one
			 * of them -- which is exactly how the two styles map, `style` being the left side
			 * and `secondaryStyle` the right. So each side's panel goes behind that side's
			 * whole block, subtitle and all, and the pair helper is handed no panels of its
			 * own: it would otherwise paint the Title slot behind the left column's top line
			 * and again behind the right column's, which is one slot claiming two places.
			 */
			const auto panelBehindSide = [&](BackgroundSlot slot, const BridgedSide &side, qreal sideX,
							 qreal sideTop, qreal sideWidth) {
				if (!panels.wants(slot))
					return;

				const int measured = layoutTitleSubtitle(nullptr, section, *side.style,
									 *side.subtitleStyle, *side.text,
									 *side.subtitle, sideX, sideTop, sideWidth,
									 kIgnoreBoxes);
				if (measured > 0)
					panels.paint(slot, QRectF(sideX, sideTop, sideWidth, measured));
			};

			panelBehindSide(BackgroundSlot::Title, left, row.leftX, leftTop, row.leftWidth);
			panelBehindSide(BackgroundSlot::Subtitle, right, row.rightX, rightTop, row.rightWidth);

			/*
			 * Both sides go through the pair helper whether or not they carry a subtitle,
			 * which is what records their text boxes as well as drawing them.
			 */
			const int leftHeight = layoutTitleSubtitle(painter, section, *left.style, *left.subtitleStyle,
								   *left.text, *left.subtitle, row.leftX, leftTop,
								   row.leftWidth, record);
			const int rightHeight = layoutTitleSubtitle(painter, section, *right.style,
								    *right.subtitleStyle, *right.text, *right.subtitle,
								    row.rightX, rightTop, row.rightWidth, record);
			const int bridgeHeight = paintBridge(painter, bridge, section, bridgeStyle, bridges,
							     row.bridgeX, bridgeTop, row.bridgeWidth);

			record(LayoutBox::Kind::Bridge, QRectF(row.bridgeX, bridgeTop, row.bridgeWidth, bridgeHeight));

			const int rowHeight = rowExtent(leftHeight, rightHeight, bridgeHeight);
			ledger.note(rowHeight);
			y += rowHeight + section.entryGap;
		}

		if (!section.entries.isEmpty())
			y -= section.entryGap;
		break;
	}

	case SectionType::TextList: {
		for (int index = 0; index < section.entries.size(); ++index) {
			const Entry &entry = section.entries.at(index);
			const qreal x = indentedX(section, entry, contentX);

			if (cull.active) {
				const int known = ledger.height(index);
				const int measured =
					known >= 0 ? known : layoutText(nullptr, entry.text, style, x, y, contentWidth);
				if (!cull.reaches(y, measured)) {
					y += measured + section.entryGap;
					continue;
				}
			}

			const BackgroundSlot entrySlot = panels.entrySlot(index);
			if (panels.wants(entrySlot)) {
				const int measured = layoutText(nullptr, entry.text, style, x, y, contentWidth);
				if (measured > 0)
					panels.paint(entrySlot, QRectF(x, y, contentWidth, measured));
			}

			const int height = layoutText(painter, entry.text, style, x, y, contentWidth);
			record(LayoutBox::Kind::Text, QRectF(x, y, contentWidth, height));
			ledger.note(height);
			y += height;
			y += section.entryGap;
		}
		if (!section.entries.isEmpty())
			y -= section.entryGap;
		break;
	}

	case SectionType::TitleSubtitleList: {
		const TextStyle &subtitleStyle = document.effectiveSecondaryStyle(section);

		for (int index = 0; index < section.entries.size(); ++index) {
			const Entry &entry = section.entries.at(index);
			const qreal x = indentedX(section, entry, contentX);

			if (cull.active) {
				const int known = ledger.height(index);
				const int measured = known >= 0 ? known
								: layoutTitleSubtitle(nullptr, section, style,
										      subtitleStyle, entry.text,
										      entry.secondaryText, x, y,
										      contentWidth, kIgnoreBoxes);
				if (!cull.reaches(y, measured)) {
					y += measured + section.entryGap;
					continue;
				}
			}

			/*
			 * The entry's panel goes behind the whole pair; the Title and Subtitle panels go
			 * behind its two lines, which the pair helper puts down as it places each of them.
			 */
			const BackgroundSlot entrySlot = panels.entrySlot(index);
			if (panels.wants(entrySlot)) {
				const int measured = layoutTitleSubtitle(nullptr, section, style, subtitleStyle,
									 entry.text, entry.secondaryText, x, y,
									 contentWidth, kIgnoreBoxes);
				if (measured > 0)
					panels.paint(entrySlot, QRectF(x, y, contentWidth, measured));
			}

			const int height = layoutTitleSubtitle(painter, section, style, subtitleStyle, entry.text,
							       entry.secondaryText, x, y, contentWidth, record,
							       &panels);
			ledger.note(height);
			y += height;
			y += section.entryGap;
		}
		if (!section.entries.isEmpty())
			y -= section.entryGap;
		break;
	}

	case SectionType::LogoList: {
		for (int index = 0; index < section.entries.size(); ++index) {
			const Entry &entry = section.entries.at(index);
			const LogoArt art = logos.resolve(entry.logo);
			const QSize size = logoDrawSize(art.poster, entry.logo, contentWidth);
			const int x = qRound(indentedX(section, entry, contentX) +
					     alignOffset(style.align, contentWidth, size.width()));
			const QRect box(QPoint(x, y), size);

			if (!cull.reaches(y, size.height())) {
				y += size.height() + section.entryGap;
				continue;
			}

			/*
			 * Two panels that mean two different things: the entry's runs the width of the
			 * list, so a striped run of sponsors reads as rows, while the logo's hugs the
			 * artwork, which is the card behind one mark.
			 */
			panels.paint(panels.entrySlot(index),
				     QRectF(indentedX(section, entry, contentX), y, contentWidth, size.height()));
			panels.paint(BackgroundSlot::Logo, QRectF(box));

			paintLogo(painter, art, box, style, entry.logo.playback);
			recordLogo(art, entry.logo, box, style);
			y += size.height() + section.entryGap;
		}
		if (!section.entries.isEmpty())
			y -= section.entryGap;
		break;
	}

	case SectionType::Paragraph: {
		/*
		 * Each paragraph is its own run, held `paragraphGap` from the next, and each takes the
		 * Title panel on its own -- a card behind each paragraph rather than one behind the block,
		 * which is what the Section panel is for.
		 */
		const QStringList paragraphs = paragraphsOf(section.text);
		for (int index = 0; index < paragraphs.size(); ++index) {
			const QString &paragraph = paragraphs.at(index);

			if (panels.wants(BackgroundSlot::Title)) {
				const int measured = layoutParagraph(nullptr, paragraph, style, section.justifyText,
								     contentX, y, contentWidth);
				if (measured > 0)
					panels.paint(BackgroundSlot::Title,
						     QRectF(contentX, y, contentWidth, measured));
			}

			const int height = layoutParagraph(painter, paragraph, style, section.justifyText, contentX, y,
							   contentWidth);
			record(LayoutBox::Kind::Text, QRectF(contentX, y, contentWidth, height));
			y += height;
			if (index + 1 < paragraphs.size())
				y += section.paragraphGap;
		}
		break;
	}

	case SectionType::QrCode: {
		/*
		 * The code is placed by the caption's alignment so the two line up whichever way the
		 * section is set, and is never wider than the column: a code too big for its section is
		 * drawn smaller rather than off the edge, since a cut-off code is not a code at all.
		 */
		const QrDesign &design = section.qrDesign;
		const QrMatrix matrix = encodeQr(section.qrText, effectiveQrLevel(section));
		const int maxSize = std::max(1, std::min(section.qrSize, contentWidth));
		const int side = qrPlateSize(matrix, maxSize, section.qrQuietZone);
		const int codeX = contentX + qRound(alignOffset(style.align, contentWidth, side));
		const QrPlacement code = placeQr(matrix, maxSize, section.qrQuietZone, codeX, y, design);

		panels.paint(BackgroundSlot::Logo, QRectF(code.plate));

		if (painter) {
			painter->save();
			painter->setRenderHint(QPainter::Antialiasing);
			if (matrix.isEmpty()) {
				/* Nothing to encode yet: the same dashed slot a logo with no file draws. */
				QPen pen(QColor(160, 160, 160, 180));
				pen.setStyle(Qt::DashLine);
				pen.setWidth(2);
				painter->setPen(pen);
				painter->setBrush(Qt::NoBrush);
				painter->drawRect(code.plate.adjusted(1, 1, -1, -1));
			} else {
				painter->setPen(Qt::NoPen);
				if (section.qrBackground.alpha() > 0) {
					const qreal radius = std::clamp(design.plateRadius, 0.0, side / 2.0);
					painter->setBrush(section.qrBackground);
					painter->drawRoundedRect(QRectF(code.plate), radius, radius);
				}

				/*
				 * One brush for the whole code, so a gradient sweeps across it as one picture
				 * rather than restarting in every square.
				 */
				const QBrush ink = design.fill == TextFill::Solid
							   ? QBrush(section.qrForeground)
							   : gradientBrush(design.gradient,
									   design.fill == TextFill::RadialGradient,
									   QRectF(code.code));
				painter->fillPath(code.ink, ink);
				painter->fillPath(code.eyeFrames,
						  design.eyeColors ? QBrush(design.eyeFrameColor) : ink);
				painter->fillPath(code.eyePupils,
						  design.eyeColors ? QBrush(design.eyePupilColor) : ink);
			}
			painter->restore();
		}

		record(LayoutBox::Kind::Logo, QRectF(code.plate));

		/*
		 * The logo in the middle, fitted to its square and centered in it. Drawn without the
		 * caption's shadow: it sits inside the code, not on the roll.
		 */
		if (!code.logo.isNull()) {
			LogoRef ref = design.logo;
			ref.maxHeight = code.logo.height();
			const LogoArt art = logos.resolve(ref);
			const QSize size = logoDrawSize(art.poster, ref, code.logo.width());
			const QRect box(code.logo.left() + (code.logo.width() - size.width()) / 2,
					code.logo.top() + (code.logo.height() - size.height()) / 2, size.width(),
					size.height());
			const TextStyle plain;
			paintLogo(painter, art, box, plain, ref.playback);
			recordLogo(art, ref, box, plain);
		}

		y += code.plate.height();

		if (!section.text.isEmpty()) {
			y += section.logoGap;
			if (panels.wants(BackgroundSlot::Title)) {
				const int measured =
					layoutText(nullptr, section.text, style, contentX, y, contentWidth);
				if (measured > 0)
					panels.paint(BackgroundSlot::Title,
						     QRectF(contentX, y, contentWidth, measured));
			}
			const int height = layoutText(painter, section.text, style, contentX, y, contentWidth);
			record(LayoutBox::Kind::Text, QRectF(contentX, y, contentWidth, height));
			y += height;
		}
		break;
	}

	case SectionType::StackedList:
	case SectionType::MultiStackedList:
	case SectionType::CardList:
	case SectionType::MultiCardList:
	case SectionType::IconList:
	case SectionType::MultiIconList: {
		/*
		 * The three newer kinds of list share one grid, single-column and multi alike: a list in one
		 * column is a grid of one column, and walking it the same way is what keeps the two shapes of
		 * each kind drawing the same cell. What differs is only what goes in a cell.
		 */
		const int count = section.entries.size();
		if (count == 0)
			break;

		const bool stacks = sectionStacksLines(section.type);
		const bool cards = sectionUsesCards(section.type);
		const int columns = sectionUsesColumns(section.type) ? std::max(1, section.columns) : 1;
		const int gap = columns > 1 ? section.columnGap : 0;
		const int columnWidth = std::max(1, (contentWidth - (columns - 1) * gap) / columns);
		const int rows = (count + columns - 1) / columns;

		const TextStyle &secondStyle = document.effectiveSecondaryStyle(section);
		const TextStyle &thirdStyle = document.effectiveRowSubtitleStyle(section);
		const TextStyle &fourthStyle = document.effectiveRowSecondarySubtitleStyle(section);

		/*
		 * An icon stands on the capitals of the line it leads: sized from their height and centered
		 * on them, so a mark beside a name reads as part of the line rather than hanging off it.
		 */
		const QFontMetricsF iconMetrics(makeFont(style));
		const qreal capHeight = iconMetrics.capHeight() > 0.0 ? iconMetrics.capHeight()
								      : iconMetrics.ascent() * 0.7;
		const int iconHeight = std::max(1, qRound(capHeight * section.iconScale));

		const auto indexAt = [&](int row, int column) {
			return gridIndex(section, row, column, rows, columns, count);
		};
		const auto cellX = [&](const Entry &entry, int column) {
			return qRound(indentedX(section, entry, contentX + column * (columnWidth + gap)));
		};
		/* The icon an entry's logo is drawn as: the same file, at the height the text asks for. */
		const auto iconRef = [&](const Entry &entry) {
			LogoRef ref = entry.logo;
			ref.maxHeight = iconHeight;
			return ref;
		};

		/*
		 * How tall the pictures in a row of cards are allowed to be: the tallest of them. Each
		 * picture sits on the bottom of that band, so every caption across the row starts on the
		 * same line however differently shaped the pictures above them are.
		 */
		const auto rowBand = [&](int row) {
			if (!cards)
				return 0;
			int band = 0;
			for (int column = 0; column < columns; ++column) {
				const int index = indexAt(row, column);
				if (index >= count)
					continue;
				const Entry &entry = section.entries.at(index);
				const LogoArt art = logos.resolve(entry.logo);
				band = std::max(band, logoDrawSize(art.poster, entry.logo, columnWidth).height());
			}
			return band;
		};

		/*
		 * One cell: laid out, and drawn when `draw` is set. A measuring call reports nothing and
		 * paints no panel, so asking a cell's height ahead of drawing it changes nothing on screen.
		 */
		const auto layoutCell = [&](const Entry &entry, int x, int top, int band, bool draw) -> int {
			QPainter *target = draw ? painter : nullptr;
			const SectionPanels *cellPanels = draw ? &panels : nullptr;

			if (stacks) {
				/*
				 * Up to four lines, each in its own style, `subtitleGap` apart. A blank line takes
				 * no room and no gap, so a cue with no courtesy line is three lines tall and an
				 * entry with only a first line is a heading inside the list.
				 */
				const QString *texts[kStackLines] = {&entry.text, &entry.secondaryText, &entry.subtitle,
								     &entry.secondarySubtitle};
				const TextStyle *styles[kStackLines] = {&style, &secondStyle, &thirdStyle,
									&fourthStyle};

				qreal cursor = top;
				bool any = false;
				for (int line = 0; line < kStackLines; ++line) {
					const QString &text = *texts[line];
					if (text.isEmpty())
						continue;

					if (any)
						cursor += section.subtitleGap;

					const BackgroundSlot slot = line == 0 ? BackgroundSlot::Title
									      : BackgroundSlot::Subtitle;
					if (cellPanels && cellPanels->wants(slot)) {
						const int measured = layoutText(nullptr, text, *styles[line], x, cursor,
										columnWidth);
						if (measured > 0)
							cellPanels->paint(slot,
									  QRectF(x, cursor, columnWidth, measured));
					}

					const int height =
						layoutText(target, text, *styles[line], x, cursor, columnWidth);
					if (draw)
						record(LayoutBox::Kind::Text, QRectF(x, cursor, columnWidth, height));
					cursor += height;
					any = true;
				}
				return qCeil(cursor - top);
			}

			if (cards) {
				const LogoArt art = logos.resolve(entry.logo);
				const QSize size = logoDrawSize(art.poster, entry.logo, columnWidth);
				const int logoX = x + qRound(alignOffset(style.align, columnWidth, size.width()));
				const QRect box(QPoint(logoX, top + band - size.height()), size);

				if (draw) {
					panels.paint(BackgroundSlot::Logo, QRectF(box));
					paintLogo(painter, art, box, style, entry.logo.playback);
					recordLogo(art, entry.logo, box, style);
				}

				/* The pair under the picture, through the same stack a title/subtitle list uses. */
				const bool hasText = !entry.text.isEmpty() || !entry.secondaryText.isEmpty();
				if (!hasText)
					return band;

				const int textTop = top + band + (band > 0 ? section.logoGap : 0);
				const int textHeight = draw ? layoutTitleSubtitle(painter, section, style, secondStyle,
										  entry.text, entry.secondaryText, x,
										  textTop, columnWidth, record, &panels)
							    : layoutTitleSubtitle(nullptr, section, style, secondStyle,
										  entry.text, entry.secondaryText, x,
										  textTop, columnWidth, kIgnoreBoxes);
				return textTop - top + textHeight;
			}

			/* An icon list's cell: the mark and the line, measured together and aligned as one. */
			const bool hasIcon = !entry.logo.isEmpty();
			const LogoRef ref = iconRef(entry);
			const LogoArt art = hasIcon ? logos.resolve(ref) : LogoArt();
			const QSize iconSize = hasIcon ? logoDrawSize(art.poster, ref, std::max(1, columnWidth / 2))
						       : QSize();
			const int spacing = hasIcon && !entry.text.isEmpty() ? section.logoGap : 0;

			const qreal textRoom = std::max(1.0, qreal(columnWidth - iconSize.width() - spacing));
			const qreal textWidth = std::min(textRoom, naturalTextWidth(entry.text, style));
			const qreal groupWidth = iconSize.width() + spacing + textWidth;
			const qreal groupX = x + alignOffset(style.align, columnWidth, groupWidth);

			const bool iconLeft = section.logoSide == LogoSide::Left;
			const qreal iconX = iconLeft ? groupX : groupX + textWidth + spacing;
			const qreal textX = iconLeft ? groupX + iconSize.width() + spacing : groupX;

			/* The middle of the capitals on the first line, which is where the icon is centered. */
			const qreal ascent = entry.text.isEmpty() ? iconMetrics.ascent()
								  : firstBaseline(entry.text, style, textWidth);
			const qreal iconCenter = ascent - capHeight / 2.0;
			const qreal iconTop = iconCenter - iconSize.height() / 2.0;
			/* An icon taller than the line pushes the line down rather than poking above the row. */
			const qreal shift = std::max(0.0, -iconTop);

			int textHeight = 0;
			if (!entry.text.isEmpty()) {
				textHeight = layoutText(target, entry.text, style, textX, top + shift, textWidth);
				if (draw)
					record(LayoutBox::Kind::Text,
					       QRectF(textX, top + shift, textWidth, textHeight));
			}

			int height = qCeil(shift) + textHeight;
			if (hasIcon) {
				const QRect box(QPoint(qRound(iconX), top + qRound(iconTop + shift)), iconSize);
				if (draw) {
					panels.paint(BackgroundSlot::Logo, QRectF(box));
					paintLogo(painter, art, box, style, ref.playback);
					recordLogo(art, ref, box, style);
				}
				height = std::max(height, box.bottom() + 1 - top);
			}
			return height;
		};

		const auto measureRow = [&](int row, int top) {
			const int band = rowBand(row);
			int measured = 0;
			for (int column = 0; column < columns; ++column) {
				const int index = indexAt(row, column);
				if (index >= count)
					continue;
				const Entry &entry = section.entries.at(index);
				measured =
					std::max(measured, layoutCell(entry, cellX(entry, column), top, band, false));
			}
			return measured;
		};

		for (int row = 0; row < rows; ++row) {
			if (cull.active) {
				int measured = ledger.height(row);
				if (measured < 0)
					measured = measureRow(row, y);
				if (!cull.reaches(y, measured)) {
					y += measured + section.entryGap;
					continue;
				}
			}

			/* A cell's panel is the height of its row, as in every other grid; see the Multi-Lists below. */
			bool rowPaneled = false;
			for (int column = 0; column < columns && !rowPaneled; ++column) {
				const int index = indexAt(row, column);
				if (index < count && panels.wants(panels.entrySlot(index)))
					rowPaneled = true;
			}
			if (rowPaneled) {
				const int measured = measureRow(row, y);
				for (int column = 0; column < columns; ++column) {
					const int index = indexAt(row, column);
					if (index >= count)
						continue;
					const Entry &entry = section.entries.at(index);
					const qreal panelX = columns > 1 ? cellX(entry, column)
									 : indentedX(section, entry, contentX);
					panels.paint(panels.entrySlot(index),
						     QRectF(panelX, y, columns > 1 ? columnWidth : contentWidth,
							    measured));
				}
			}

			const int band = rowBand(row);
			int rowHeight = 0;
			for (int column = 0; column < columns; ++column) {
				const int index = indexAt(row, column);
				if (index >= count)
					continue;
				const Entry &entry = section.entries.at(index);
				rowHeight = std::max(rowHeight, layoutCell(entry, cellX(entry, column), y, band, true));
			}

			ledger.note(rowHeight);
			y += rowHeight + section.entryGap;
		}

		y -= section.entryGap;
		break;
	}

	case SectionType::MultiTextList:
	case SectionType::MultiTitleSubtitleList:
	case SectionType::MultiLogoList: {
		const int columns = std::max(1, section.columns);
		const int count = section.entries.size();
		if (count == 0)
			break;

		const int columnWidth = std::max(1, (contentWidth - (columns - 1) * section.columnGap) / columns);
		const int rows = (count + columns - 1) / columns;
		const bool logoMode = section.type == SectionType::MultiLogoList;
		const bool subtitleMode = sectionUsesSubtitles(section.type);
		const TextStyle &subtitleStyle = document.effectiveSecondaryStyle(section);

		/*
		 * Across-fill walks the row before wrapping; the default down-fill completes each column
		 * before moving right, which is what reads naturally in a long alphabetized list.
		 */
		const auto indexAt = [&](int row, int column) {
			return gridIndex(section, row, column, rows, columns, count);
		};

		const auto cellX = [&](const Entry &entry, int column) {
			return qRound(indentedX(section, entry, contentX + column * (columnWidth + section.columnGap)));
		};

		/* What one cell comes to, drawing nothing. Only a paneled row ever asks. */
		const auto measureCell = [&](const Entry &entry, int x, int top) {
			if (logoMode) {
				const LogoArt art = logos.resolve(entry.logo);
				return logoDrawSize(art.poster, entry.logo, columnWidth).height();
			}
			if (subtitleMode) {
				return layoutTitleSubtitle(nullptr, section, style, subtitleStyle, entry.text,
							   entry.secondaryText, x, top, columnWidth, kIgnoreBoxes);
			}
			return layoutText(nullptr, entry.text, style, x, top, columnWidth);
		};

		for (int row = 0; row < rows; ++row) {
			int rowHeight = 0;

			if (cull.active) {
				int measured = ledger.height(row);
				if (measured < 0) {
					measured = 0;
					for (int column = 0; column < columns; ++column) {
						const int index = indexAt(row, column);
						if (index < count) {
							const Entry &entry = section.entries.at(index);
							measured = std::max(
								measured, measureCell(entry, cellX(entry, column), y));
						}
					}
				}
				if (!cull.reaches(y, measured)) {
					y += measured + section.entryGap;
					continue;
				}
			}

			/*
			 * A cell's panel is the height of its *row* rather than of its own content, so the
			 * cards across a row line up instead of stepping with whichever name happened to
			 * wrap. That means the row has to be measured before any of it is drawn -- but only
			 * when something in it will actually paint, which is what keeps an unpaneled grid
			 * laying its text out exactly once.
			 */
			bool rowPaneled = false;
			for (int column = 0; column < columns && !rowPaneled; ++column) {
				const int index = indexAt(row, column);
				if (index < count && panels.wants(panels.entrySlot(index)))
					rowPaneled = true;
			}

			if (rowPaneled) {
				int measured = 0;
				for (int column = 0; column < columns; ++column) {
					const int index = indexAt(row, column);
					if (index >= count)
						continue;

					const Entry &entry = section.entries.at(index);
					measured = std::max(measured, measureCell(entry, cellX(entry, column), y));
				}

				for (int column = 0; column < columns; ++column) {
					const int index = indexAt(row, column);
					if (index >= count)
						continue;

					const Entry &entry = section.entries.at(index);
					panels.paint(panels.entrySlot(index),
						     QRectF(cellX(entry, column), y, columnWidth, measured));
				}
			}

			for (int column = 0; column < columns; ++column) {
				const int index = indexAt(row, column);
				if (index >= count)
					continue;

				const Entry &entry = section.entries.at(index);
				const int x = cellX(entry, column);

				if (logoMode) {
					const LogoArt art = logos.resolve(entry.logo);
					const QSize size = logoDrawSize(art.poster, entry.logo, columnWidth);
					const int logoX =
						x + qRound(alignOffset(style.align, columnWidth, size.width()));
					const QRect box(QPoint(logoX, y), size);
					panels.paint(BackgroundSlot::Logo, QRectF(box));
					paintLogo(painter, art, box, style, entry.logo.playback);
					recordLogo(art, entry.logo, box, style);
					rowHeight = std::max(rowHeight, size.height());
				} else if (subtitleMode) {
					/*
					 * A row is as tall as the tallest pair in it, so a wrapped title
					 * in one column pushes the next row down rather than overlapping
					 * the entry beneath it.
					 */
					const int height = layoutTitleSubtitle(painter, section, style, subtitleStyle,
									       entry.text, entry.secondaryText, x, y,
									       columnWidth, record, &panels);
					rowHeight = std::max(rowHeight, height);
				} else {
					const int height = layoutText(painter, entry.text, style, x, y, columnWidth);
					record(LayoutBox::Kind::Text, QRectF(x, y, columnWidth, height));
					rowHeight = std::max(rowHeight, height);
				}
			}

			ledger.note(rowHeight);
			y += rowHeight + section.entryGap;
		}

		y -= section.entryGap;
		break;
	}
	}

	/* A section never collapses below its own padding, even with nothing in it. */
	y = std::max(y, contentTop);

	const int height = (y - top) + section.paddingBottom;

	/*
	 * Recorded last, because both are only known once the content has been laid out: the box
	 * spans the padding as well as the content, the content area only what sits between the
	 * margins and inside the padding. The difference between the two is what a section's
	 * spacing settings actually bought.
	 */
	record(LayoutBox::Kind::Section, QRectF(boxX, top, boxWidth, height));
	record(LayoutBox::Kind::Content, QRectF(contentX, contentTop, contentWidth, y - contentTop));

	return height;
}

struct PlacedSection {
	const Section *section;
	int index;
	int top;
	int height;
	/* Its list's row heights, as this pass measured them; see RowLedger. */
	QVector<int> rows;
};

/*
 * Lays the document's sections out one under the next, measuring each once.
 *
 * `cancelled`, when given, is asked between sections; when it says so the layout stops where it is
 * and `*abandoned` is set, so a roll that has been edited again does not finish laying out an edit
 * nobody will see.
 */
QVector<PlacedSection> placeSections(const Document &document, const LogoSource &logos, BridgeArtCache *bridges,
				     DividerArtCache *dividers, int *totalHeight, LayoutBoxes *boxes = nullptr,
				     QVector<AnimatedLogoPlacement> *animated = nullptr,
				     QVector<StickyBlockPlacement> *sticky = nullptr,
				     const std::function<bool()> *cancelled = nullptr, bool *abandoned = nullptr,
				     QVector<ActionCuePlacement> *cues = nullptr, bool *truncated = nullptr)
{
	QVector<PlacedSection> placed;
	placed.reserve(document.sections.size());

	BoxCollector collector{boxes, -1};
	AnimatedCollector animatedCollector{animated, -1};
	StickyCollector stickyCollector{sticky, -1, -1};
	CueCollector cueCollector{cues, -1};

	int y = document.leadIn;
	for (int index = 0; index < document.sections.size(); ++index) {
		if (cancelled && *cancelled && (*cancelled)()) {
			if (abandoned)
				*abandoned = true;
			break;
		}

		const Section &section = document.sections.at(index);
		if (!section.visible)
			continue;

		collector.section = index;
		animatedCollector.section = index;
		stickyCollector.section = index;
		cueCollector.section = index;
		QVector<int> rows;
		const int height = layoutSection(nullptr, section, document, logos, bridges, dividers, y,
						 boxes ? &collector : nullptr, animated ? &animatedCollector : nullptr,
						 sticky ? &stickyCollector : nullptr, RowLedger{&rows, nullptr},
						 cues ? &cueCollector : nullptr);
		placed.append(PlacedSection{&section, index, y, height, std::move(rows)});
		y += height;

		if (y > kMaxStripHeight) {
			obs_log(LOG_WARNING, "credit strip exceeded %d px; remaining sections were dropped",
				kMaxStripHeight);
			if (truncated)
				*truncated = true;
			break;
		}
	}

	*totalHeight = y + document.leadOut;
	return placed;
}

/*
 * Draws a sticky block's picture: its panel, and then its children over it.
 *
 * In strip space, with the slot at `slotTop`, so the children are laid out exactly where the roll's
 * layout put them; the caller moves the painter so the slot lands where the picture wants it.
 *
 * The panel goes down first, under everything the block holds -- keeping the roll running past
 * behind the block from reading through its lettering is a job it can only do from underneath. It is
 * painted into the picture rather than drawn as a quad behind it, because the panel is a shape the
 * rasterizer fills for nothing once, and a quad would be a second effect started in the middle of
 * drawing the roll.
 */
void paintBlockPicture(QPainter *painter, const Section &block, const Document &document, const LogoSource &logos,
		       BridgeArtCache *bridges, DividerArtCache *dividers, int slotTop, int slotHeight,
		       const Frame &frame)
{
	const BackgroundPanel &panel = document.effectiveBackground(block, BackgroundSlot::Section);
	paintBackgroundPanel(painter, panel,
			     QRectF(frame.x, slotTop, frame.width > 0 ? frame.width : document.width, slotHeight),
			     logos.stills);
	layoutChildren(painter, block, document, logos, bridges, dividers, slotTop, nullptr, nullptr, nullptr, nullptr,
		       frame);
}

/*
 * How far past its own box a section's picture is grown, in pixels.
 *
 * What it can paint outside the box on purpose -- shadows, outlines, a panel's outset -- and on top
 * of that some room for what type does by itself: a line set tighter than its font, an italic's
 * overhang, an accent stacked above the ascent. The single shared picture this replaces caught all
 * of that in whichever neighbor was underneath; a section that is a picture of its own has to make
 * the room itself, and too little room is a clipped glyph where too much is a few transparent rows.
 */
int pictureMargin(const Document &document, const Section &section)
{
	/*
	 * Half the type's size covers what a face inks outside its own line at ordinary leading; every
	 * step tighter than that lets each line ink further into the next one's room, by up to the whole
	 * of the difference.
	 */
	double slack = 16.0;
	for (const TextStyle *style :
	     {&document.effectiveStyle(section), &document.effectiveSecondaryStyle(section),
	      &document.effectiveRowSubtitleStyle(section), &document.effectiveRowSecondarySubtitleStyle(section)}) {
		const double tightening = std::max(0.0, 1.0 - style->lineSpacing);
		slack = std::max(slack, style->pixelSize * (0.5 + tightening));
	}

	int margin = qCeil(sectionBleed(document, section)) + qCeil(slack);
	for (const Section &child : section.children)
		margin = std::max(margin, pictureMargin(document, child));
	return margin;
}

/* JSON for anything with a `save(obs_data_t *)`, appended to `out`. */
template<typename T> void appendSaved(QByteArray *out, const T &value)
{
	OBSDataAutoRelease data = obs_data_create();
	value.save(data);
	out->append(obs_data_get_json(data));
	out->append('\n');
}

/*
 * Everything one section's pixels depend on, in one byte string: the section as written, and then
 * every style and panel it draws with as resolved through the presets -- so that editing a preset
 * changes the key of exactly the sections bound to it and no others. A block's children are
 * included with their own resolved styles, since the block's picture is theirs.
 */
void appendSectionFingerprint(QByteArray *out, const Document &document, const Section &section)
{
	/*
	 * A divider's draw-on is left out: it decides how much of the picture the compositor shows, not
	 * what the picture is, so changing it must not send the picture to be drawn again.
	 */
	if (section.divider.reveal != DividerReveal::None || section.divider.revealStart != Divider{}.revealStart ||
	    section.divider.revealLength != Divider{}.revealLength) {
		Section still = section;
		still.divider.reveal = DividerReveal::None;
		still.divider.revealStart = Divider{}.revealStart;
		still.divider.revealLength = Divider{}.revealLength;
		appendSaved(out, still);
	} else {
		appendSaved(out, section);
	}

	appendSaved(out, document.effectiveStyle(section));
	appendSaved(out, document.effectiveSecondaryStyle(section));
	appendSaved(out, document.effectiveRowSubtitleStyle(section));
	appendSaved(out, document.effectiveRowSecondarySubtitleStyle(section));
	appendSaved(out, document.effectiveBridgeStyle(section));

	for (BackgroundSlot slot :
	     {BackgroundSlot::Section, BackgroundSlot::Title, BackgroundSlot::Subtitle, BackgroundSlot::Logo,
	      BackgroundSlot::Entry, BackgroundSlot::EntryAlt, BackgroundSlot::Bridge, BackgroundSlot::Divider})
		appendSaved(out, document.effectiveBackground(section, slot));

	for (const Section &child : section.children)
		appendSectionFingerprint(out, document, child);
}

/*
 * What every picture in the roll depends on besides its own section: the canvas width, the fonts
 * the roll carries and the stand-ins it names, and a version for the renderer itself -- bumped
 * whenever a change to the painting code would make an old picture of the same section wrong.
 */
constexpr int kRasterVersion = 2;

QByteArray documentFingerprint(const Document &document)
{
	QByteArray out;
	out.append(QByteArray::number(kRasterVersion)).append('|');
	out.append(QByteArray::number(document.width)).append('|');
	for (const BundledFont &font : document.bundledFonts)
		out.append(font.family.toUtf8()).append('=').append(font.hash().toLatin1()).append('|');
	for (const FontSubstitution &substitution : document.fontSubstitutions)
		out.append(substitution.from.toUtf8()).append('>').append(substitution.to.toUtf8()).append('|');
	return out;
}

quint64 hashBytes(const QByteArray &bytes)
{
	const QByteArray digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
	quint64 key = 0;
	for (int i = 0; i < 8; ++i)
		key = (key << 8) | static_cast<quint8>(digest.at(i));
	return key;
}

/* SplitMix64's finalizer: spreads a combination of keys over all 64 bits. */
quint64 mix(quint64 value)
{
	value += 0x9e3779b97f4a7c15ULL;
	value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
	value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
	return value ^ (value >> 31);
}

/*
 * Cuts a rasterized chunk down to the pixels that carry anything, and records where they came from
 * in the image's offset.
 *
 * A chunk is the canvas wide, and a credit roll is mostly empty canvas: a centered name is a few
 * hundred pixels of ink in a row nineteen hundred wide. Everything a chunk costs after it is drawn --
 * the memory it is kept in, the bytes uploaded, the texture it occupies -- is paid for its width, so
 * the empty part is cut away here, once, for every consumer.
 *
 * One transparent pixel is kept round what is left wherever there is room for it, so that a texture
 * sampled bilinearly at a fractional position fades out at its edge rather than repeating its last
 * row of ink. A chunk with nothing in it at all comes back as a single transparent pixel.
 */
QImage cropToInk(const QImage &image)
{
	const int width = image.width();
	const int height = image.height();

	int top = -1;
	int bottom = -1;
	int left = width;
	int right = -1;

	/*
	 * Premultiplied, so a transparent pixel is all four channels zero and a row with nothing in it is
	 * a run of zero bytes -- which memcmp answers far faster than a pixel at a time, and most rows of
	 * most chunks are exactly that.
	 */
	const std::vector<uchar> zeros(static_cast<size_t>(width) * 4, 0);

	for (int y = 0; y < height; ++y) {
		const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
		if (std::memcmp(row, zeros.data(), zeros.size()) == 0)
			continue;

		int first = 0;
		while (first < width && row[first] == 0)
			++first;

		int last = width - 1;
		while (last > first && row[last] == 0)
			--last;

		if (top < 0)
			top = y;
		bottom = y;
		left = std::min(left, first);
		right = std::max(right, last);
	}

	if (top < 0) {
		QImage empty(1, 1, QImage::Format_ARGB32_Premultiplied);
		empty.fill(Qt::transparent);
		return empty;
	}

	const QRect ink =
		QRect(QPoint(left, top), QPoint(right, bottom)).adjusted(-1, -1, 1, 1).intersected(image.rect());
	if (ink == image.rect())
		return image;

	QImage cropped = image.copy(ink);
	cropped.setOffset(ink.topLeft());
	return cropped;
}

} // namespace

QBrush textFillBrush(const TextStyle &style, const QRectF &box)
{
	/*
	 * `box` is the block the gradient is mapped over: the laid-out height of the run and
	 * the horizontal extent its lines actually ink. Using the laid-out height rather than
	 * the ink bounds is what keeps a bridged row coherent -- a run of leader dots inks
	 * perhaps four pixels of height, so mapping the sweep onto its ink would cram the whole
	 * gradient into the dots while the text beside them showed only the middle of it.
	 */
	if (style.fill == TextFill::Solid || box.isEmpty())
		return QBrush(style.color);

	/*
	 * The mapping itself lives with the panel painter, which sweeps a gradient over a rectangle
	 * for exactly the same reason this does. One copy means a panel and the heading in front of it
	 * carry the same sweep at the same angle rather than two that agree until one is edited.
	 */
	return gradientBrush(style.gradient, style.fill == TextFill::RadialGradient, box);
}

QImage LogoCache::get(const QString &path, int maxHeight)
{
	if (path.isEmpty())
		return QImage();

	const int height = std::max(1, maxHeight);
	const QString key = QStringLiteral("%1|%2").arg(path).arg(height);

	/* Reported on a cache hit too: what the caller's picture depends on is the file, not the decode. */
	noteFileRead(path);

	const QFileInfo info(path);
	const qint64 fileSize = info.size();
	const qint64 modifiedMs = info.lastModified().toMSecsSinceEpoch();

	const auto it = cache.find(key);
	if (it != cache.end() && it->fileSize == fileSize && it->modifiedMs == modifiedMs) {
		it->lastUsed = generation;
		return it->image;
	}

	QImageReader reader(path);
	reader.setAutoTransform(true);

	const bool icon = path.startsWith(kIconScheme);
	QImage image = icon ? iconImage(path.mid(kIconScheme.size()), height) : reader.read();
	if (icon) {
		/* Drawn at the height asked for, and nothing on disk to have failed to read. */
	} else if (image.isNull()) {
		obs_log(LOG_WARNING, "could not decode logo '%s': %s", path.toUtf8().constData(),
			reader.errorString().toUtf8().constData());
	} else {
		if (image.height() > height)
			image = image.scaledToHeight(height, Qt::SmoothTransformation);
		image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	}

	cache.insert(key, CacheEntry{image, fileSize, modifiedMs, generation});
	return image;
}

void LogoCache::clear()
{
	cache.clear();
}

void LogoCache::endGeneration()
{
	for (auto it = cache.begin(); it != cache.end();) {
		if (it->lastUsed + 1 < generation)
			it = cache.erase(it);
		else
			++it;
	}
	++generation;
}

void LogoCache::invalidate(const QString &path)
{
	const QString prefix = path + QLatin1Char('|');
	for (auto it = cache.begin(); it != cache.end();) {
		if (it.key().startsWith(prefix))
			it = cache.erase(it);
		else
			++it;
	}
}

int RollLayer::chunkCount() const
{
	return pictureHeight <= 0 ? 0 : (pictureHeight + kChunkHeight - 1) / kChunkHeight;
}

int RollLayer::chunkTop(int chunk) const
{
	return chunk * kChunkHeight;
}

int RollLayer::chunkHeight(int chunk) const
{
	return std::clamp(pictureHeight - chunkTop(chunk), 0, kChunkHeight);
}

ChunkRows chunkRows(const RollLayer &layer, int chunk, qreal scale)
{
	const int rollTop = layer.pictureTop + layer.chunkTop(chunk);
	const int rollBottom = rollTop + layer.chunkHeight(chunk);
	const bool last = chunk == layer.chunkCount() - 1;

	/*
	 * Every boundary is rounded down, so the chunk below starts on exactly the row this one stops
	 * on; the picture's own bottom edge is rounded up, so its last fraction of a row is not lost.
	 */
	ChunkRows rows;
	rows.top = qFloor(rollTop * scale);
	const int bottom = last ? qCeil(rollBottom * scale) : qFloor(rollBottom * scale);
	rows.height = std::max(0, bottom - rows.top);
	return rows;
}

quint64 chunkKey(const RollLayer &layer, int chunk, qreal scale)
{
	quint64 scaleBits = 0;
	const double exact = scale;
	std::memcpy(&scaleBits, &exact, sizeof(scaleBits));
	return mix(layer.key ^ mix(static_cast<quint64>(chunk) ^ mix(scaleBits)));
}

TimelineInputs RollLayout::timelineInputs() const
{
	TimelineInputs in;
	if (!document)
		return in;

	in.canvasHeight = std::max(1, document->height);
	in.stripHeight = height;
	in.leadOut = document->leadOut;
	applyPlayback(&in, *document);

	in.spans.reserve(spans.size());
	for (const RollSpan &span : spans)
		in.spans.append(
			TimelineSpan{static_cast<double>(span.top), static_cast<double>(span.height), span.pageBreak});

	in.blocks.reserve(blocks.size());
	for (const StickyBlockPlacement &placement : blocks) {
		TimelineBlock block;
		block.slotTop = placement.rect.top();
		block.slotHeight = placement.rect.height();
		block.margin = placement.margin;
		block.pinnedTop = placement.pinnedTop(in.canvasHeight);
		block.parent = placement.parent;
		block.entrance = placement.entrance;
		block.fadeIn = placement.fadeIn;
		block.hold = placement.hold;
		block.holdForever = placement.holdForever;
		block.release = placement.release;
		in.blocks.append(block);
	}

	in.logos.reserve(animatedLogos.size());
	for (const AnimatedLogoPlacement &placement : animatedLogos) {
		TimelineLogo logo;
		logo.block = placement.block;
		/* A logo on a card is placed from the card's slot; one in the roll from the strip's top. */
		logo.top = placement.rect.top();
		if (placement.block >= 0 && placement.block < blocks.size())
			logo.top -= blocks.at(placement.block).rect.top();
		logo.startOnEnter = placement.playback.startOnEnter;
		logo.speed = placement.playback.speed;
		in.logos.append(logo);
	}

	in.cues.reserve(cues.size());
	for (const ActionCuePlacement &placement : cues) {
		TimelineCue cue;
		cue.top = placement.top;
		cue.block = placement.block;
		cue.line = placement.line * in.canvasHeight;
		in.cues.append(cue);
	}

	return in;
}

/*
 * The document as it is drawn: in the fonts this machine can give it, with its variables and markup
 * read and its conditions decided. Everything that lays a roll out starts from this, so nothing can
 * draw `{year}` as typed by forgetting to.
 */
static Document documentForDrawing(const Document &input)
{
	Document fonts;
	return documentWithFontsResolved(input, fonts).resolved();
}

int RollRenderer::measure(const Document &input) const
{
	/* Measured against the fonts the roll will really be drawn in; see layout() below. */
	const Document document = documentForDrawing(input);

	/*
	 * The bridge tiles are parsed for the length of the call and dropped again. Unlike a
	 * decoded logo there is nothing here worth holding on to between renders -- a tile is a
	 * few hundred bytes of markup -- and building it fresh is what makes a custom SVG edited
	 * on disk show up in the next rebuild without anything having to watch the file.
	 */
	BridgeArtCache bridges;
	DividerArtCache dividers;

	int total = 0;
	/*
	 * Measured without the animation cache. An animated logo occupies its first frame's box,
	 * which is the box a still of the same artwork occupies, so the height comes out the same --
	 * and a duration shown while the user is still typing is not worth decoding an animation for.
	 */
	placeSections(document, LogoSource{logos, nullptr}, &bridges, &dividers, &total);
	return total - document.leadIn - document.leadOut;
}

RollLayoutPtr RollRenderer::layout(const Document &input, bool boxes, const std::function<bool()> &cancelled,
				   const RollLayout *previous) const
{
	auto layout = std::make_shared<RollLayout>();

	/*
	 * Fonts are resolved here rather than by each caller, so nothing can draw a roll in a font the
	 * document did not ask for by forgetting to. The layout keeps its own copy of the document,
	 * resolved, because everything rasterized from it later has to be drawn from the same one.
	 */
	layout->document = std::make_shared<const Document>(documentForDrawing(input));
	const Document &document = *layout->document;

	layout->width = std::max(1, document.width);
	layout->animated = animations != nullptr;

	BridgeArtCache bridges;
	DividerArtCache dividers;

	int total = 0;
	bool abandoned = false;
	const LogoSource art{logos, animations};
	const QVector<PlacedSection> placed = placeSections(document, art, &bridges, &dividers, &total,
							    boxes ? &layout->boxes : nullptr, &layout->animatedLogos,
							    &layout->blocks, cancelled ? &cancelled : nullptr,
							    &abandoned, &layout->cues, &layout->truncated);
	if (abandoned)
		return nullptr;

	layout->height = std::min(std::max(total, 0), kMaxStripHeight);
	if (layout->height <= 0 || placed.isEmpty()) {
		/* Nothing is drawn over a roll that is not drawn. */
		layout->animatedLogos.clear();
		layout->blocks.clear();
		layout->cues.clear();
		return layout;
	}

	/* What a roll played as pages is cut from: every section's extent, and where the breaks are. */
	for (const PlacedSection &entry : placed) {
		if (entry.section->type == SectionType::PageBreak)
			layout->spans.append(RollSpan{entry.top, 0, true});
		else if (entry.height > 0)
			layout->spans.append(RollSpan{entry.top, entry.height, false});
	}

	const QByteArray context = documentFingerprint(document);
	layout->context = context;

	/*
	 * Whether the previous layout's keys can be trusted at all: the same context, the same choice
	 * about animated logos, and the same presets -- a key covers the styles and panels a section
	 * draws with as resolved through them, and a section that names a preset is equal to itself
	 * whether or not the preset changed underneath it.
	 */
	const bool reusable = previous && previous->document && previous->context == context &&
			      previous->animated == layout->animated &&
			      previous->document->stylePresets == document.stylePresets &&
			      previous->document->backgroundPresets == document.backgroundPresets;

	/*
	 * The key a layer had in the previous layout, when the section is the same section at the same
	 * picture bounds, or 0. Matched in order, with a short look ahead past the cursor so a section
	 * inserted or deleted above does not lose every key below it; the cursor only moves forward, so
	 * the whole walk is linear in the length of the roll.
	 */
	int cursor = 0;
	/* Where a picture starts relative to what it belongs to: a section's top, or a block's slot, already. */
	const auto relativeTop = [](const RollLayer &layer) {
		return layer.kind == RollLayer::Kind::Block ? layer.pictureTop : layer.pictureTop - layer.sectionTop;
	};
	const auto reuse = [&](const Section &section, const RollLayer &layer) -> quint64 {
		if (!reusable)
			return 0;

		constexpr int kLookAhead = 8;
		const QVector<RollLayer> &before = previous->layers;
		for (int i = cursor, seen = 0; i < before.size() && seen < kLookAhead; ++i) {
			const RollLayer &candidate = before.at(i);
			if (candidate.kind != layer.kind)
				continue;
			++seen;

			const bool sameBounds = relativeTop(candidate) == relativeTop(layer) &&
						candidate.pictureHeight == layer.pictureHeight &&
						candidate.width == layer.width;
			const Section &was = candidate.kind == RollLayer::Kind::Block
						     ? *previous->blocks.at(candidate.block).source
						     : previous->document->sections.at(candidate.section);
			if (sameBounds && was == section) {
				cursor = i + 1;
				++layout->reusedKeys;
				return candidate.key;
			}
		}
		return 0;
	};

	const auto keyFor = [&](const Section &section, const RollLayer &layer) {
		QByteArray bytes = context;
		bytes.append(layer.kind == RollLayer::Kind::Block ? "block|" : "section|");
		bytes.append(QByteArray::number(relativeTop(layer))).append('|');
		bytes.append(QByteArray::number(layer.pictureHeight)).append('|');
		bytes.append(layout->animated ? "holes|" : "stills|");
		appendSectionFingerprint(&bytes, document, section);
		return hashBytes(bytes);
	};

	for (const PlacedSection &entry : placed) {
		/*
		 * A block's slot draws nothing into the roll; the block is a layer of its own, below. An
		 * Action section draws nothing anywhere, and a picture of nothing is still a picture to
		 * rasterize, cache and upload.
		 */
		if (entry.section->type == SectionType::StickyBlock || entry.section->type == SectionType::Action ||
		    entry.section->type == SectionType::PageBreak)
			continue;

		const int margin = pictureMargin(document, *entry.section);

		RollLayer layer;
		layer.kind = RollLayer::Kind::Section;
		layer.section = entry.index;
		layer.sectionTop = entry.top;
		layer.width = layout->width;
		/* Grown by the margin, and cut at the ends of the strip, which is as far as the roll goes. */
		layer.pictureTop = std::max(0, entry.top - margin);
		layer.pictureHeight = std::min(layout->height, entry.top + entry.height + margin) - layer.pictureTop;
		if (layer.pictureHeight <= 0)
			continue;

		layer.key = reuse(*entry.section, layer);
		if (!layer.key)
			layer.key = keyFor(*entry.section, layer);
		if (!entry.rows.isEmpty())
			layer.rowHeights = std::make_shared<const QVector<int>>(entry.rows);

		/*
		 * A divider that draws itself on carries its own box, found by laying the section out once
		 * more with nothing painted -- the same call that placed it, so the sweep runs over exactly
		 * the figure that was drawn. Only a top-level divider: one inside a sticky block is part of
		 * the block's picture and arrives with the block.
		 */
		const Divider &figure = entry.section->divider;
		if (entry.section->type == SectionType::SectionDivider && figure.reveal != DividerReveal::None) {
			LayoutBoxes found;
			BoxCollector collector{&found, entry.index};
			layoutSection(nullptr, *entry.section, document, art, &bridges, &dividers, entry.top,
				      &collector);
			for (const LayoutBox &box : found) {
				if (box.kind != LayoutBox::Kind::Divider)
					continue;
				layer.reveal.mode = figure.reveal;
				layer.reveal.left = box.rect.left();
				layer.reveal.right = box.rect.right();
				layer.reveal.bleed = margin;
				layer.reveal.anchor = box.rect.center().y();
				layer.reveal.start = figure.revealStart;
				layer.reveal.length = figure.revealLength;
				break;
			}
		}

		layout->layers.append(layer);
	}

	for (int index = 0; index < layout->blocks.size(); ++index) {
		StickyBlockPlacement &placement = layout->blocks[index];

		RollLayer layer;
		layer.kind = RollLayer::Kind::Block;
		layer.section = placement.section;
		layer.block = index;
		layer.sectionTop = qRound(placement.rect.top());
		layer.width = layout->width;
		layer.pictureTop = -placement.margin;
		layer.pictureHeight = qRound(placement.rect.height()) + placement.margin * 2;
		/* Where the block is laid out across the canvas is part of its picture, unlike a section's. */
		const Section &block = *placement.source;
		const bool framed = placement.frameX != 0 || placement.frameWidth != layout->width;
		layer.key = framed ? 0 : reuse(block, layer);
		if (!layer.key)
			layer.key = mix(keyFor(block, layer) ^
					mix(quint64(placement.frameX) << 32 | quint64(placement.frameWidth)));

		placement.layer = layout->layers.size();
		layout->layers.append(layer);
	}

	return layout;
}

QImage RollRenderer::rasterize(const RollLayout &layout, int layerIndex, int chunk, qreal scale,
			       FileStamps *files) const
{
	if (!layout.document || layerIndex < 0 || layerIndex >= layout.layers.size())
		return QImage();

	const RollLayer &layer = layout.layers.at(layerIndex);
	if (chunk < 0 || chunk >= layer.chunkCount() || scale <= 0.0)
		return QImage();

	const FileDependencyScope scope(files);
	const Document &document = *layout.document;
	const Section &section = document.sections.at(layer.section);

	const ChunkRows rows = chunkRows(layer, chunk, scale);
	QImage image(std::max(1, qCeil(layer.width * scale)), std::max(1, rows.height),
		     QImage::Format_ARGB32_Premultiplied);
	image.fill(Qt::transparent);

	QPainter painter(&image);
	painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
	/* Device rows first, so a chunk lands on exactly the rows chunkRows says, whatever the scale. */
	painter.translate(0, -rows.top);
	/*
	 * Only when there is a scale to apply. Even an identity scale makes the transform a scaling one
	 * as far as the raster engine is concerned, and type is then drawn by a different path than the
	 * plain translation the roll has always been painted under -- differently enough to see.
	 */
	if (scale != 1.0)
		painter.scale(scale, scale);

	BridgeArtCache bridges;
	DividerArtCache dividers;
	/* Holes for animated logos only if the layout left them; see the constructor. */
	const LogoSource art{logos, layout.animated ? animations : nullptr};

	/*
	 * Clipped to the chunk -- grown by a couple of pixels so that the clip itself can never touch a
	 * pixel the chunk keeps -- which is what tells a long list which of its rows are worth painting
	 * here; see RowCull.
	 */
	const qreal chunkTop = layer.pictureTop + layer.chunkTop(chunk);
	const qreal clipTop = (layer.kind == RollLayer::Kind::Block ? layer.sectionTop : 0) + chunkTop - 2.0;
	const QRectF chunkClip(-2.0, clipTop, layer.width + 4.0, layer.chunkHeight(chunk) + 4.0);

	if (layer.kind == RollLayer::Kind::Block) {
		/* A block's origin is its slot's top; its children are laid out in strip space. */
		const StickyBlockPlacement &placement = layout.blocks.at(layer.block);
		painter.translate(0, -layer.sectionTop);
		painter.setClipRect(chunkClip);
		paintBlockPicture(&painter, *placement.source, document, art, &bridges, &dividers, layer.sectionTop,
				  qRound(placement.rect.height()), Frame{placement.frameX, placement.frameWidth});
	} else {
		painter.setClipRect(chunkClip);
		layoutSection(&painter, section, document, art, &bridges, &dividers, layer.sectionTop, nullptr, nullptr,
			      nullptr, RowLedger{nullptr, layer.rowHeights.get()});
	}

	painter.end();
	return cropToInk(image);
}

QImage RollRenderer::rasterizeLayer(const RollLayout &layout, int layerIndex) const
{
	if (layerIndex < 0 || layerIndex >= layout.layers.size())
		return QImage();

	const RollLayer &layer = layout.layers.at(layerIndex);
	QImage picture(std::max(1, layer.width), std::max(1, layer.pictureHeight), QImage::Format_ARGB32_Premultiplied);
	picture.fill(Qt::transparent);

	QPainter painter(&picture);
	/* Assembly rather than compositing: the chunks partition the picture. */
	painter.setCompositionMode(QPainter::CompositionMode_Source);
	for (int chunk = 0; chunk < layer.chunkCount(); ++chunk) {
		const QImage image = rasterize(layout, layerIndex, chunk);
		painter.drawImage(image.offset() + QPoint(0, layer.chunkTop(chunk)), image);
	}

	return picture;
}

Strip RollRenderer::render(const Document &document, LayoutBoxes *boxes) const
{
	const RollLayoutPtr layout = this->layout(document, boxes != nullptr);

	Strip strip;
	if (boxes)
		*boxes = layout->boxes;

	strip.width = layout->width;
	strip.height = layout->height;
	strip.animatedLogos = layout->animatedLogos;
	strip.stickyBlocks = layout->blocks;

	if (layout->isEmpty())
		return strip;

	for (StickyBlockPlacement &placement : strip.stickyBlocks)
		placement.image = rasterizeLayer(*layout, placement.layer);

	/*
	 * The tiles are the section layers composited, exactly as the source composites them: each
	 * chunk drawn over the ones before it, in document order. A chunk spanning a tile seam is
	 * rasterized once and drawn into both.
	 */
	QHash<QPair<int, int>, QImage> chunks;
	const auto chunkImage = [&](int layer, int chunk) -> const QImage & {
		const QPair<int, int> key(layer, chunk);
		auto it = chunks.find(key);
		if (it == chunks.end())
			it = chunks.insert(key, rasterize(*layout, layer, chunk));
		return *it;
	};

	for (int top = 0; top < strip.height; top += kTileHeight) {
		const int tileHeight = std::min(kTileHeight, strip.height - top);

		QImage tile(strip.width, tileHeight, QImage::Format_ARGB32_Premultiplied);
		tile.fill(Qt::transparent);

		QPainter painter(&tile);
		for (int index = 0; index < layout->layers.size(); ++index) {
			const RollLayer &layer = layout->layers.at(index);
			if (layer.kind != RollLayer::Kind::Section)
				continue;

			for (int chunk = 0; chunk < layer.chunkCount(); ++chunk) {
				const int chunkTop = layer.pictureTop + layer.chunkTop(chunk);
				if (chunkTop >= top + tileHeight || chunkTop + layer.chunkHeight(chunk) <= top)
					continue;

				const QImage &image = chunkImage(index, chunk);
				painter.drawImage(image.offset() + QPoint(0, chunkTop - top), image);
			}
		}
		painter.end();

		strip.tiles.append(StripTile{top, std::move(tile)});
	}

	return strip;
}

double LayerReveal::progress(double anchorY, double canvasHeight) const
{
	if (!active() || canvasHeight <= 0.0)
		return 1.0;

	/* How far the anchor has risen past the start line, as a share of the canvas. */
	const double risen = (start * canvasHeight - anchorY) / canvasHeight;
	if (risen <= 0.0)
		return 0.0;
	if (length <= 0.0)
		return 1.0;
	return std::clamp(risen / length, 0.0, 1.0);
}

QPair<double, double> LayerReveal::drawnSpan(double progress) const
{
	const double from = left - bleed;
	const double to = right + bleed;
	const double width = (to - from) * std::clamp(progress, 0.0, 1.0);

	switch (mode) {
	case DividerReveal::FromLeft:
		return {from, from + width};
	case DividerReveal::FromRight:
		return {to - width, to};
	case DividerReveal::FromCenter: {
		const double middle = (left + right) / 2.0;
		return {middle - width / 2.0, middle + width / 2.0};
	}
	case DividerReveal::None:
		break;
	}
	return {from, to};
}

QImage RollRenderer::paintReference(const Document &input) const
{
	const Document document = documentForDrawing(input);

	BridgeArtCache bridges;
	DividerArtCache dividers;
	const LogoSource art{logos, animations};

	int total = 0;
	const QVector<PlacedSection> placed = placeSections(document, art, &bridges, &dividers, &total);
	const int height = std::min(std::max(total, 0), kMaxStripHeight);
	if (height <= 0 || placed.isEmpty())
		return QImage();

	QImage image(std::max(1, document.width), height, QImage::Format_ARGB32_Premultiplied);
	image.fill(Qt::transparent);

	QPainter painter(&image);
	painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
	for (const PlacedSection &entry : placed)
		layoutSection(&painter, *entry.section, document, art, &bridges, &dividers, entry.top);
	painter.end();

	return image;
}

} // namespace closingtime
