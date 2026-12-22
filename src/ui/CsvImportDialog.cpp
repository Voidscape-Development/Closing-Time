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

#include "ui/CsvImportDialog.hpp"

#include <obs-module.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QEventLoop>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QTableWidget>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <algorithm>

namespace closingtime {

namespace {

QString moduleText(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

/* Rows beyond this are parsed and imported but not shown, to keep the dialog responsive. */
constexpr int kPreviewRowLimit = 200;

struct DelimiterOption {
	const char *labelKey;
	QChar value;
};

const DelimiterOption kDelimiters[] = {
	{"Import.Delimiter.Comma", QLatin1Char(',')},
	{"Import.Delimiter.Tab", QLatin1Char('\t')},
	{"Import.Delimiter.Semicolon", QLatin1Char(';')},
	{"Import.Delimiter.Pipe", QLatin1Char('|')},
};

} // namespace

bool readImportSource(const QString &source, QChar delimiter, CsvTable *table, QString *error)
{
	QString text;
	QUrl url(source.trimmed());
	if (url.scheme() == QLatin1String("http") || url.scheme() == QLatin1String("https")) {
		/* A sheet's own address is a page about it; its rows are at the export address beside it. */
		static const QRegularExpression sheet(QStringLiteral("^/spreadsheets/d/([^/]+)/(edit|view)?$"));
		const QRegularExpressionMatch match = sheet.match(url.path());
		if (url.host() == QLatin1String("docs.google.com") && match.hasMatch()) {
			QString gid = QUrlQuery(url.fragment()).queryItemValue(QStringLiteral("gid"));
			if (gid.isEmpty())
				gid = QUrlQuery(url).queryItemValue(QStringLiteral("gid"));
			url = QUrl(QStringLiteral("https://docs.google.com/spreadsheets/d/%1/export?format=csv%2")
					   .arg(match.captured(1),
						gid.isEmpty() ? QString() : QStringLiteral("&gid=") + gid));
		}

		QNetworkAccessManager manager;
		QNetworkRequest request(url);
		request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
				     QNetworkRequest::NoLessSafeRedirectPolicy);
		request.setTransferTimeout(15000);
		QNetworkReply *reply = manager.get(request);
		QEventLoop loop;
		QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
		loop.exec(QEventLoop::ExcludeUserInputEvents);
		reply->deleteLater();
		if (reply->error() != QNetworkReply::NoError) {
			*error = reply->errorString();
			return false;
		}
		text = QString::fromUtf8(reply->readAll());
	} else {
		QFile file(source);
		if (!file.open(QIODevice::ReadOnly)) {
			*error = file.errorString();
			return false;
		}
		text = QString::fromUtf8(file.readAll());
	}

	if (text.startsWith(QChar(0xFEFF)))
		text.remove(0, 1);
	*table = parseCsv(text, delimiter.isNull() ? guessDelimiter(text.left(64 * 1024)) : delimiter);
	return true;
}

QString CsvImportDialog::source() const
{
	return pathEdit->text().trimmed();
}

bool CsvImportDialog::hasHeader() const
{
	return headerBox->isChecked();
}

QStringList CsvImportDialog::mappingIds() const
{
	QStringList ids;
	for (const QComboBox *box : mapping)
		ids.append(QString::number(box->currentData().toInt()));
	return ids;
}

CsvImportDialog::CsvImportDialog(SectionType type, bool subtitles, QWidget *parent, const QStringList &headers)
	: QDialog(parent),
	  targetType(type),
	  rowSubtitles(subtitles),
	  tableHeaders(headers)
{
	setWindowTitle(moduleText("Import.Title"));
	setModal(true);
	resize(760, 560);

	auto *outer = new QVBoxLayout(this);

	auto *form = new QFormLayout();

	auto *fileRow = new QWidget(this);
	auto *fileLayout = new QHBoxLayout(fileRow);
	fileLayout->setContentsMargins(0, 0, 0, 0);
	pathEdit = new QLineEdit(fileRow);
	pathEdit->setPlaceholderText(moduleText("Import.File.Placeholder"));
	browseButton = new QPushButton(moduleText("Import.Browse"), fileRow);
	fileLayout->addWidget(pathEdit);
	fileLayout->addWidget(browseButton);
	form->addRow(moduleText("Import.File"), fileRow);

	delimiterBox = new QComboBox(this);
	for (const auto &option : kDelimiters)
		delimiterBox->addItem(moduleText(option.labelKey), option.value);
	form->addRow(moduleText("Import.Delimiter"), delimiterBox);

	headerBox = new QCheckBox(moduleText("Import.HasHeader"), this);
	headerBox->setChecked(true);
	form->addRow(QString(), headerBox);

	skipEmptyBox = new QCheckBox(moduleText("Import.SkipEmpty"), this);
	skipEmptyBox->setChecked(true);
	form->addRow(QString(), skipEmptyBox);

	replaceBox = new QCheckBox(moduleText("Import.Replace"), this);
	form->addRow(QString(), replaceBox);

	outer->addLayout(form);

	auto *hint = new QLabel(moduleText("Import.MappingHint"), this);
	hint->setWordWrap(true);
	outer->addWidget(hint);

	/*
	 * The mapping sits beside the preview rather than above it: a column of "name -> field"
	 * rows scrolls down as far as the file is wide, so a spreadsheet with a dozen columns
	 * needs no sideways scrolling to reach the last one, and each row is labeled with the
	 * column's own name from the file rather than a position nobody can match up by eye.
	 */
	auto *content = new QHBoxLayout();

	auto *mappingGroup = new QGroupBox(moduleText("Import.Mapping"), this);
	/* Wide enough for a field name and its combo, capped so one long header cannot take over. */
	mappingGroup->setMinimumWidth(200);
	mappingGroup->setMaximumWidth(320);
	auto *mappingGroupLayout = new QVBoxLayout(mappingGroup);

	mappingEmpty = new QLabel(moduleText("Import.NoColumns"), mappingGroup);
	mappingEmpty->setWordWrap(true);
	mappingGroupLayout->addWidget(mappingEmpty, 0, Qt::AlignTop);

	mappingScroll = new QScrollArea(mappingGroup);
	mappingScroll->setWidgetResizable(true);
	mappingScroll->setFrameShape(QFrame::NoFrame);
	mappingScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	mappingPanel = new QWidget(mappingScroll);
	mappingLayout = new QFormLayout(mappingPanel);
	mappingLayout->setContentsMargins(0, 0, 0, 0);
	/*
	 * Each name sits on its own line above its combo. The panel is narrow by design, and a
	 * header like "Role on production" is common enough that squeezing it into a label column
	 * beside the combo would clip it.
	 */
	mappingLayout->setRowWrapPolicy(QFormLayout::WrapAllRows);
	mappingLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	mappingScroll->setWidget(mappingPanel);
	mappingGroupLayout->addWidget(mappingScroll, 1);

	content->addWidget(mappingGroup);

	preview = new QTableWidget(this);
	preview->setEditTriggers(QAbstractItemView::NoEditTriggers);
	preview->verticalHeader()->setVisible(false);
	content->addWidget(preview, 1);

	outer->addLayout(content, 1);

	statusLabel = new QLabel(this);
	outer->addWidget(statusLabel);

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
	outer->addWidget(buttons);

	connect(browseButton, &QPushButton::clicked, this, &CsvImportDialog::browse);
	connect(pathEdit, &QLineEdit::editingFinished, this, &CsvImportDialog::reloadFile);
	connect(delimiterBox, &QComboBox::currentIndexChanged, this, &CsvImportDialog::reloadFile);
	connect(headerBox, &QCheckBox::toggled, this, &CsvImportDialog::refreshPreview);
	connect(buttons, &QDialogButtonBox::accepted, this, &CsvImportDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &CsvImportDialog::reject);

	/* Starts with no file, so the panel starts on its "nothing to map yet" state. */
	rebuildMappingPanel();
}

bool CsvImportDialog::replaceExisting() const
{
	return replaceBox->isChecked();
}

QVector<CsvImportDialog::Field> CsvImportDialog::availableFields() const
{
	if (targetType == SectionType::Table) {
		QVector<Field> fields{Field::Ignore};
		for (int column = 0; column < std::max<qsizetype>(1, tableHeaders.size()); ++column)
			fields.append(static_cast<Field>(static_cast<int>(Field::Cell) + column));
		return fields;
	}

	switch (targetType) {
	case SectionType::LogoList:
	case SectionType::MultiLogoList:
		return {Field::Ignore, Field::LogoPath, Field::LogoHeight};

	/* A card is a picture with a pair under it; an icon is a picture that leads a line. */
	case SectionType::CardList:
	case SectionType::MultiCardList:
		return {Field::Ignore, Field::LogoPath, Field::LogoHeight, Field::Text, Field::SecondaryText};
	case SectionType::IconList:
	case SectionType::MultiIconList:
		return {Field::Ignore, Field::LogoPath, Field::Text};

	/* A stack's four lines, in the order they are drawn. */
	case SectionType::StackedList:
	case SectionType::MultiStackedList:
		return {Field::Ignore, Field::Text, Field::SecondaryText, Field::Subtitle, Field::SecondarySubtitle};

	default:
		/* Four, when a bridged row carries a subtitle under each of its two sides. */
		if (targetType == SectionType::Bridged && rowSubtitles)
			return {Field::Ignore, Field::Text, Field::Subtitle, Field::SecondaryText,
				Field::SecondarySubtitle};

		/* Two texts per entry -- a bridged row's two sides, or a title and its subtitle. */
		if (sectionUsesSecondaryText(targetType))
			return {Field::Ignore, Field::Text, Field::SecondaryText};

		return {Field::Ignore, Field::Text};
	}
}

QString CsvImportDialog::fieldLabel(Field field) const
{
	if (const int cell = static_cast<int>(field) - static_cast<int>(Field::Cell); cell >= 0) {
		const QString header = tableHeaders.value(cell).trimmed();
		return header.isEmpty() ? moduleText("Designer.Column.Number").arg(cell + 1) : header;
	}

	const bool subtitles = sectionUsesSubtitles(targetType);

	/* A stack's columns are its lines, numbered top to bottom. */
	if (sectionStacksLines(targetType)) {
		switch (field) {
		case Field::Text:
			return moduleText("Designer.Column.Line").arg(1);
		case Field::SecondaryText:
			return moduleText("Designer.Column.Line").arg(2);
		case Field::Subtitle:
			return moduleText("Designer.Column.Line").arg(3);
		case Field::SecondarySubtitle:
			return moduleText("Designer.Column.Line").arg(4);
		default:
			break;
		}
	}
	if (sectionUsesIcons(targetType) && field == Field::LogoPath)
		return moduleText("Designer.Column.Icon");
	if (sectionUsesCards(targetType) && field == Field::LogoPath)
		return moduleText("Designer.Column.Picture");

	switch (field) {
	case Field::Text:
		if (subtitles)
			return moduleText("Designer.Column.EntryTitle");
		return targetType == SectionType::Bridged ? moduleText("Designer.Column.Left")
							  : moduleText("Designer.Column.Text");
	case Field::SecondaryText:
		return subtitles ? moduleText("Designer.Column.Subtitle") : moduleText("Designer.Column.Right");
	case Field::Subtitle:
		return moduleText("Designer.Column.LeftSubtitle");
	case Field::SecondarySubtitle:
		return moduleText("Designer.Column.RightSubtitle");
	case Field::LogoPath:
		return moduleText("Designer.Column.Logo");
	case Field::LogoHeight:
		return moduleText("Designer.Column.Height");
	case Field::Ignore:
	default:
		return moduleText("Import.Field.Ignore");
	}
}

void CsvImportDialog::browse()
{
	const QString path =
		QFileDialog::getOpenFileName(this, moduleText("Import.ChooseFile"), pathEdit->text(),
					     moduleText("Import.FileFilter") + QStringLiteral(" (*.csv *.tsv *.txt)"));
	if (path.isEmpty())
		return;

	pathEdit->setText(path);

	/*
	 * Guess the delimiter from the file's own contents so the common cases -- a comma CSV
	 * or a tab-separated export -- need no extra clicks.
	 */
	QString sample;
	if (QFile file(path); file.open(QIODevice::ReadOnly))
		sample = QString::fromUtf8(file.read(64 * 1024));

	if (!sample.isEmpty()) {
		const QChar guessed = guessDelimiter(sample);
		const int index = delimiterBox->findData(guessed);
		if (index >= 0)
			delimiterBox->setCurrentIndex(index);
	}

	reloadFile();
}

void CsvImportDialog::reloadFile()
{
	table.clear();

	const QString path = pathEdit->text();
	if (path.isEmpty()) {
		refreshPreview();
		return;
	}

	/* A file is read with the delimiter chosen here; an address has no Browse to have guessed it. */
	const bool remote = path.startsWith(QLatin1String("http"), Qt::CaseInsensitive);
	QString error;
	if (!readImportSource(path, remote ? QChar() : delimiterBox->currentData().toChar(), &table, &error)) {
		table.clear();
		statusLabel->setText(moduleText("Import.ReadFailed") + QStringLiteral(": ") + error);
	}

	rebuildMappingPanel();
	refreshPreview();
}

void CsvImportDialog::rebuildMappingPanel()
{
	/* removeRow() deletes the label and the combo it holds, so the vectors go stale with it. */
	mapping.clear();
	mappingNames.clear();
	while (mappingLayout->rowCount() > 0)
		mappingLayout->removeRow(0);

	int columnCount = 0;
	for (const QStringList &row : table)
		columnCount = std::max(columnCount, static_cast<int>(row.size()));

	const QVector<Field> fields = availableFields();

	for (int column = 0; column < columnCount; ++column) {
		auto *name = new QLabel(mappingPanel);
		name->setWordWrap(true);

		auto *box = new QComboBox(mappingPanel);
		for (Field field : fields)
			box->addItem(fieldLabel(field), static_cast<int>(field));

		/*
		 * Default mapping walks the real fields in order and then ignores the rest, which
		 * matches how people actually lay these spreadsheets out.
		 */
		box->setCurrentIndex(column + 1 < fields.size() ? column + 1 : 0);

		mappingLayout->addRow(name, box);
		mappingNames.append(name);
		mapping.append(box);

		connect(box, &QComboBox::currentIndexChanged, this, &CsvImportDialog::refreshPreview);
	}

	/* Nothing to map until a file is loaded, and an empty panel does not say why. */
	mappingEmpty->setVisible(columnCount == 0);
	mappingScroll->setVisible(columnCount > 0);

	updateMappingNames();
}

void CsvImportDialog::updateMappingNames()
{
	for (int column = 0; column < mappingNames.size(); ++column) {
		const QString name = columnName(column);
		mappingNames.at(column)->setText(name);
		/* The panel is narrow, so a name the label has to wrap is worth spelling out. */
		mappingNames.at(column)->setToolTip(name);
	}
}

QString CsvImportDialog::columnName(int column) const
{
	if (headerBox->isChecked() && !table.isEmpty() && column < table.first().size()) {
		const QString header = table.first().at(column).trimmed();
		if (!header.isEmpty())
			return header;
	}

	return QStringLiteral("%1 %2").arg(moduleText("Import.Column")).arg(column + 1);
}

void CsvImportDialog::refreshPreview()
{
	preview->clear();

	const bool hasHeader = headerBox->isChecked();
	const int firstRow = hasHeader && !table.isEmpty() ? 1 : 0;

	int columnCount = 0;
	for (const QStringList &row : table)
		columnCount = std::max(columnCount, static_cast<int>(row.size()));

	preview->setColumnCount(columnCount);

	QStringList headers;
	for (int column = 0; column < columnCount; ++column)
		headers.append(columnName(column));
	preview->setHorizontalHeaderLabels(headers);

	/* The header row moving in or out of the data renames every column of the panel too. */
	updateMappingNames();

	const int dataRows = std::max(0, static_cast<int>(table.size()) - firstRow);
	const int shown = std::min(dataRows, kPreviewRowLimit);
	preview->setRowCount(shown);

	for (int row = 0; row < shown; ++row) {
		const QStringList &source = table.at(firstRow + row);
		for (int column = 0; column < columnCount; ++column) {
			const QString value = column < source.size() ? source.at(column) : QString();
			preview->setItem(row, column, new QTableWidgetItem(value));
		}
	}

	preview->resizeColumnsToContents();

	QString status = QStringLiteral("%1 %2").arg(moduleText("Import.RowCount")).arg(dataRows);
	if (dataRows > shown)
		status += QStringLiteral(" - %1 %2").arg(moduleText("Import.PreviewLimit")).arg(shown);
	statusLabel->setText(status);
}

QVector<Entry> CsvImportDialog::entriesFrom(const CsvTable &table, const QStringList &mapping, bool header,
					    bool skipEmpty)
{
	QVector<Entry> entries;
	for (int row = header && !table.isEmpty() ? 1 : 0; row < table.size(); ++row) {
		const QStringList &source = table.at(row);

		Entry entry;
		bool hasContent = false;
		for (int column = 0; column < mapping.size() && column < source.size(); ++column) {
			const int field = mapping.at(column).toInt();
			const QString value = source.at(column).trimmed();
			if (field <= static_cast<int>(Field::Ignore))
				continue;

			/* The four texts are a row's first four cells, whatever the list calls them. */
			if (field <= static_cast<int>(Field::SecondarySubtitle))
				entry.setCell(field - static_cast<int>(Field::Text), value);
			else if (field == static_cast<int>(Field::LogoPath))
				entry.logo.path = value;
			else if (field >= static_cast<int>(Field::Cell))
				entry.setCell(field - static_cast<int>(Field::Cell), value);
			else if (const int height = value.toInt(); height > 0)
				entry.logo.maxHeight = height;

			hasContent = hasContent || !value.isEmpty();
		}

		if (!skipEmpty || hasContent)
			entries.append(entry);
	}
	return entries;
}

void CsvImportDialog::accept()
{
	imported = entriesFrom(table, mappingIds(), headerBox->isChecked(), skipEmptyBox->isChecked());
	QDialog::accept();
}

} // namespace closingtime
