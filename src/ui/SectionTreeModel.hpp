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

#include <QAbstractItemModel>
#include <QVector>

#include <functional>

#include "model/CreditsModel.hpp"

namespace closingtime {

/*
 * Where a section lives: a sticky block, a group and a row hold sections of their own, and those
 * may hold more.
 *
 * A path rather than an index because the row a user has selected may be a child, and every
 * operation on it -- edit, duplicate, delete, move -- has to act on the container it really
 * belongs to rather than on the roll's own list.
 */
struct SectionPath {
	/* The index at each level, from the roll's own list down. Empty names nothing. */
	QVector<int> steps;

	bool isValid() const { return !steps.isEmpty(); }
	int depth() const { return static_cast<int>(steps.size()) - 1; }
	int index() const { return steps.isEmpty() ? -1 : steps.last(); }
	/* The container holding it; not valid for a section in the roll's own list. */
	SectionPath owner() const { return SectionPath{steps.mid(0, steps.size() - 1)}; }
	/* A place in the same container, and one inside this section. */
	SectionPath sibling(int at) const { return SectionPath{steps.mid(0, steps.size() - 1) << at}; }
	SectionPath child(int at) const { return SectionPath{QVector<int>(steps) << at}; }
	bool operator==(const SectionPath &other) const = default;
};

/* The section a path names, or null when the path does not resolve. */
const Section *sectionAt(const Document &document, const SectionPath &path);
Section *sectionAt(Document &document, const SectionPath &path);

/* Puts `section` into the container `path` names, at `path.index()`. */
void insertSection(Document &document, const SectionPath &path, const Section &section);

/* Takes the section `path` names out of its container. */
Section takeSection(Document &document, const SectionPath &path);

/*
 * A document's sections as a tree: a row is a section, and its children are what it holds.
 *
 * It holds no sections of its own, only the document the designer edits, so there is never a
 * second order to keep in step. An index carries the path of what holds its row rather than a
 * pointer to it: a document's sections are implicitly shared with every undo step, and the first
 * edit after a snapshot moves them all.
 *
 * Every change of shape is reported as a reset, moves included. A path is a section's place, not
 * its identity, so there is nothing to tell a view which of its rows a moved container's children
 * have become; the designer puts the selection and the folds back from the document after each
 * one, which it has to be able to do for an undo step anyway.
 */
class SectionTreeModel : public QAbstractItemModel {
public:
	enum Role {
		/* The section's type, which picks its badge. */
		TypeRole = Qt::UserRole + 1,
		/* The row's second line, from `describe`. */
		DetailRole,
		/* Whether the section is in the roll. */
		VisibleRole,
		/* Spacers, Actions and page breaks, which take no words and are drawn as thin markers. */
		MarkerRole,
		/* Whether a container's rows are folded away; see Section::childrenCollapsed. */
		FoldedRole,
		/* Everything a row can be found by: its name, its detail and its type. */
		SearchRole,
	};

	explicit SectionTreeModel(Document *document, QObject *parent = nullptr);

	/* The detail line is worded by the designer, which has the translations this file does not. */
	std::function<QString(const Section &)> describe;
	/*
	 * Called either side of a move, a dropped one included: before anything has changed, and with
	 * where the section landed. Not signals, so that the model needs no moc to be tested.
	 */
	std::function<void()> aboutToMove;
	std::function<void(const SectionPath &landed)> moved;

	using QAbstractItemModel::index;
	QModelIndex index(const SectionPath &path) const;
	SectionPath path(const QModelIndex &index) const;

	/* Reads the document again, after the designer has changed its sections itself. */
	void reload();

	/*
	 * Whether the section at `from` may become row `at` of `owner`: only a container holds
	 * sections, nothing goes inside itself or past kMaxSectionDepth, and either side of where it
	 * already is is not a move.
	 */
	bool canMove(const SectionPath &from, const SectionPath &owner, int at) const;

	QModelIndex index(int row, int column, const QModelIndex &parent = QModelIndex()) const override;
	QModelIndex parent(const QModelIndex &child) const override;
	int rowCount(const QModelIndex &parent = QModelIndex()) const override;
	int columnCount(const QModelIndex &parent = QModelIndex()) const override;
	QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
	Qt::ItemFlags flags(const QModelIndex &index) const override;

	/* One row at a time; `destinationChild` is counted before the row is lifted out, as Qt has it. */
	bool moveRows(const QModelIndex &sourceParent, int sourceRow, int count, const QModelIndex &destinationParent,
		      int destinationChild) override;

	Qt::DropActions supportedDropActions() const override;
	QStringList mimeTypes() const override;
	QMimeData *mimeData(const QModelIndexList &indexes) const override;
	bool canDropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
			     const QModelIndex &parent) const override;
	bool dropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
			  const QModelIndex &parent) override;

private:
	Document *document;
	/* The paths indexes carry, by the id each carries it under. Only ever added to; see index(). */
	mutable QVector<SectionPath> owners;
};

} // namespace closingtime
