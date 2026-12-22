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

#include "harness/Harness.hpp"

#include "ui/SectionTreeModel.hpp"

#include <QMimeData>

#ifdef CLOSING_TIME_HAVE_QT_TEST
#include <QAbstractItemModelTester>
#endif

#include <memory>

using namespace closingtime;
using namespace closingtime::test;

namespace {

Section named(SectionType type, const QString &label, std::vector<Section> children = {})
{
	Section section = Section::makeDefault(type);
	section.label = label;
	section.children = std::move(children);
	return section;
}

/*
 * Title
 * Group
 *   Inner
 *   Row
 *     Cell
 * Block
 * Tail
 */
Document nested()
{
	Document document;
	document.sections = {
		named(SectionType::Title, QStringLiteral("Title")),
		named(SectionType::Group, QStringLiteral("Group"),
		      {named(SectionType::Header, QStringLiteral("Inner")),
		       named(SectionType::Row, QStringLiteral("Row"),
			     {named(SectionType::Header, QStringLiteral("Cell"))})}),
		named(SectionType::StickyBlock, QStringLiteral("Block")),
		named(SectionType::Header, QStringLiteral("Tail")),
	};
	return document;
}

/* The tree written out on one line, so a move is checked against the whole of what it left. */
QString outline(const QAbstractItemModel &model, const QModelIndex &parent = QModelIndex())
{
	QStringList rows;
	for (int row = 0; row < model.rowCount(parent); ++row) {
		const QModelIndex index = model.index(row, 0, parent);
		const QString held = outline(model, index);
		rows.append(index.data().toString() + (held.isEmpty() ? QString() : QStringLiteral("(%1)").arg(held)));
	}
	return rows.join(QLatin1Char(' '));
}

} // namespace

CT_SUITE(section_tree_shape, "The section tree is the document's sections, and a path is an index and back")
{
	Document document = nested();
	SectionTreeModel model(&document);
#ifdef CLOSING_TIME_HAVE_QT_TEST
	QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);
#endif

	checkEq(outline(model), QStringLiteral("Title Group(Inner Row(Cell)) Block Tail"),
		"rows are sections, in order");

	const SectionPath cell{{1, 1, 0}};
	const QModelIndex index = model.index(cell);
	checkEq(index.data().toString(), QStringLiteral("Cell"), "a path finds its row");
	check(model.path(index) == cell, "and the row gives the path back");
	check(model.path(index.parent()) == cell.owner(), "a row's parent is the container holding it");
	check(!model.index(SectionPath{{1, 5}}).isValid(), "a path that names nothing is no row");

	check(model.flags(model.index(SectionPath{{1}})) & Qt::ItemIsDropEnabled, "a container takes a drop");
	check(!(model.flags(model.index(SectionPath{{0}})) & Qt::ItemIsDropEnabled), "and nothing else does");
	check(model.flags(QModelIndex()) & Qt::ItemIsDropEnabled, "except the roll itself");

	/* An edit after an undo step has shared the sections moves every one of them; indexes must not care. */
	const QVector<Section> shared = document.sections;
	sectionAt(document, SectionPath{{0}})->label = QStringLiteral("Renamed");
	checkEq(index.data().toString(), QStringLiteral("Cell"), "an index outlives the sections being copied");
	checkEq(shared.at(0).label, QStringLiteral("Title"), "and the copy is left as it was");
}

CT_SUITE(section_tree_moves,
	 "Sections move within the tree, into containers and out of them, and nowhere they cannot go")
{
	Document document = nested();
	SectionTreeModel model(&document);
#ifdef CLOSING_TIME_HAVE_QT_TEST
	QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);
#endif

	int announced = 0;
	SectionPath landed;
	model.aboutToMove = [&] {
		++announced;
	};
	model.moved = [&](const SectionPath &path) {
		landed = path;
	};

	const QModelIndex root;
	const auto at = [&model](std::initializer_list<int> steps) {
		return model.index(SectionPath{steps});
	};

	check(model.moveRow(root, 0, at({1}), 0), "a section goes into a container");
	checkEq(outline(model), QStringLiteral("Group(Title Inner Row(Cell)) Block Tail"),
		"as the row it was dropped at");
	check(landed == SectionPath{{0, 0}}, "and says where it landed, counted after it was lifted out");

	check(model.moveRow(at({0, 2}), 0, root, 3), "a section comes out of one");
	checkEq(outline(model), QStringLiteral("Group(Title Inner Row) Block Tail Cell"), "to the roll's own list");

	check(model.moveRow(root, 0, root, 2), "a container moves with what it holds");
	checkEq(outline(model), QStringLiteral("Block Group(Title Inner Row) Tail Cell"), "one place down");
	checkEq(announced, 3, "each move is announced once, before it is made");

	const QString before = outline(model);
	check(!model.moveRow(root, 1, at({1}), 0), "a container does not go into itself");
	check(!model.moveRow(root, 1, at({1, 2}), 0), "nor into anything it holds");
	check(!model.moveRow(root, 2, at({3}), 0), "only a container holds sections");
	check(!model.moveRow(root, 2, root, 2) && !model.moveRow(root, 2, root, 3), "either side of itself is no move");
	check(!model.moveRows(root, 0, 2, root, 4), "one row at a time");
	checkEq(outline(model), before, "a refused move changes nothing");
	checkEq(announced, 3, "and is not announced");

	/* A drop is the same move, read off the mime data; the view is told it was not done so it removes nothing. */
	const std::unique_ptr<QMimeData> dragged(model.mimeData({at({3})}));
	check(model.canDropMimeData(dragged.get(), Qt::MoveAction, -1, -1, at({0})), "a drop on a container is taken");
	check(!model.canDropMimeData(dragged.get(), Qt::MoveAction, -1, -1, at({2})), "one on a plain section is not");
	check(!model.dropMimeData(dragged.get(), Qt::MoveAction, -1, -1, at({0})), "a drop never reports itself done");
	checkEq(outline(model), QStringLiteral("Block(Cell) Group(Title Inner Row) Tail"),
		"and lands at the end of what it was dropped on");
}

CT_SUITE(section_tree_depth, "Nothing is moved deeper than a roll is read back to")
{
	/* A chain of groups one short of the cap, then a group holding one section beside it. */
	Section chain = named(SectionType::Group, QStringLiteral("Deep"));
	for (int level = 2; level < kMaxSectionDepth; ++level)
		chain = named(SectionType::Group, QStringLiteral("Deep"), {chain});

	Document document;
	document.sections = {chain, named(SectionType::Group, QStringLiteral("Pair"),
					  {named(SectionType::Header, QStringLiteral("Leaf"))})};
	SectionTreeModel model(&document);
#ifdef CLOSING_TIME_HAVE_QT_TEST
	QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);
#endif

	SectionPath deepest{{0}};
	while (sectionAt(document, deepest.child(0)))
		deepest = deepest.child(0);
	checkEq(deepest.steps.size(), kMaxSectionDepth - 1, "the chain stops one level short");

	const QModelIndex root;
	check(!model.moveRow(root, 1, model.index(deepest), 0), "two levels do not fit where one is left");
	check(model.moveRow(model.index(SectionPath{{1}}), 0, model.index(deepest), 0), "one does");
	check(sectionAt(document, deepest.child(0)) && deepest.child(0).steps.size() == kMaxSectionDepth,
	      "and sits at the last level there is");
}
