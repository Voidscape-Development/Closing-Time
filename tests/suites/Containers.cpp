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

#include "harness/Fixtures.hpp"
#include "harness/Harness.hpp"
#include "harness/Probe.hpp"

#include <obs.hpp>

#include "model/CreditsModel.hpp"
#include "render/Icons.hpp"
#include "render/RollTimeline.hpp"

using namespace closingtime;
using namespace closingtime::test;

namespace {

constexpr int kCanvasWidth = 1280;

Section textList(const QStringList &names)
{
	Section section = unpadded(SectionType::TextList);
	section.entries.clear();
	for (const QString &name : names) {
		Entry entry;
		entry.text = name;
		section.entries.append(entry);
	}
	return section;
}

Section title(const QString &text)
{
	Section section = unpadded(SectionType::Title);
	section.text = text;
	return section;
}

QStringList texts(const Section &section)
{
	QStringList out;
	for (const Entry &entry : section.entries)
		out.append(entry.text);
	return out;
}

/* A block of the timeline: a slot `height` tall at `top` in the strip, pinned at `pin`. */
TimelineBlock blockAt(double top, double height, double pin, int parent, StickyRelease release, double hold)
{
	TimelineBlock block;
	block.slotTop = top;
	block.slotHeight = height;
	block.pinnedTop = pin;
	block.parent = parent;
	block.release = release;
	block.hold = hold;
	return block;
}

} // namespace

CT_SUITE(group_stacks_children, "A group lays its sections out as the roll would, inside its own box")
{
	const Section heading = title(QStringLiteral("Cast"));
	const Section names = textList({QStringLiteral("Ada"), QStringLiteral("Grace")});

	Section group = unpadded(SectionType::Group);
	group.children = {heading, names};

	checkEq(measure(documentWith(group)), measure(documentWith(QVector<Section>{heading, names})),
		"a group is as tall as what it holds");
	checkEq(static_cast<int>(renderStrip(documentWith(group)).stickyBlocks.size()), 0, "and pins nothing");

	/* Narrowed, everything in it is narrowed with it. */
	group.sectionWidth = 0.5;
	group.sectionAlign = HAlign::Left;
	const Ink ink = inkOf(renderImage(documentWith(group)));
	check(!ink.isEmpty() && ink.right < kCanvasWidth / 2, "a narrowed group narrows its sections");

	/* A page is cut between top-level sections, so a group is never split across two. */
	Document paged = documentWith(QVector<Section>{group, group});
	checkEq(static_cast<int>(RollRenderer(nullptr).layout(paged)->timelineInputs().spans.size()), 2,
		"a group is one span for the pager, whatever it holds");
}

CT_SUITE(row_places_cells, "A row lays its sections out side by side")
{
	const Section left =
		textList({QStringLiteral("Left one"), QStringLiteral("Left two"), QStringLiteral("Left three")});
	const Section right = textList({QStringLiteral("Right")});

	Section row = unpadded(SectionType::Row);
	row.children = {left, right};
	row.columnGap = 40;
	const Document document = documentWith(row);

	checkEq(measure(document), measure(documentWith(left)), "a row is as tall as its tallest cell");

	const QVector<QRectF> boxes = boxesOf(document, LayoutBox::Kind::Section);
	checkEq(static_cast<int>(boxes.size()), 3, "each cell reports a box, and the row its own");
	if (boxes.size() == 3) {
		checkNear(boxes.at(0).width(), (kCanvasWidth - 40) / 2.0, 1.0, "equal widths share the row equally");
		checkNear(boxes.at(1).left(), boxes.at(0).right() + 40, 1.0, "with the gap between them");
		checkNear(boxes.at(1).top(), boxes.at(0).top(), 0.5, "and line up at the top");
	}

	row.cellAlign = StickyAnchor::Bottom;
	const QVector<QRectF> lowered = boxesOf(documentWith(row), LayoutBox::Kind::Section);
	if (lowered.size() == 3)
		checkNear(lowered.at(1).bottom(), lowered.at(0).bottom(), 0.5, "or at the bottom when asked");

	/* A section's own width is its cell's share. */
	row.children[0].sectionWidth = 0.5;
	const QVector<QRectF> shared = boxesOf(documentWith(row), LayoutBox::Kind::Section);
	if (shared.size() == 3)
		checkNear(shared.at(0).width(), (kCanvasWidth - 40) / 3.0, 1.0,
			  "a narrower section takes a smaller share");

	checkEq(boxesOutsideContent(documentWith(row)), 0, "and nothing is placed outside its own cell");
}

CT_SUITE(table_columns, "A table sets its rows in aligned columns")
{
	Section table = unpadded(SectionType::Table);
	const Document document = documentWith(table);
	const QVector<QRectF> cells = boxesOf(document, LayoutBox::Kind::Text);

	/* Three columns: a header row and three rows under it. */
	checkEq(static_cast<int>(cells.size()), 12, "every cell of every row is laid out, the header's too");
	if (cells.size() == 12) {
		checkNear(cells.at(3).left(), cells.at(0).left(), 0.5,
			  "a column starts at the same place in every row");
		checkNear(cells.at(4).left(), cells.at(1).left(), 0.5, "all the way across");
		check(cells.at(3).top() >= cells.at(0).bottom(), "and each row is under the one before");
		checkNear(cells.at(0).width() / cells.at(1).width(), 3.0, 0.1,
			  "a column is as wide as its weight says");
	}

	const int withHeader = measure(document);
	table.tableHeader = false;
	check(measure(documentWith(table)) < withHeader, "the header row can be left out");

	/* A fifth column is the first cell past the four texts an entry has always had. */
	Entry entry;
	entry.setCell(5, QStringLiteral("sixth"));
	checkEq(entry.cell(5), QStringLiteral("sixth"), "cells past the fourth are kept");
	checkEq(entry.cell(1), QString(), "and the ones between are empty");

	OBSDataAutoRelease data = obs_data_create();
	table = unpadded(SectionType::Table);
	table.entries[0].setCell(4, QStringLiteral("extra"));
	table.save(data);
	Section loaded;
	loaded.load(data);
	check(loaded == table, "a table survives a save, columns and further cells included");
}

CT_SUITE(markup_and_variables, "Text is read for variables, emphasis and icons")
{
	const QVector<Variable> variables = {{QStringLiteral("show"), QStringLiteral("Late Night")}};

	checkEq(expandVariables(QStringLiteral("Thanks from {show}!"), variables),
		QStringLiteral("Thanks from Late Night!"), "a variable is replaced by its value");
	checkEq(expandVariables(QStringLiteral("{SHOW} {nothing}"), variables), QStringLiteral("Late Night {nothing}"),
		"whatever its case, and an unknown name is left as typed");
	checkEq(parseMarkup(QStringLiteral("\\{show} 2 * 3 * 4")).text, QStringLiteral("{show} 2 * 3 * 4"),
		"an escaped brace and a lone asterisk are text");
	checkEq(expandVariables(QStringLiteral("\\{show} {show}"), variables, false),
		QStringLiteral("{show} Late Night"), "and an escape is resolved where the result is not markup");

	const RichText rich = parseMarkup(QStringLiteral("a **bold** and *slanted* {icon:heart} word"));
	checkEq(rich.plain(), QStringLiteral("a bold and slanted  word"),
		"emphasis and icons leave only their words behind");
	check(rich.runs == QVector<TextRun>{{2, 4, true, false, {}},
					    {11, 7, false, true, {}},
					    {19, 1, false, false, QStringLiteral("heart")}},
	      "and are runs over them: what is bold, what is italic, and where an icon sits");
	check(parseMarkup(QStringLiteral("an *open star")).runs.isEmpty() &&
		      parseMarkup(QStringLiteral("an *open star")).text == QStringLiteral("an *open star"),
	      "emphasis never closed was never emphasis");

	/* A value is text whatever it holds, and so is anything a private-use character might have meant. */
	const QVector<Variable> starred = {{QStringLiteral("guest"), QStringLiteral("*NSYNC* {icon:heart}")}};
	const RichText guest = parseMarkup(expandVariables(QStringLiteral("with {guest}"), starred));
	check(guest.runs.isEmpty() && guest.text == QStringLiteral("with *NSYNC* {icon:heart}"),
	      "a variable's value is never read as markup");
	const QString glyphs = QString(QChar(0xE000)) + QChar(0xE002) + QStringLiteral("\\ * {");
	checkEq(parseMarkup(escapeMarkup(glyphs)).text, glyphs, "and escaped text reads back as exactly itself");

	/* Drawn: bold is wider than plain, and an icon takes room in the line. */
	const auto widthOf = [](const QString &text, bool markup = true) {
		Section section = unpadded(SectionType::Title);
		section.text = text;
		section.style.align = HAlign::Left;
		section.style.bold = false;
		section.style.styleName.clear();
		Document document = documentWith(section);
		document.markup = markup;
		const Ink ink = inkOf(renderImage(document));
		return ink.isEmpty() ? 0 : ink.right - ink.left;
	};
	check(widthOf(QStringLiteral("**Wide words**")) != widthOf(QStringLiteral("Wide words")),
	      "bold text is set in a bold face");
	check(widthOf(QStringLiteral("Hi {icon:heart}")) > widthOf(QStringLiteral("Hi")),
	      "an icon is drawn in the line");
	check(widthOf(QStringLiteral("**Wide**"), false) > widthOf(QStringLiteral("**Wide**")),
	      "and a roll with markup off draws its asterisks");

	/* The roll's own variables win over the ones OBS supplies. */
	Document document = documentWith(title(QStringLiteral("{year}")));
	document.ambientVariables = {{QStringLiteral("year"), QStringLiteral("1999")}};
	checkEq(document.resolved().sections.at(0).text, QStringLiteral("1999"), "an ambient variable is read");
	check(document.setVariable(QStringLiteral("Year"), QStringLiteral("2001")),
	      "setting a variable says it changed");
	check(!document.setVariable(QStringLiteral("year"), QStringLiteral("2001")),
	      "and says nothing changed when nothing did");
	checkEq(document.resolved().sections.at(0).text, QStringLiteral("2001"), "the roll's own value wins");

	OBSDataAutoRelease data = obs_data_create();
	document.save(data);
	Document loaded;
	loaded.load(data);
	check(loaded.variables == document.variables && loaded.markup, "variables and the markup switch are saved");
	check(loaded.ambientVariables.isEmpty(), "and what OBS supplies is not");

	/* A roll written before markup existed keeps its asterisks. */
	obs_data_set_int(data, "schema_version", 2);
	obs_data_unset_user_value(data, "markup");
	loaded.load(data);
	check(!loaded.markup, "an older roll is not read for markup until it says so");
}

CT_SUITE(typography_options, "Letter spacing, case and shrink-to-fit")
{
	const auto inkWidth = [](const TextStyle &style, const QString &text, double width = 1.0) {
		Section section = unpadded(SectionType::Title);
		section.text = text;
		section.style = style;
		section.style.align = HAlign::Left;
		section.sectionWidth = width;
		section.sectionAlign = HAlign::Left;
		const Ink ink = inkOf(renderImage(documentWith(section)));
		return ink.isEmpty() ? 0 : ink.right - ink.left;
	};

	TextStyle plain = Section::makeDefault(SectionType::Title).style;
	TextStyle spaced = plain;
	spaced.letterSpacing = 12.0;
	check(inkWidth(spaced, QStringLiteral("spacing")) > inkWidth(plain, QStringLiteral("spacing")) + 40,
	      "letter spacing spreads the letters");

	TextStyle upper = plain;
	upper.textCase = TextCase::Upper;
	checkEq(inkWidth(upper, QStringLiteral("shout")), inkWidth(plain, QStringLiteral("SHOUT")),
		"uppercase draws what typing it in capitals would");

	/* A line too long for its column wraps -- or, asked to, shrinks to stay on one line. */
	const QString longName = QStringLiteral("An Exceptionally Long Name Indeed");
	Section narrow = unpadded(SectionType::Title);
	narrow.text = longName;
	narrow.sectionWidth = 0.3;
	const int wrapped = measure(documentWith(narrow));
	narrow.style.shrinkToFit = true;
	const int shrunk = measure(documentWith(narrow));
	check(shrunk < wrapped, "a line that shrinks to fit takes less height than one that wraps");
	TextStyle fitted = plain;
	fitted.shrinkToFit = true;
	check(inkWidth(fitted, longName, 0.3) <= kCanvasWidth * 0.3 + 2, "and stays inside its column");

	OBSDataAutoRelease data = obs_data_create();
	spaced.textCase = TextCase::SmallCaps;
	spaced.shrinkToFit = true;
	spaced.save(data);
	TextStyle loaded;
	loaded.load(data);
	check(loaded == spaced, "the typography options are saved");
}

CT_SUITE(list_options, "Sorting, leaving out repeats, balancing and conditions")
{
	Section list = textList({QStringLiteral("Grace Hopper"), QStringLiteral("ada lovelace"),
				 QStringLiteral("Alan Turing"), QStringLiteral("Grace  hopper")});
	list.dedupeEntries = true;
	list.entrySort = EntrySort::Ascending;
	Document document = documentWith(list);
	checkEq(texts(document.resolved().sections.at(0)).join(QLatin1Char('|')),
		QStringLiteral("ada lovelace|Alan Turing|Grace Hopper"),
		"a list is sorted without regard to case, and a repeat goes");
	checkEq(static_cast<int>(document.sections.at(0).entries.size()), 4, "while the document keeps what was typed");

	document.sections[0].entrySortKey = EntrySortKey::LastWord;
	document.sections[0].entrySort = EntrySort::Descending;
	checkEq(texts(document.resolved().sections.at(0)).join(QLatin1Char('|')),
		QStringLiteral("Alan Turing|ada lovelace|Grace Hopper"), "or by surname, either way round");

	/* A heading that shows only with content goes when its group's list is empty. */
	Section heading = title(QStringLiteral("Supporters"));
	Section group = unpadded(SectionType::Group);
	group.condition = SectionCondition::HasContent;
	group.children = {heading, textList({})};
	const Section after = title(QStringLiteral("The End"));
	checkEq(measure(documentWith(QVector<Section>{group, after})), measure(documentWith(after)),
		"a group whose list is empty is left out, heading and all");
	group.children[1] = textList({QStringLiteral("Someone")});
	check(measure(documentWith(QVector<Section>{group, after})) > measure(documentWith(after)),
	      "and comes back when the list has a name in it");

	Section gated = title(QStringLiteral("Sponsored by {sponsor}"));
	gated.condition = SectionCondition::VariableSet;
	gated.conditionVariable = QStringLiteral("sponsor");
	Document sponsored = documentWith(gated);
	checkEq(measure(sponsored), 0, "a section waiting on a variable is out while it is empty");
	sponsored.setVariable(QStringLiteral("sponsor"), QStringLiteral("Acme"));
	check(measure(sponsored) > 0, "and in once it is set");

	OBSDataAutoRelease data = obs_data_create();
	list.balanceColumns = true;
	list.condition = SectionCondition::VariableEmpty;
	list.conditionVariable = QStringLiteral("x");
	list.binding = {QStringLiteral("https://example.com/list.csv"),
			{QStringLiteral("1"), QStringLiteral("0")},
			true,
			true};
	list.save(data);
	Section loaded;
	loaded.load(data);
	check(loaded == list, "the list options, the condition and the list's binding are saved");
}

CT_SUITE(list_bindings, "A list is bound to where its rows come from")
{
	const CsvTable table = {{QStringLiteral("Name"), QStringLiteral("Role"), QStringLiteral("Skip")},
				{QStringLiteral(" Ada "), QStringLiteral("Director"), QStringLiteral("x")},
				{QString(), QString(), QString()},
				{QStringLiteral("Grace"), QStringLiteral("Editor"), QStringLiteral("y")}};

	/* Columns are read as the fields the mapping names: here the second is the text and the first the secondary. */
	ListBinding binding{QStringLiteral("crew.csv"),
			    {QStringLiteral("2"), QStringLiteral("1"), QStringLiteral("0")},
			    true};
	const QVector<Entry> entries = binding.read(table);
	checkEq(static_cast<int>(entries.size()), 2, "the header row and an empty row make no entry");
	checkEq(entries.at(0).text + QLatin1Char('|') + entries.at(0).secondaryText, QStringLiteral("Director|Ada"),
		"each column lands in the field it is mapped to, trimmed");

	/* With no mapping the columns are the entry's cells in order, which is all a feed needs. */
	const QVector<Entry> plain = ListBinding{QStringLiteral("feed:crew")}.read(table);
	checkEq(plain.at(1).text + QLatin1Char('|') + plain.at(1).secondaryText, QStringLiteral("Ada|Director"),
		"an unmapped source fills an entry's texts in order");
	checkEq(ListBinding{QStringLiteral(" Feed: Donors ")}.feed(), QStringLiteral("Donors"),
		"a feed is named after its scheme");
	check(binding.feed().isEmpty(), "and a file is not one");

	/* A roll's bound lists are filled wherever they sit, and only the ones the rows are for. */
	Section crew = Section::makeDefault(SectionType::TitleSubtitleList);
	crew.entries.clear();
	crew.binding = binding;
	Section donors = Section::makeDefault(SectionType::TextList);
	donors.entries = {Entry{QStringLiteral("Earlier")}};
	donors.binding.source = QStringLiteral("feed:donors");
	Section unbound = Section::makeDefault(SectionType::TextList);
	const QVector<Entry> typed = unbound.entries;
	Section group = Section::makeDefault(SectionType::Group);
	group.children = {donors};
	Document document = documentWith(crew);
	document.sections += {group, unbound};

	checkEq(document.listSources(false).join(QLatin1Char('|')), QStringLiteral("crew.csv"),
		"the sources to go and read are the bound lists that are not feeds");
	check(document.listSources(true).isEmpty(), "and at a start, only those asked to be read then");

	check(document.fillLists([&](const ListBinding &b) { return b.feed().isEmpty() ? &table : nullptr; }),
	      "rows for a source fill the list bound to it");
	checkEq(static_cast<int>(document.sections.at(0).entries.size()), 2, "through its own mapping");
	check(!document.fillLists([&](const ListBinding &b) { return b.feed().isEmpty() ? &table : nullptr; }),
	      "and the same rows again change nothing");

	const CsvTable pushed = {{QStringLiteral("New donor")}};
	const auto toDonors = [&](const ListBinding &b) {
		return b.feed() == QStringLiteral("donors") ? &pushed : nullptr;
	};
	check(document.fillLists(toDonors, true), "rows pushed to a feed reach a list inside a container");
	checkEq(static_cast<int>(document.sections.at(1).children.at(0).entries.size()), 2, "added to what it held");
	document.fillLists(toDonors);
	checkEq(static_cast<int>(document.sections.at(1).children.at(0).entries.size()), 1, "or in place of it");
	check(document.sections.at(2).entries == typed, "and a list bound to nothing keeps what was typed");

	/* New rows are the only difference a roll may carry on through, so they can be told from an edit. */
	Document earlier = document;
	earlier.sections[0].entries.clear();
	earlier.sections[2].entries.clear();
	earlier.takeBoundRows(document);
	check(earlier.sections.at(0).entries == document.sections.at(0).entries,
	      "a bound list's rows are taken from the roll that has them");
	check(earlier.sections.at(2).entries.isEmpty(), "and a typed list's are not");
}

CT_SUITE(balanced_grid_fill, "A balanced grid shares its rows out evenly")
{
	Section columns = unpadded(SectionType::MultiTextList);
	columns.columns = 3;
	columns.entries.clear();
	for (int i = 0; i < 7; ++i) {
		Entry entry;
		entry.text = QStringLiteral("N%1").arg(i);
		columns.entries.append(entry);
	}
	columns.balanceColumns = true;

	/* Third column, second row: empty as the rows fall (3-3-1), filled when balanced (3-2-2). */
	const QImage image = renderImage(documentWith(columns));
	const int rowHeight = image.height() / 3;
	const QRect cell(kCanvasWidth * 2 / 3, rowHeight, kCanvasWidth / 3, rowHeight);
	check(!inkOf(image, cell).isEmpty(), "the last column gets its share");

	columns.balanceColumns = false;
	check(inkOf(renderImage(documentWith(columns)), cell).isEmpty(),
	      "which it does not when the rows fall as they come");
}

CT_SUITE(container_chunks, "A long list inside containers paints the same a chunk at a time as all at once")
{
	/* Tall enough for several chunks, inside a row inside a group, lined up at the bottom. */
	QStringList names;
	for (int i = 0; i < 160; ++i)
		names.append(QStringLiteral("Name %1").arg(i));
	Section row = unpadded(SectionType::Row);
	row.cellAlign = StickyAnchor::Bottom;
	row.children = {textList(names), textList(names.mid(0, 90))};
	Section group = unpadded(SectionType::Group);
	group.children = {title(QStringLiteral("Everyone")), row, textList(names.mid(0, 40))};

	const Document document = documentWith(group);
	const Strip strip = renderStrip(document);
	checkEq(tilingProblem(strip), QString(), "the strip tiles");
	const QImage chunked = flatten(strip);
	const QImage whole = RollRenderer(nullptr).paintReference(document);
	check(chunked.size() == whole.size() && chunked == whole.convertToFormat(chunked.format()),
	      "and matches the roll painted in one piece");
}

CT_SUITE(icon_pack, "Built-in icons draw as logos, in the text's ink")
{
	check(iconNames().contains(QStringLiteral("twitch")) && iconNames().contains(QStringLiteral("heart")),
	      "the pack is compiled in");
	check(!iconImage(QStringLiteral("twitch"), 48).isNull(), "an icon renders at the height asked for");
	check(iconImage(QStringLiteral("../nothing"), 48).isNull(), "and a name that is not an icon renders nothing");

	Section icons = unpadded(SectionType::IconList);
	icons.entries.clear();
	Entry entry;
	entry.logo.path = kIconScheme + QStringLiteral("twitch");
	entry.text = QStringLiteral("somebody");
	icons.entries.append(entry);
	icons.style.color = QColor(255, 0, 0);
	icons.style.align = HAlign::Left;

	const QImage image = renderImage(documentWith(icons));
	const Ink ink = inkOf(image);
	check(!ink.isEmpty(), "an icon list with a built-in icon draws");
	if (!ink.isEmpty()) {
		bool red = false;
		for (int y = ink.top; y <= ink.bottom && !red; ++y) {
			const QColor pixel = image.pixelColor(ink.left + 4, y);
			red = pixel.alpha() > 200 && pixel.red() > 200 && pixel.green() < 60;
		}
		check(red, "and the icon is inked in the style's color");
	}
}

CT_SUITE(nested_sticky_timeline, "A block inside a block rides in it until it reaches a pin of its own")
{
	/*
	 * A 1000-pixel frame and a 100 px/s roll. The outer block's slot is 300 tall at the top of the
	 * strip and pins 400 down; it holds five seconds and is let go. The inner one is the 100 pixels
	 * at its foot (200 down inside it) and pins at the very top of the frame.
	 */
	TimelineInputs in;
	in.canvasHeight = 1000;
	in.stripHeight = 2000;
	in.scrollSpeed = 100.0;
	in.blocks = {blockAt(0, 300, 400, -1, StickyRelease::ResumeOnly, 5.0),
		     blockAt(200, 100, 0, 0, StickyRelease::ResumeOnly, 2.0)};
	const RollTimeline timeline(in);
	const RollTimeline::BlockSchedule &outer = timeline.schedules().at(0);
	const RollTimeline::BlockSchedule &inner = timeline.schedules().at(1);

	checkNear(outer.pin, 6.0, 1e-6, "the outer block pins when its slot reaches its pin");
	checkNear(outer.release, 11.0, 1e-6, "and is let go when its hold runs out");
	checkNear(timeline.evaluate(8.0).blocks.at(1).top, 600.0, 1e-6, "the inner block rests in it while it holds");
	check(!timeline.evaluate(8.0).blocks.at(1).held, "without having pinned yet");
	checkNear(inner.pin, 17.0, 1e-6, "it pins once the outer block has carried it up to its own pin");
	checkNear(timeline.evaluate(18.0).blocks.at(1).top, 0.0, 1e-6, "and holds there while the outer one leaves");
	checkNear(inner.release, 19.0, 1e-6, "for its own hold");
	check(timeline.evaluate(18.0).blocks.at(0).top < 0.0, "by which time the outer block is on its way out");

	/* Parked under manual scroll, the inner block is where the outer one puts it. */
	const RollFrame parked = timeline.evaluateScrubbed(700.0);
	checkNear(parked.blocks.at(0).top, 400.0, 1e-6, "scrubbed past its pin, the outer block is pinned");
	checkNear(parked.blocks.at(1).top, 600.0, 1e-6, "and the inner one sits in it");

	/* Inside a card that waits for the roll, it is not up until the card is. */
	in.blocks[0].entrance = StickyEntrance::AfterRoll;
	in.blocks[0].fadeIn = 2.0;
	const RollTimeline waiting(in);
	check(!waiting.evaluate(5.0).blocks.at(1).showing, "a block inside a card that is not up is not up either");
	const double up = waiting.schedules().at(0).enter;
	check(waiting.evaluate(up + 1.0).blocks.at(1).showing, "it comes up with the card");
	checkNear(waiting.evaluate(up + 1.0).blocks.at(1).alpha, 0.5, 1e-6, "fading as the card fades");
}

CT_SUITE(nested_sticky_layout, "Blocks inside groups, rows and other blocks are placed where they sit")
{
	Section inner = unpadded(SectionType::StickyBlock);
	inner.children = {title(QStringLiteral("Inner"))};
	Section outer = unpadded(SectionType::StickyBlock);
	outer.children = {title(QStringLiteral("Outer")), inner};

	const Strip strip = renderStrip(documentWith(outer));
	checkEq(static_cast<int>(strip.stickyBlocks.size()), 2, "both blocks are placed");
	if (strip.stickyBlocks.size() == 2) {
		checkEq(strip.stickyBlocks.at(0).parent, -1, "the outer one in the roll");
		checkEq(strip.stickyBlocks.at(1).parent, 0, "and the inner one in it");
		check(strip.stickyBlocks.at(0).rect.contains(strip.stickyBlocks.at(1).rect), "inside its slot");
		check(!inkOf(strip.stickyBlocks.at(1).image).isEmpty(), "with a picture of its own");
	}

	/* In the second cell of a row, a block's picture is drawn in that cell. */
	Section row = unpadded(SectionType::Row);
	row.children = {textList({QStringLiteral("Beside")}), inner};
	const Strip beside = renderStrip(documentWith(row));
	checkEq(static_cast<int>(beside.stickyBlocks.size()), 1, "a block in a row is placed");
	if (beside.stickyBlocks.size() == 1) {
		const QImage &picture = beside.stickyBlocks.at(0).image;
		const Ink ink = inkOf(picture);
		check(!ink.isEmpty() && ink.left + picture.offset().x() >= kCanvasWidth / 2,
		      "and drawn in its own cell");
	}
}

CT_SUITE(document_extras_persist, "Further ending actions and the media a roll is fitted to are saved")
{
	Document document = documentWith(title(QStringLiteral("x")));
	EndingActionConfig action;
	action.type = EndingActionType::SwitchScene;
	action.delay = 1.5;
	document.endingActions = {action, action};
	document.fitMediaSource = QStringLiteral("Music");

	OBSDataAutoRelease data = obs_data_create();
	document.save(data);
	Document loaded;
	loaded.load(data);
	check(loaded.endingActions == document.endingActions, "the list of ending actions survives");
	checkEq(loaded.fitMediaSource, document.fitMediaSource, "and so does the media source");

	/* A fitted roll takes the media's length when it has one. */
	TimelineInputs inputs;
	document.fitDuration = true;
	document.fitSeconds = 30.0;
	applyPlayback(&inputs, document);
	checkNear(inputs.fitSeconds, 30.0, 1e-9, "with no media length, the typed length is the fit");
	document.fitMediaSeconds = 95.0;
	applyPlayback(&inputs, document);
	checkNear(inputs.fitSeconds, 95.0, 1e-9, "with one, the media's length is");
}
