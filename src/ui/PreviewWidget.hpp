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

#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QTimer>
#include <QWidget>

#include <memory>

#include "render/ChunkPipeline.hpp"
#include "render/RollCompositor.hpp"
#include "render/RollRenderer.hpp"

namespace closingtime {

/*
 * Draws the roll at a scale that fits the canvas across the widget, with the canvas itself framed
 * at the top of the pane and the roll below it dimmed as still to come.
 *
 * It draws from the same layout the source plays and through the same compositor -- the decision
 * about what goes where in what order is made once for both -- and asks for pictures only of what
 * is in the pane, rasterized at the pane's own scale rather than at the canvas's and then shrunk.
 * A long roll in a narrow pane is a sixteenth of the pixels it used to be, and only the part on
 * screen is drawn at all.
 */
class PreviewWidget : public QWidget {
	Q_OBJECT

public:
	explicit PreviewWidget(QWidget *parent = nullptr);

	/*
	 * The caches pictures are drawn from: the dialog's own, which the layouts it hands over were
	 * made with. Called once, before the first layout.
	 */
	void setCaches(std::shared_ptr<LogoCache> logos, std::shared_ptr<AnimatedLogoCache> animations);

	/* The roll to show. Its own document says how big the canvas is. */
	void setLayout(RollLayoutPtr layout, const QColor &background);

	/*
	 * The overlay of the rectangles the layout placed things in. They come with every layout, so
	 * switching the overlay on costs nothing.
	 */
	void setLayoutBoxesVisible(bool visible);

	/*
	 * The section drawn at full strength; every other one is dimmed. -1 highlights none. `label`
	 * is the name tagged onto its outline, so the pane says which section is being edited.
	 */
	void setHighlightedSection(const QVector<int> &path, const QString &label = QString());

	/*
	 * Runs the animated logos.
	 *
	 * Off by default, and deliberately so: the roll is what the designer is looking at while it is
	 * being written, and a pane that will not hold still to be read is a poor place to type into.
	 * With it off every animated logo shows its first frame, which is also the frame the layout
	 * was measured from.
	 *
	 * The roll is not scrolling here, so what plays is each animation on its own clock, honoring
	 * loop, speed and play-once. `startOnEnter` has no meaning without a scroll and is ignored.
	 */
	void setAnimationPlaying(bool playing);
	bool isAnimationPlaying() const { return animationPlaying; }
	/* True when there is anything for the play button to run. */
	bool hasAnimatedLogos() const { return layout && !layout->animatedLogos.isEmpty(); }

	/* Scrolls so that `stripY` (in strip pixels) sits at the top of the visible area. */
	void scrollToStripY(int stripY);

	/*
	 * How big the roll is drawn: fitted across the pane, or at one canvas pixel per screen pixel
	 * -- the size text will really be -- panned sideways with a horizontal or shift scroll.
	 */
	enum class Zoom { Fit, Actual };
	void setZoom(Zoom zoom);

	/*
	 * Shows the canvas as it looks at one moment of the roll playing: the strip where the
	 * timeline has it, sticky blocks pinned, logos at their own clocks. The pane goes back to the
	 * whole roll end to end with clearPlayback().
	 */
	void showPlaybackFrame(const RollFrame &frame);
	void clearPlayback();
	bool isShowingPlayback() const { return playbackActive; }

	QSize sizeHint() const override;

signals:
	/* A click landed on a section: its index in the document's top-level list. */
	void sectionClicked(const QVector<int> &path);

protected:
	void paintEvent(QPaintEvent *event) override;
	void wheelEvent(QWheelEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void leaveEvent(QEvent *event) override;

private:
	int canvasWidth() const;
	int canvasHeight() const;
	/* Width the canvas is drawn at: the widget's, less the surround kept either side of it. */
	int canvasScreenWidth() const;
	qreal scaleFactor() const;
	/* Device pixels per roll pixel: what pictures are rasterized at. */
	qreal rasterScale() const;
	/* Height of the framed screenful at the top of the pane, in widget pixels. */
	qreal onAirHeight() const;
	int maxScroll() const;
	/* Where the canvas's left edge is drawn, in widget pixels: inset when fitted, panned at 100%. */
	int canvasLeft() const;
	int maxPan() const;

	/* The top-level section under a point in the pane, or -1. */
	QVector<int> sectionAt(const QPointF &position) const;
	/* Where a section's box is on screen, in widget pixels; empty when it has none. */
	QRectF sectionScreenRect(const QVector<int> &path) const;
	/* The selection's outline, and a fainter one round the section under the pointer. */
	void paintSelection(QPainter &painter) const;
	/* The pane while the roll is playing: one canvas, at the moment being shown. */
	void paintPlayback(QPainter &painter, const QRect &canvasColumn);

	/* What the pane shows, in device pixels, as draws. */
	DrawList composeView(double clipBottomPixels) const;
	/* Asks for every picture the pane shows, or is about to, that it does not have. */
	void requestPictures(const DrawList &visible, const DrawList &ahead);
	/* Takes the pictures that have come back. */
	void collectPictures();
	/* Keeps the pictures held under a budget, least recently drawn out first. */
	void trimPictures();

	void paintLayoutBoxes(QPainter &painter, const QRect &canvasColumn, qreal scale) const;
	/* Draws each Action section's marker as a labeled line, overlay or not; see the definition. */
	void paintActionMarkers(QPainter &painter, const QRect &canvasColumn, qreal scale) const;
	/*
	 * Where the pages fall, for a roll played as pages: a line where each page after the first
	 * starts, whether a Page Break put it there or the frame filling up did. A roll that scrolls
	 * shows its Page Break sections instead, dimmed, since they mean nothing until it is paged.
	 */
	void paintPageMarkers(QPainter &painter, const QRect &canvasColumn, qreal scale) const;
	/* Where a marker sits in strip space: a marker on a card is drawn back in the card's slot. */
	double markerTop(const ActionCuePlacement &cue) const;

	RollLayoutPtr layout;
	QColor background = QColor(0, 0, 0, 0);
	bool layoutBoxesVisible = false;
	/* Sections are named the way the layout's boxes name them: an index at every level. */
	QVector<int> highlightedSection;
	QString highlightedLabel;
	QVector<int> hoveredSection;
	int scroll = 0;
	Zoom zoom = Zoom::Fit;
	int pan = 0;
	bool playbackActive = false;
	RollFrame playbackFrame;

	std::shared_ptr<ChunkPipeline> pipeline;

	/* Pictures that have come back, by chunk key, and the paint each was last drawn in. */
	struct Picture {
		QImage image;
		quint64 lastPainted = 0;
	};
	QHash<quint64, Picture> pictures;
	qint64 pictureBytes = 0;
	quint64 paintCount = 0;

	bool animationPlaying = false;
	/*
	 * One clock for every animation in the pane rather than one each, because they all start
	 * together when the button is pressed. Elapsed time drives the frame lookup, so a repaint the
	 * compositor skipped or a window that was hidden for a moment does not leave the animations
	 * behind where they would have been.
	 */
	QElapsedTimer animationClock;
	QTimer animationTimer;
};

} // namespace closingtime
