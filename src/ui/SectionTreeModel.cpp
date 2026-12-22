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

#include "ui/SectionTreeModel.hpp"

#include <QDataStream>
#include <QIODevice>
#include <QMimeData>

#include <algorithm>
#include <utility>

namespace closingtime {

namespace {

/* What a dragged section travels as: its path, which is only good inside the window it left. */
const QString kSectionMimeType = QStringLiteral("application/x-closing-time-section");

SectionPath draggedPath(const QMimeData *data)
{
	SectionPath path;
	if (data && data->hasFormat(kSectionMimeType)) {
		QByteArray bytes = data->data(kSectionMimeType);
		QDataStream stream(&bytes, QIODevice::ReadOnly);
		stream >> path.steps;
	}
	return path;
}

/* How many levels a section is, itself included. */
int levelsOf(const Section &section)
{
	int deepest = 0;
	for (const Section &child : section.children)
		deepest = std::max(deepest, levelsOf(child));
	return deepest + 1;
}

} // namespace

const Section *sectionAt(const Document &document, const SectionPath &path)
{
	const Section *section = nullptr;
	for (int index : path.steps) {
		const qsizetype count = section ? static_cast<qsizetype>(section->children.size())
						: document.sections.size();
		if (index < 0 || index >= count)
			return nullptr;
		section = section ? &section->children[static_cast<size_t>(index)] : &document.sections.at(index);
	}
	return section;
}

Section *sectionAt(Document &document, const SectionPath &path)
{
	if (!sectionAt(std::as_const(document), path))
		return nullptr;

	/* Walked again rather than cast: the sections may be shared with an undo step, and this is what parts them. */
	Section *section = &document.sections[path.steps.first()];
	for (int index : path.steps.mid(1))
		section = &section->children[static_cast<size_t>(index)];
	return section;
}

void insertSection(Document &document, const SectionPath &path, const Section &section)
{
	if (Section *owner = sectionAt(document, path.owner()))
		owner->children.insert(owner->children.begin() + path.index(), section);
	else
		document.sections.insert(path.index(), section);
}

Section takeSection(Document &document, const SectionPath &path)
{
	Section *owner = sectionAt(document, path.owner());
	if (!owner)
		return document.sections.takeAt(path.index());

	Section taken = std::move(owner->children[static_cast<size_t>(path.index())]);
	owner->children.erase(owner->children.begin() + path.index());
	return taken;
}

SectionTreeModel::SectionTreeModel(Document *document_, QObject *parent)
	: QAbstractItemModel(parent),
	  document(document_)
{
}

QModelIndex SectionTreeModel::index(int row, int column, const QModelIndex &parent) const
{
	if (!hasIndex(row, column, parent))
		return QModelIndex();

	/*
	 * The id is the place of the owner's path in a list that is never taken from, so an index a
	 * view has kept past a reset still reads as some path -- one that may no longer resolve --
	 * rather than as memory that has gone.
	 */
	const SectionPath owner = path(parent);
	qsizetype id = owners.indexOf(owner);
	if (id < 0) {
		id = owners.size();
		owners.append(owner);
	}
	return createIndex(row, column, static_cast<quintptr>(id));
}

QModelIndex SectionTreeModel::index(const SectionPath &path) const
{
	QModelIndex index;
	for (int step : path.steps) {
		index = this->index(step, 0, index);
		if (!index.isValid())
			break;
	}
	return index;
}

SectionPath SectionTreeModel::path(const QModelIndex &index) const
{
	return index.isValid() ? owners.at(static_cast<qsizetype>(index.internalId())).child(index.row())
			       : SectionPath{};
}

QModelIndex SectionTreeModel::parent(const QModelIndex &child) const
{
	return index(path(child).owner());
}

int SectionTreeModel::rowCount(const QModelIndex &parent) const
{
	if (!parent.isValid())
		return static_cast<int>(document->sections.size());

	const Section *section = sectionAt(std::as_const(*document), path(parent));
	return section ? static_cast<int>(section->children.size()) : 0;
}

int SectionTreeModel::columnCount(const QModelIndex &) const
{
	return 1;
}

QVariant SectionTreeModel::data(const QModelIndex &index, int role) const
{
	const Section *section = sectionAt(std::as_const(*document), path(index));
	if (!section)
		return QVariant();

	const auto detail = [&] {
		return describe ? describe(*section) : QString();
	};
	const auto typeName = [&] {
		return QString::fromUtf8(sectionTypeName(section->type()));
	};

	switch (role) {
	case Qt::DisplayRole:
		return section->displayLabel();
	/* A rename starts from the section's own name, or from the one it gives itself when it has none. */
	case Qt::EditRole:
		return section->label.isEmpty() ? section->displayLabel() : section->label;
	case Qt::ToolTipRole:
		return typeName();
	case TypeRole:
		return static_cast<int>(section->type());
	case DetailRole:
		return detail();
	case VisibleRole:
		return section->visible;
	case MarkerRole:
		return section->type() == SectionType::Spacer || section->type() == SectionType::Action ||
		       section->type() == SectionType::PageBreak;
	case FoldedRole:
		return section->childrenCollapsed;
	case SearchRole:
		return QStringList{section->displayLabel(), detail(), typeName()}.join(QLatin1Char('\n'));
	}
	return QVariant();
}

Qt::ItemFlags SectionTreeModel::flags(const QModelIndex &index) const
{
	/* The roll's own list takes a drop, and so does anything that holds sections. */
	const Section *section = sectionAt(std::as_const(*document), path(index));
	if (!section)
		return Qt::ItemIsDropEnabled;

	const Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable |
				    Qt::ItemIsDragEnabled;
	return section->shape.holdsSections() ? flags | Qt::ItemIsDropEnabled : flags;
}

void SectionTreeModel::reload()
{
	beginResetModel();
	endResetModel();
}

bool SectionTreeModel::canMove(const SectionPath &from, const SectionPath &owner, int at) const
{
	const Section *moved = sectionAt(std::as_const(*document), from);
	const Section *holder = sectionAt(std::as_const(*document), owner);
	if (!moved || (owner.isValid() && !(holder && holder->shape.holdsSections())))
		return false;

	if (at < 0 || at > rowCount(index(owner)))
		return false;
	if (owner.steps.mid(0, from.steps.size()) == from.steps)
		return false;
	if (owner == from.owner() && (at == from.index() || at == from.index() + 1))
		return false;

	return owner.steps.size() + levelsOf(*moved) <= kMaxSectionDepth;
}

bool SectionTreeModel::moveRows(const QModelIndex &sourceParent, int sourceRow, int count,
				const QModelIndex &destinationParent, int destinationChild)
{
	const SectionPath from = path(sourceParent).child(sourceRow);
	SectionPath landed = path(destinationParent).child(destinationChild);
	if (count != 1 || !canMove(from, landed.owner(), destinationChild))
		return false;

	/*
	 * Lifting the section out closes the gap it leaves, which moves everything after it in its
	 * container up by one -- where it is going included, when that is further along the same
	 * container or inside something that is.
	 */
	const qsizetype level = from.depth();
	if (landed.steps.size() > level && landed.steps.mid(0, level) == from.steps.mid(0, level) &&
	    landed.steps.at(level) > from.index())
		--landed.steps[level];

	if (aboutToMove)
		aboutToMove();

	beginResetModel();
	insertSection(*document, landed, takeSection(*document, from));
	endResetModel();

	if (moved)
		moved(landed);
	return true;
}

Qt::DropActions SectionTreeModel::supportedDropActions() const
{
	return Qt::MoveAction;
}

QStringList SectionTreeModel::mimeTypes() const
{
	return {kSectionMimeType};
}

QMimeData *SectionTreeModel::mimeData(const QModelIndexList &indexes) const
{
	if (indexes.isEmpty())
		return nullptr;

	QByteArray bytes;
	QDataStream stream(&bytes, QIODevice::WriteOnly);
	stream << path(indexes.first()).steps;

	auto *data = new QMimeData;
	data->setData(kSectionMimeType, bytes);
	return data;
}

bool SectionTreeModel::canDropMimeData(const QMimeData *data, Qt::DropAction, int row, int,
				       const QModelIndex &parent) const
{
	/* A drop on a container rather than between two rows goes to the end of what it holds. */
	return canMove(draggedPath(data), path(parent), row < 0 ? rowCount(parent) : row);
}

bool SectionTreeModel::dropMimeData(const QMimeData *data, Qt::DropAction, int row, int, const QModelIndex &parent)
{
	const SectionPath from = draggedPath(data);
	moveRows(index(from.owner()), from.index(), 1, parent, row < 0 ? rowCount(parent) : row);

	/*
	 * Never reported as done. The move has been made, here, and a view told a move succeeded
	 * goes on to remove the rows it dragged.
	 */
	return false;
}

} // namespace closingtime
