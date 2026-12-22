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

#include <QDialog>
#include <QVector>

#include "model/CreditsModel.hpp"
#include "util/CsvParser.hpp"

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QTableWidget;

namespace closingtime {

/*
 * Picks a delimited file, previews the parsed rows, and maps each column onto a field of
 * the target section type. The set of mappable fields is derived from the section type, so
 * a Bridged section offers a left and a right column while a logo list offers a path and a
 * height.
 */
/*
 * Reads a delimited table from a file or from an http(s) address. A Google Sheets link is read
 * through the sheet's CSV export, so the link from the address bar works as it is for a sheet
 * anyone with the link can view. A null delimiter is guessed from the text.
 */
bool readImportSource(const QString &source, QChar delimiter, CsvTable *table, QString *error);

class CsvImportDialog : public QDialog {
	Q_OBJECT

public:
	/*
	 * `rowSubtitles` is the Bridged section's own switch, which is what decides whether a row
	 * has two texts or four. It is passed rather than derived from the type because it is a
	 * property of the section being imported into, not of its type.
	 */
	explicit CsvImportDialog(SectionType targetType, bool rowSubtitles = false, QWidget *parent = nullptr,
				 const QStringList &tableHeaders = {});

	/* Where the rows came from and how each column was read: what a later re-sync is given. */
	QString source() const;
	QStringList mappingIds() const;
	bool hasHeader() const;

	/* The entries a table makes, each column read as the field `mapping` names for it. */
	static QVector<Entry> entriesFrom(const CsvTable &table, const QStringList &mapping, bool header,
					  bool skipEmpty = true);

	/* Valid once the dialog has been accepted. */
	QVector<Entry> entries() const { return imported; }
	bool replaceExisting() const;

private:
	/* A field of Entry that a CSV column can be mapped onto. */
	/*
	 * Saved by number in a section's import mapping, so new ones go at the end. `Cell` and every
	 * number after it is a column of a Table, counted from its first.
	 */
	enum class Field { Ignore, Text, SecondaryText, Subtitle, SecondarySubtitle, LogoPath, LogoHeight, Cell };

	void browse();
	void reloadFile();
	void refreshPreview();
	void rebuildMappingPanel();
	/* Re-labels the mapping rows in place, so toggling the header row keeps the mapping. */
	void updateMappingNames();
	void accept() override;

	QVector<Field> availableFields() const;
	QString fieldLabel(Field field) const;
	/* The file's own name for a column, falling back to "Column N" without a usable header. */
	QString columnName(int column) const;

	SectionType targetType;
	bool rowSubtitles = false;
	QStringList tableHeaders;

	QLineEdit *pathEdit = nullptr;
	QPushButton *browseButton = nullptr;
	QComboBox *delimiterBox = nullptr;
	QCheckBox *headerBox = nullptr;
	QCheckBox *skipEmptyBox = nullptr;
	QCheckBox *replaceBox = nullptr;
	QLabel *statusLabel = nullptr;
	QTableWidget *preview = nullptr;
	/*
	 * One row per detected column in the panel beside the preview: the column's own name from
	 * the file, and the field it will be imported as. Both vectors are indexed by column.
	 */
	QVector<QComboBox *> mapping;
	QVector<QLabel *> mappingNames;
	QWidget *mappingPanel = nullptr;
	QFormLayout *mappingLayout = nullptr;
	QScrollArea *mappingScroll = nullptr;
	QLabel *mappingEmpty = nullptr;

	CsvTable table;
	QVector<Entry> imported;
};

} // namespace closingtime
