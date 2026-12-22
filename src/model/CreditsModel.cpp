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

#include "model/CreditsModel.hpp"

#include "model/DividerDesigns.hpp"
#include "model/StyleLibrary.hpp"
#include "util/NaturalOrder.hpp"

#include <obs-frontend-api.h>

#include <obs.hpp>
#include <plugin-support.h>

#include <QDateTime>
#include <QFileInfo>
#include <QLocale>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

namespace closingtime {

namespace {

struct SectionTypeInfo {
	SectionType type;
	const char *id;
	const char *name;
	bool text;
	bool logos;
	bool entries;
	bool columns;
	bool subtitles;
};

/* Listed in the order the designer's "Add Section" menu presents them. */
const SectionTypeInfo kSectionTypes[] = {
	{SectionType::Title, "title", "Title", true, false, false, false, false},
	/*
	 * The subtitle variants say yes to `subtitles` without saying yes to `entries`: the flag is
	 * about a subtitle being stacked under a title, which a single heading does as much as a list
	 * of pairs does, and it is what gives `subtitleGap` and `subtitleFirst` something to act on.
	 */
	{SectionType::TitleWithSubtitle, "title_with_subtitle", "Title w/ Subtitle", true, false, false, false, true},
	{SectionType::TitleWithLogo, "title_with_logo", "Title w/ Logo", true, true, false, false, false},
	{SectionType::TitleWithSubtitleAndLogo, "title_with_subtitle_logo", "Title w/ Subtitle & Logo", true, true,
	 false, false, true},
	{SectionType::LogoTitle, "logo_title", "Logo Title", false, true, false, false, false},
	{SectionType::Header, "header", "Header", true, false, false, false, false},
	{SectionType::HeaderWithSubtitle, "header_with_subtitle", "Header w/ Subtitle", true, false, false, false,
	 true},
	{SectionType::HeaderWithLogo, "header_with_logo", "Header w/ Logo", true, true, false, false, false},
	{SectionType::HeaderWithSubtitleAndLogo, "header_with_subtitle_logo", "Header w/ Subtitle & Logo", true, true,
	 false, false, true},
	{SectionType::LogoHeader, "logo_header", "Logo Header", false, true, false, false, false},
	{SectionType::Bridged, "bridged", "Text to Text Bridged", true, false, true, false, false},
	{SectionType::TextList, "text_list", "Text List", true, false, true, false, false},
	{SectionType::TitleSubtitleList, "title_subtitle_list", "Title and Subtitle List", true, false, true, false,
	 true},
	{SectionType::LogoList, "logo_list", "Logo List", false, true, true, false, false},
	{SectionType::MultiTextList, "multi_text_list", "Multi-List of Text", true, false, true, true, false},
	{SectionType::MultiTitleSubtitleList, "multi_title_subtitle_list", "Title and Subtitle Multi-List", true, false,
	 true, true, true},
	{SectionType::MultiLogoList, "multi_logo_list", "Multi-List of Logos", false, true, true, true, false},
	/*
	 * A stack answers yes to `subtitles` because its second line *is* the subtitle of a pair --
	 * same field, same style, same `subtitleGap` -- with two more lines under it.
	 */
	{SectionType::StackedList, "stacked_list", "Stacked List", true, false, true, false, true},
	{SectionType::MultiStackedList, "multi_stacked_list", "Stacked Multi-List", true, false, true, true, true},
	/* A card is a title/subtitle pair with a picture over it, so it says yes to both. */
	{SectionType::CardList, "card_list", "Image Card List", true, true, true, false, true},
	{SectionType::MultiCardList, "multi_card_list", "Image Card Multi-List", true, true, true, true, true},
	{SectionType::IconList, "icon_list", "Icon List", true, true, true, false, false},
	{SectionType::MultiIconList, "multi_icon_list", "Icon Multi-List", true, true, true, true, false},
	/*
	 * Prose and a QR code both set text -- the paragraphs, the code's caption -- and nothing else
	 * this table asks about. The code itself is neither a logo (there is no file) nor text.
	 */
	{SectionType::Paragraph, "paragraph", "Paragraph", true, false, false, false, false},
	{SectionType::QrCode, "qr_code", "QR Code", true, false, false, false, false},
	/*
	 * Every flag is false: a divider has no section text, no section logo and no entry list.
	 * The text and the logos it can carry live in its own center stack, which is a different
	 * shape from an entry list and is edited by a table of its own -- so answering yes to any
	 * of these would hand the divider the rows and the buttons belonging to a list it does not
	 * have. What it does show is decided by type in SectionEditor::applyTypeVisibility.
	 */
	{SectionType::SectionDivider, "section_divider", "Section Divider", false, false, false, false, false},
	{SectionType::Spacer, "spacer", "Spacer", false, false, false, false, false},
	/*
	 * Every flag is false for the same reason a divider's are: a sticky block has no content of
	 * its own at all. What it holds is whole sections, each of which answers these questions for
	 * itself, so a block claiming to carry text or a list would be claiming its children's.
	 */
	{SectionType::StickyBlock, "sticky_block", "Sticky Ending Block", false, false, false, false, false},
	/* A marker with no content at all: it is the actions it runs. */
	{SectionType::Action, "action", "Action", false, false, false, false, false},
	/* Another marker, read only by a roll played as pages. */
	{SectionType::PageBreak, "page_break", "Page Break", false, false, false, false, false},
	/* Containers answer no to everything, as a sticky block does: what they hold answers for itself. */
	{SectionType::Group, "group", "Group", false, false, false, false, false},
	{SectionType::Row, "row", "Side by Side", false, false, false, false, false},
	{SectionType::Table, "table", "Table", true, false, true, false, false},
};

const SectionTypeInfo &sectionTypeInfo(SectionType type)
{
	for (const auto &info : kSectionTypes) {
		if (info.type == type)
			return info;
	}
	return kSectionTypes[0];
}

/*
 * obs_data arrays only hold objects, so every list is stored as an array of objects even
 * when a single scalar would do. These helpers keep that boilerplate in one place.
 */
void saveArray(obs_data_t *parent, const char *name, int count, void (*writer)(obs_data_t *, int, const void *),
	       const void *context)
{
	OBSDataArrayAutoRelease array = obs_data_array_create();
	for (int i = 0; i < count; ++i) {
		OBSDataAutoRelease item = obs_data_create();
		writer(item, i, context);
		obs_data_array_push_back(array, item);
	}
	obs_data_set_array(parent, name, array);
}

/* Every item of the array `name`, in order; nothing when there is no such array. */
template<typename Visit> void loadArray(obs_data_t *parent, const char *name, Visit visit)
{
	OBSDataArrayAutoRelease array = obs_data_get_array(parent, name);
	const size_t count = array ? obs_data_array_count(array) : 0;
	for (size_t i = 0; i < count; ++i) {
		OBSDataAutoRelease item = obs_data_array_item(array, i);
		visit(item.Get());
	}
}

/* A list of strings, written only when it holds any. */
void saveStrings(obs_data_t *parent, const char *name, const QStringList &values)
{
	if (values.isEmpty())
		return;
	saveArray(
		parent, name, values.size(),
		[](obs_data_t *item, int index, const void *context) {
			obs_data_set_string(item, "v",
					    static_cast<const QStringList *>(context)->at(index).toUtf8().constData());
		},
		&values);
}

QStringList loadStrings(obs_data_t *parent, const char *name)
{
	QStringList values;
	loadArray(parent, name,
		  [&](obs_data_t *item) { values.append(QString::fromUtf8(obs_data_get_string(item, "v"))); });
	return values;
}

/* A table of ids for an enum whose values count up from zero. */
template<typename T, size_t N> T enumFromId(const char *const (&ids)[N], const char *id, T fallback)
{
	for (size_t i = 0; id && i < N; ++i) {
		if (strcmp(ids[i], id) == 0)
			return static_cast<T>(i);
	}
	return fallback;
}

const char *const kEntrySortIds[] = {"none", "ascending", "descending"};
const char *const kEntrySortKeyIds[] = {"text", "last_word", "secondary"};
const char *const kSectionConditionIds[] = {"always", "has_content", "variable_set", "variable_empty"};
const char *const kTextCaseIds[] = {"mixed", "upper", "lower", "title", "small_caps"};

/* How deep the section being loaded is nested; see kMaxSectionDepth. */
thread_local int loadDepth = 0;

} // namespace

const char *sectionTypeId(SectionType type)
{
	return sectionTypeInfo(type).id;
}

SectionType sectionTypeFromId(const char *id, SectionType fallback)
{
	if (!id)
		return fallback;

	for (const auto &info : kSectionTypes) {
		if (strcmp(info.id, id) == 0)
			return info.type;
	}
	return fallback;
}

const char *sectionTypeName(SectionType type)
{
	return sectionTypeInfo(type).name;
}

const QVector<SectionType> &allSectionTypes()
{
	static const QVector<SectionType> types = [] {
		QVector<SectionType> result;
		result.reserve(static_cast<int>(std::size(kSectionTypes)));
		for (const auto &info : kSectionTypes)
			result.append(info.type);
		return result;
	}();
	return types;
}

bool sectionUsesText(SectionType type)
{
	return sectionTypeInfo(type).text;
}

bool sectionUsesLogos(SectionType type)
{
	return sectionTypeInfo(type).logos;
}

bool sectionUsesEntries(SectionType type)
{
	return sectionTypeInfo(type).entries;
}

bool sectionUsesColumns(SectionType type)
{
	return sectionTypeInfo(type).columns;
}

bool sectionUsesSubtitles(SectionType type)
{
	return sectionTypeInfo(type).subtitles;
}

bool sectionHoldsSections(SectionType type)
{
	return type == SectionType::StickyBlock || type == SectionType::Group || type == SectionType::Row;
}

const char *entrySortId(EntrySort sort)
{
	return kEntrySortIds[static_cast<int>(sort)];
}

EntrySort entrySortFromId(const char *id, EntrySort fallback)
{
	return enumFromId(kEntrySortIds, id, fallback);
}

const char *entrySortKeyId(EntrySortKey key)
{
	return kEntrySortKeyIds[static_cast<int>(key)];
}

EntrySortKey entrySortKeyFromId(const char *id, EntrySortKey fallback)
{
	return enumFromId(kEntrySortKeyIds, id, fallback);
}

const char *sectionConditionId(SectionCondition condition)
{
	return kSectionConditionIds[static_cast<int>(condition)];
}

SectionCondition sectionConditionFromId(const char *id, SectionCondition fallback)
{
	return enumFromId(kSectionConditionIds, id, fallback);
}

const char *textCaseId(TextCase textCase)
{
	return kTextCaseIds[static_cast<int>(textCase)];
}

TextCase textCaseFromId(const char *id, TextCase fallback)
{
	return enumFromId(kTextCaseIds, id, fallback);
}

QString expandMarkup(const QString &text, const QVector<Variable> &variables, bool marks)
{
	QString out;
	out.reserve(text.size());
	bool open[2] = {false, false};
	const int size = text.size();

	for (int i = 0; i < size; ++i) {
		const QChar c = text.at(i);

		if (c == QLatin1Char('\\') && i + 1 < size && QStringLiteral("\\{*").contains(text.at(i + 1))) {
			out += text.at(++i);
			continue;
		}

		const int close = c == QLatin1Char('{') ? text.indexOf(QLatin1Char('}'), i) : -1;
		if (close > i) {
			const QString name = text.mid(i + 1, close - i - 1).trimmed();
			if (name.startsWith(kIconScheme)) {
				if (marks && name.size() > kIconScheme.size()) {
					out += kMarkIconOpen + name.mid(kIconScheme.size()) + kMarkIconClose;
					i = close;
					continue;
				}
			} else {
				const auto found =
					std::find_if(variables.begin(), variables.end(), [&](const Variable &variable) {
						return variable.name.compare(name, Qt::CaseInsensitive) == 0;
					});
				if (found != variables.end()) {
					out += found->value;
					i = close;
					continue;
				}
			}
		}

		if (marks && c == QLatin1Char('*')) {
			/* Two stars toggle bold and one italic; a star with a space on the wrong side is a star. */
			const int bold = i + 1 < size && text.at(i + 1) == c ? 1 : 0;
			const int length = bold + 1;
			const bool fits = open[bold] ? (i > 0 && !text.at(i - 1).isSpace())
						     : (i + length < size && !text.at(i + length).isSpace());
			if (fits) {
				out += bold ? kMarkBold : kMarkItalic;
				open[bold] = !open[bold];
				i += bold;
				continue;
			}
		}

		out += c;
	}

	/* A toggle never closed was never markup: its stars go back as they were typed. */
	for (int bold = 0; bold < 2; ++bold) {
		const int last = open[bold] ? out.lastIndexOf(bold ? kMarkBold : kMarkItalic) : -1;
		if (last >= 0)
			out.replace(last, 1, bold ? QStringLiteral("**") : QStringLiteral("*"));
	}
	return out;
}

QVector<Variable> loadVariables(obs_data_t *settings)
{
	QVector<Variable> variables;
	loadArray(settings, "variables", [&](obs_data_t *item) {
		const QString name = QString::fromUtf8(obs_data_get_string(item, "name")).trimmed();
		if (!name.isEmpty())
			variables.append(Variable{name, QString::fromUtf8(obs_data_get_string(item, "value"))});
	});
	return variables;
}

void saveVariables(obs_data_t *settings, const QVector<Variable> &variables)
{
	saveArray(
		settings, "variables", variables.size(),
		[](obs_data_t *item, int index, const void *context) {
			const Variable &variable = static_cast<const QVector<Variable> *>(context)->at(index);
			obs_data_set_string(item, "name", variable.name.toUtf8().constData());
			obs_data_set_string(item, "value", variable.value.toUtf8().constData());
		},
		&variables);
}

QString withoutMarks(const QString &text)
{
	QString out;
	out.reserve(text.size());
	bool icon = false;
	for (const QChar c : text) {
		if (c == kMarkIconOpen || c == kMarkIconClose)
			icon = c == kMarkIconOpen;
		else if (!icon && c != kMarkBold && c != kMarkItalic)
			out += c;
	}
	return out;
}

bool sectionStacksLines(SectionType type)
{
	return type == SectionType::StackedList || type == SectionType::MultiStackedList;
}

bool sectionUsesCards(SectionType type)
{
	return type == SectionType::CardList || type == SectionType::MultiCardList;
}

bool sectionUsesIcons(SectionType type)
{
	return type == SectionType::IconList || type == SectionType::MultiIconList;
}

const char *qrErrorCorrectionId(QrErrorCorrection level)
{
	switch (level) {
	case QrErrorCorrection::Low:
		return "low";
	case QrErrorCorrection::Quartile:
		return "quartile";
	case QrErrorCorrection::High:
		return "high";
	case QrErrorCorrection::Medium:
	default:
		return "medium";
	}
}

QrErrorCorrection qrErrorCorrectionFromId(const char *id, QrErrorCorrection fallback)
{
	if (!id)
		return fallback;
	if (strcmp(id, "low") == 0)
		return QrErrorCorrection::Low;
	if (strcmp(id, "medium") == 0)
		return QrErrorCorrection::Medium;
	if (strcmp(id, "quartile") == 0)
		return QrErrorCorrection::Quartile;
	if (strcmp(id, "high") == 0)
		return QrErrorCorrection::High;
	return fallback;
}

const char *qrModuleShapeId(QrModuleShape shape)
{
	switch (shape) {
	case QrModuleShape::Rounded:
		return "rounded";
	case QrModuleShape::Dots:
		return "dots";
	case QrModuleShape::Diamond:
		return "diamond";
	case QrModuleShape::Connected:
		return "connected";
	case QrModuleShape::Square:
	default:
		return "square";
	}
}

QrModuleShape qrModuleShapeFromId(const char *id, QrModuleShape fallback)
{
	if (!id)
		return fallback;
	for (QrModuleShape shape : {QrModuleShape::Square, QrModuleShape::Rounded, QrModuleShape::Dots,
				    QrModuleShape::Diamond, QrModuleShape::Connected}) {
		if (strcmp(id, qrModuleShapeId(shape)) == 0)
			return shape;
	}
	return fallback;
}

const char *qrEyeShapeId(QrEyeShape shape)
{
	switch (shape) {
	case QrEyeShape::Rounded:
		return "rounded";
	case QrEyeShape::Circle:
		return "circle";
	case QrEyeShape::Diamond:
		return "diamond";
	case QrEyeShape::Square:
	default:
		return "square";
	}
}

QrEyeShape qrEyeShapeFromId(const char *id, QrEyeShape fallback)
{
	if (!id)
		return fallback;
	for (QrEyeShape shape : {QrEyeShape::Square, QrEyeShape::Rounded, QrEyeShape::Circle, QrEyeShape::Diamond}) {
		if (strcmp(id, qrEyeShapeId(shape)) == 0)
			return shape;
	}
	return fallback;
}

void QrDesign::save(obs_data_t *data) const
{
	obs_data_set_string(data, "module_shape", qrModuleShapeId(moduleShape));
	obs_data_set_double(data, "module_scale", moduleScale);
	obs_data_set_string(data, "eye_frame", qrEyeShapeId(eyeFrame));
	obs_data_set_string(data, "eye_pupil", qrEyeShapeId(eyePupil));
	obs_data_set_bool(data, "eye_colors", eyeColors);
	obs_data_set_int(data, "eye_frame_color", static_cast<long long>(eyeFrameColor.rgba()));
	obs_data_set_int(data, "eye_pupil_color", static_cast<long long>(eyePupilColor.rgba()));
	obs_data_set_string(data, "fill", textFillId(fill));

	OBSDataAutoRelease gradientData = obs_data_create();
	gradient.save(gradientData);
	obs_data_set_obj(data, "gradient", gradientData);

	obs_data_set_double(data, "plate_radius", plateRadius);

	OBSDataAutoRelease logoData = obs_data_create();
	logo.save(logoData);
	obs_data_set_obj(data, "logo", logoData);
	obs_data_set_double(data, "logo_size", logoSize);
	obs_data_set_bool(data, "logo_clear", logoClear);
}

void QrDesign::load(obs_data_t *data)
{
	const QrDesign defaults;

	moduleShape = qrModuleShapeFromId(obs_data_get_string(data, "module_shape"), QrModuleShape::Square);
	moduleScale = obs_data_has_user_value(data, "module_scale") ? obs_data_get_double(data, "module_scale")
								    : defaults.moduleScale;
	/* Under half a square, a module is too small for a reader to be sure of. */
	moduleScale = std::clamp(moduleScale, 0.5, 1.0);
	eyeFrame = qrEyeShapeFromId(obs_data_get_string(data, "eye_frame"), QrEyeShape::Square);
	/*
	 * A diamond frame is thin along the diagonals a reader also samples, and ZXing -- the decoder
	 * behind most Android cameras -- misses it often enough that it is a pupil shape only.
	 */
	if (eyeFrame == QrEyeShape::Diamond)
		eyeFrame = QrEyeShape::Square;
	eyePupil = qrEyeShapeFromId(obs_data_get_string(data, "eye_pupil"), QrEyeShape::Square);
	eyeColors = obs_data_get_bool(data, "eye_colors");
	eyeFrameColor = obs_data_has_user_value(data, "eye_frame_color")
				? QColor::fromRgba(static_cast<QRgb>(obs_data_get_int(data, "eye_frame_color")))
				: defaults.eyeFrameColor;
	eyePupilColor = obs_data_has_user_value(data, "eye_pupil_color")
				? QColor::fromRgba(static_cast<QRgb>(obs_data_get_int(data, "eye_pupil_color")))
				: defaults.eyePupilColor;
	fill = textFillFromId(obs_data_get_string(data, "fill"), TextFill::Solid);

	gradient = defaults.gradient;
	OBSDataAutoRelease gradientData = obs_data_get_obj(data, "gradient");
	if (gradientData)
		gradient.load(gradientData);

	plateRadius = std::clamp(obs_data_get_double(data, "plate_radius"), 0.0, 4096.0);

	logo = LogoRef{};
	OBSDataAutoRelease logoData = obs_data_get_obj(data, "logo");
	if (logoData)
		logo.load(logoData);
	logoSize = obs_data_has_user_value(data, "logo_size") ? obs_data_get_double(data, "logo_size")
							      : defaults.logoSize;
	/* Past 30 % of the width the cleared squares are more than High correction can stand in for. */
	logoSize = std::clamp(logoSize, 0.05, 0.3);
	logoClear = obs_data_has_user_value(data, "logo_clear") ? obs_data_get_bool(data, "logo_clear") : true;
}

const QVector<QrLook> &qrLooks()
{
	/*
	 * The looks people reach for in a styled code, each a module shape with eyes that suit it.
	 * Colors, gradients and a logo are left alone by a look, so picking one restyles the shapes
	 * without undoing the rest.
	 */
	static const QVector<QrLook> looks = {
		{"classic", "Classic", QrModuleShape::Square, 1.0, QrEyeShape::Square, QrEyeShape::Square, 0.0},
		{"rounded", "Rounded", QrModuleShape::Rounded, 1.0, QrEyeShape::Rounded, QrEyeShape::Rounded, 16.0},
		{"dots", "Dots", QrModuleShape::Dots, 0.9, QrEyeShape::Circle, QrEyeShape::Circle, 16.0},
		{"liquid", "Liquid", QrModuleShape::Connected, 1.0, QrEyeShape::Rounded, QrEyeShape::Circle, 24.0},
		{"soft", "Soft", QrModuleShape::Rounded, 0.8, QrEyeShape::Circle, QrEyeShape::Rounded, 16.0},
		{"diamond", "Diamond", QrModuleShape::Diamond, 1.0, QrEyeShape::Square, QrEyeShape::Diamond, 0.0},
	};
	return looks;
}

const QrLook *matchingQrLook(const QrDesign &design)
{
	for (const QrLook &look : qrLooks()) {
		if (design.moduleShape == look.moduleShape &&
		    qFuzzyCompare(design.moduleScale + 1.0, look.moduleScale + 1.0) &&
		    design.eyeFrame == look.eyeFrame && design.eyePupil == look.eyePupil &&
		    qFuzzyCompare(design.plateRadius + 1.0, look.plateRadius + 1.0))
			return &look;
	}
	return nullptr;
}

void applyQrLook(QrDesign &design, const QrLook &look)
{
	design.moduleShape = look.moduleShape;
	design.moduleScale = look.moduleScale;
	design.eyeFrame = look.eyeFrame;
	design.eyePupil = look.eyePupil;
	design.plateRadius = look.plateRadius;
}

int qrCapacityBytes(QrErrorCorrection level)
{
	/* Version 40 in byte mode, from the standard's capacity table. */
	switch (level) {
	case QrErrorCorrection::Low:
		return 2953;
	case QrErrorCorrection::Quartile:
		return 1663;
	case QrErrorCorrection::High:
		return 1273;
	case QrErrorCorrection::Medium:
	default:
		return 2331;
	}
}

void visitSections(const QVector<Section> &sections, const std::function<void(const Section &)> &visit)
{
	const std::function<void(const Section &)> walk = [&](const Section &section) {
		visit(section);
		for (const Section &child : section.children)
			walk(child);
	};
	for (const Section &section : sections)
		walk(section);
}

void visitSections(QVector<Section> &sections, const std::function<void(Section &)> &visit)
{
	const std::function<void(Section &)> walk = [&](Section &section) {
		visit(section);
		for (Section &child : section.children)
			walk(child);
	};
	for (Section &section : sections)
		walk(section);
}

bool sectionStacksSubtitles(const Section &section)
{
	/*
	 * A bridged row is the one shape whose subtitles are a choice rather than a property of the
	 * type, so it is the one that has to be asked about the section rather than about the type.
	 */
	if (section.type == SectionType::Bridged)
		return section.rowSubtitles;

	return sectionUsesSubtitles(section.type);
}

bool sectionUsesSecondaryText(SectionType type)
{
	return type == SectionType::Bridged || sectionUsesSubtitles(type);
}

QVector<BackgroundSlot> backgroundSlotsFor(SectionType type)
{
	/*
	 * Every type has a section to sit behind, including the two that draw no content of their
	 * own: a panel behind a Spacer is a band of color between two runs of credits, which is a
	 * design rather than an accident of the slot being offered.
	 */
	QVector<BackgroundSlot> used{BackgroundSlot::Section};

	/*
	 * A block is the exception, and for the same reason it takes no section box: what it holds
	 * are whole sections, each carrying every slot below in its own right. Offering them here
	 * would be a second panel for each of them with no rule for which won.
	 */
	if (sectionHoldsSections(type))
		return used;

	/* A table's rows stripe as a list's do, and its header row is its title. */
	if (type == SectionType::Table)
		return used +
		       QVector<BackgroundSlot>{BackgroundSlot::Entry, BackgroundSlot::EntryAlt, BackgroundSlot::Title};

	/* An Action section has no height, so there is nothing for any panel to be the size of. */
	if (type == SectionType::Action || type == SectionType::PageBreak)
		return {};

	if (type == SectionType::SectionDivider)
		used.append(BackgroundSlot::Divider);

	if (sectionUsesEntries(type)) {
		used.append(BackgroundSlot::Entry);
		used.append(BackgroundSlot::EntryAlt);
	}

	/*
	 * The text slots are the *lines within* a piece of content, which is why a list offers them
	 * only when its entries hold a pair. A plain Text List's line and its entry are one rectangle,
	 * and offering two names for it would be two settings that draw over each other with no rule
	 * for which won -- so a single-line list is paneled by its entry slot and that is all.
	 */
	if (sectionUsesText(type) && (!sectionUsesEntries(type) || sectionUsesSecondaryText(type))) {
		used.append(BackgroundSlot::Title);
		if (sectionUsesSecondaryText(type))
			used.append(BackgroundSlot::Subtitle);
	}

	/* A QR code is a picture as far as a card behind it goes, though it is drawn rather than loaded. */
	if (sectionUsesLogos(type) || type == SectionType::QrCode)
		used.append(BackgroundSlot::Logo);

	/*
	 * A leader is drawn by a Bridged section and by a heading whose logo is bridged across to it,
	 * and the second of those is a placement rather than a type -- so the slot is offered to every
	 * logo-carrying heading rather than only to the ones currently set that way. Offering it and
	 * drawing nothing is the same bargain every other setting here strikes when its switch is off.
	 */
	if (type == SectionType::Bridged ||
	    (sectionUsesLogos(type) && !sectionUsesCards(type) && !sectionUsesIcons(type)))
		used.append(BackgroundSlot::Bridge);

	return used;
}

SectionTypeSwitches decomposeSectionType(SectionType type)
{
	SectionTypeSwitches switches;

	switch (type) {
	case SectionType::Title:
	case SectionType::TitleWithSubtitle:
	case SectionType::TitleWithLogo:
	case SectionType::TitleWithSubtitleAndLogo:
	case SectionType::LogoTitle:
		switches.base = SectionType::Title;
		break;

	case SectionType::Header:
	case SectionType::HeaderWithSubtitle:
	case SectionType::HeaderWithLogo:
	case SectionType::HeaderWithSubtitleAndLogo:
	case SectionType::LogoHeader:
		switches.base = SectionType::Header;
		break;

	case SectionType::TextList:
	case SectionType::TitleSubtitleList:
	case SectionType::LogoList:
	case SectionType::MultiTextList:
	case SectionType::MultiTitleSubtitleList:
	case SectionType::MultiLogoList:
	case SectionType::StackedList:
	case SectionType::MultiStackedList:
	case SectionType::CardList:
	case SectionType::MultiCardList:
	case SectionType::IconList:
	case SectionType::MultiIconList:
		switches.base = SectionType::TextList;
		break;

	default:
		/* Every other type is its own base and carries no switches at all. */
		switches.base = type;
		return switches;
	}

	if (switches.base == SectionType::TextList) {
		switch (type) {
		case SectionType::TitleSubtitleList:
		case SectionType::MultiTitleSubtitleList:
			switches.content = SectionListContent::Pairs;
			break;
		case SectionType::LogoList:
		case SectionType::MultiLogoList:
			switches.content = SectionListContent::Logos;
			break;
		case SectionType::StackedList:
		case SectionType::MultiStackedList:
			switches.content = SectionListContent::Stacks;
			break;
		case SectionType::CardList:
		case SectionType::MultiCardList:
			switches.content = SectionListContent::Cards;
			break;
		case SectionType::IconList:
		case SectionType::MultiIconList:
			switches.content = SectionListContent::Icons;
			break;
		default:
			switches.content = SectionListContent::Text;
			break;
		}

		switches.multiColumn = sectionUsesColumns(type);
		return switches;
	}

	/*
	 * A heading is either a logo or words, so "logo only" is the absence of text rather than a
	 * flag of its own -- which is what keeps the two switches from ever both being on.
	 */
	switches.logoOnly = sectionUsesLogos(type) && !sectionUsesText(type);
	switches.logo = sectionUsesLogos(type) && sectionUsesText(type);
	switches.subtitle = sectionUsesSubtitles(type);

	return switches;
}

SectionType composeSectionType(const SectionTypeSwitches &switches)
{
	const bool title = switches.base == SectionType::Title;

	if (title || switches.base == SectionType::Header) {
		if (switches.logoOnly)
			return title ? SectionType::LogoTitle : SectionType::LogoHeader;
		if (switches.subtitle && switches.logo)
			return title ? SectionType::TitleWithSubtitleAndLogo : SectionType::HeaderWithSubtitleAndLogo;
		if (switches.subtitle)
			return title ? SectionType::TitleWithSubtitle : SectionType::HeaderWithSubtitle;
		if (switches.logo)
			return title ? SectionType::TitleWithLogo : SectionType::HeaderWithLogo;

		return title ? SectionType::Title : SectionType::Header;
	}

	if (switches.base == SectionType::TextList) {
		switch (switches.content) {
		case SectionListContent::Pairs:
			return switches.multiColumn ? SectionType::MultiTitleSubtitleList
						    : SectionType::TitleSubtitleList;
		case SectionListContent::Logos:
			return switches.multiColumn ? SectionType::MultiLogoList : SectionType::LogoList;
		case SectionListContent::Stacks:
			return switches.multiColumn ? SectionType::MultiStackedList : SectionType::StackedList;
		case SectionListContent::Cards:
			return switches.multiColumn ? SectionType::MultiCardList : SectionType::CardList;
		case SectionListContent::Icons:
			return switches.multiColumn ? SectionType::MultiIconList : SectionType::IconList;
		case SectionListContent::Text:
		default:
			return switches.multiColumn ? SectionType::MultiTextList : SectionType::TextList;
		}
	}

	return switches.base;
}

const char *playbackModeId(PlaybackMode mode)
{
	return mode == PlaybackMode::Pages ? "pages" : "scroll";
}

PlaybackMode playbackModeFromId(const char *id, PlaybackMode fallback)
{
	if (!id)
		return fallback;
	if (strcmp(id, "pages") == 0)
		return PlaybackMode::Pages;
	if (strcmp(id, "scroll") == 0)
		return PlaybackMode::Scroll;
	return fallback;
}

const char *pageTransitionId(PageTransition transition)
{
	switch (transition) {
	case PageTransition::Cut:
		return "cut";
	case PageTransition::Crossfade:
		return "crossfade";
	case PageTransition::Slide:
		return "slide";
	case PageTransition::Fade:
	default:
		return "fade";
	}
}

PageTransition pageTransitionFromId(const char *id, PageTransition fallback)
{
	if (!id)
		return fallback;
	for (PageTransition transition :
	     {PageTransition::Cut, PageTransition::Fade, PageTransition::Crossfade, PageTransition::Slide}) {
		if (strcmp(id, pageTransitionId(transition)) == 0)
			return transition;
	}
	return fallback;
}

const char *stickyAnchorId(StickyAnchor anchor)
{
	switch (anchor) {
	case StickyAnchor::Top:
		return "top";
	case StickyAnchor::Bottom:
		return "bottom";
	case StickyAnchor::Center:
	default:
		return "center";
	}
}

StickyAnchor stickyAnchorFromId(const char *id, StickyAnchor fallback)
{
	if (!id)
		return fallback;
	if (strcmp(id, "top") == 0)
		return StickyAnchor::Top;
	if (strcmp(id, "bottom") == 0)
		return StickyAnchor::Bottom;
	if (strcmp(id, "center") == 0)
		return StickyAnchor::Center;
	return fallback;
}

double stickyAnchorFraction(StickyAnchor anchor)
{
	switch (anchor) {
	case StickyAnchor::Top:
		return 0.0;
	case StickyAnchor::Bottom:
		return 1.0;
	case StickyAnchor::Center:
	default:
		return 0.5;
	}
}

const char *stickyEntranceId(StickyEntrance entrance)
{
	switch (entrance) {
	case StickyEntrance::AfterRoll:
		return "after_roll";
	case StickyEntrance::WithRoll:
	default:
		return "with_roll";
	}
}

StickyEntrance stickyEntranceFromId(const char *id, StickyEntrance fallback)
{
	if (!id)
		return fallback;
	if (strcmp(id, "after_roll") == 0)
		return StickyEntrance::AfterRoll;
	if (strcmp(id, "with_roll") == 0)
		return StickyEntrance::WithRoll;
	return fallback;
}

bool stickyEntranceWaitsForRoll(StickyEntrance entrance)
{
	return entrance == StickyEntrance::AfterRoll;
}

const char *stickyReleaseId(StickyRelease release)
{
	switch (release) {
	case StickyRelease::ResumeThenEnd:
		return "resume_then_end";
	case StickyRelease::ResumeEndAtHold:
		return "resume_end_at_hold";
	case StickyRelease::ResumeOnly:
		return "resume_only";
	case StickyRelease::EndAtHold:
	default:
		return "end_at_hold";
	}
}

StickyRelease stickyReleaseFromId(const char *id, StickyRelease fallback)
{
	if (!id)
		return fallback;
	if (strcmp(id, "resume_then_end") == 0)
		return StickyRelease::ResumeThenEnd;
	if (strcmp(id, "resume_end_at_hold") == 0)
		return StickyRelease::ResumeEndAtHold;
	if (strcmp(id, "resume_only") == 0)
		return StickyRelease::ResumeOnly;
	if (strcmp(id, "end_at_hold") == 0)
		return StickyRelease::EndAtHold;
	return fallback;
}

bool stickyReleaseResumes(StickyRelease release)
{
	return release != StickyRelease::EndAtHold;
}

bool stickyReleaseEndsAtHold(StickyRelease release)
{
	return release == StickyRelease::EndAtHold || release == StickyRelease::ResumeEndAtHold;
}

bool stickyReleaseEndsAtExit(StickyRelease release)
{
	return release == StickyRelease::ResumeThenEnd;
}

const char *hAlignId(HAlign align)
{
	switch (align) {
	case HAlign::Left:
		return "left";
	case HAlign::Right:
		return "right";
	case HAlign::Center:
	default:
		return "center";
	}
}

HAlign hAlignFromId(const char *id, HAlign fallback)
{
	if (!id)
		return fallback;
	if (strcmp(id, "left") == 0)
		return HAlign::Left;
	if (strcmp(id, "right") == 0)
		return HAlign::Right;
	if (strcmp(id, "center") == 0)
		return HAlign::Center;
	return fallback;
}

const char *logoSideId(LogoSide side)
{
	return side == LogoSide::Right ? "right" : "left";
}

LogoSide logoSideFromId(const char *id, LogoSide fallback)
{
	if (!id)
		return fallback;
	if (strcmp(id, "right") == 0)
		return LogoSide::Right;
	if (strcmp(id, "left") == 0)
		return LogoSide::Left;
	return fallback;
}

const char *logoPlacementId(LogoPlacement placement)
{
	switch (placement) {
	case LogoPlacement::Hug:
		return "hug";
	case LogoPlacement::Bridged:
		return "bridged";
	case LogoPlacement::Edge:
	default:
		return "edge";
	}
}

LogoPlacement logoPlacementFromId(const char *id, LogoPlacement fallback)
{
	if (!id)
		return fallback;
	if (strcmp(id, "hug") == 0)
		return LogoPlacement::Hug;
	if (strcmp(id, "bridged") == 0)
		return LogoPlacement::Bridged;
	if (strcmp(id, "edge") == 0)
		return LogoPlacement::Edge;
	return fallback;
}

const char *bridgeFillId(BridgeFill fill)
{
	switch (fill) {
	case BridgeFill::Repeat:
		return "repeat";
	case BridgeFill::Stretch:
		return "stretch";
	case BridgeFill::Fixed:
	default:
		return "fixed";
	}
}

BridgeFill bridgeFillFromId(const char *id, BridgeFill fallback)
{
	if (!id)
		return fallback;
	if (strcmp(id, "repeat") == 0)
		return BridgeFill::Repeat;
	if (strcmp(id, "stretch") == 0)
		return BridgeFill::Stretch;
	if (strcmp(id, "fixed") == 0)
		return BridgeFill::Fixed;
	return fallback;
}

const char *bridgeSizingId(BridgeSizing sizing)
{
	return sizing == BridgeSizing::Natural ? "natural" : "split";
}

BridgeSizing bridgeSizingFromId(const char *id, BridgeSizing fallback)
{
	if (!id)
		return fallback;
	if (strcmp(id, "natural") == 0)
		return BridgeSizing::Natural;
	if (strcmp(id, "split") == 0)
		return BridgeSizing::Split;
	return fallback;
}

BridgeFill effectiveBridgeFill(const Section &section)
{
	/*
	 * An empty bridge has nothing to cover a gap with, so the three fills would differ only in
	 * how they measure the text columns -- invisibly, from a control whose name promises
	 * something visible. Fixed is the one that behaves the way an empty gap reads: the minimum
	 * is reserved between the two columns and the split divides what is left of them.
	 */
	return bridgeTypeIsEmpty(section.bridgeType) ? BridgeFill::Fixed : section.bridgeFill;
}

const char *textFillId(TextFill fill)
{
	switch (fill) {
	case TextFill::LinearGradient:
		return "linear_gradient";
	case TextFill::RadialGradient:
		return "radial_gradient";
	case TextFill::Solid:
	default:
		return "solid";
	}
}

TextFill textFillFromId(const char *id, TextFill fallback)
{
	if (!id)
		return fallback;
	if (strcmp(id, "solid") == 0)
		return TextFill::Solid;
	if (strcmp(id, "linear_gradient") == 0)
		return TextFill::LinearGradient;
	if (strcmp(id, "radial_gradient") == 0)
		return TextFill::RadialGradient;
	return fallback;
}

bool TextStyle::hasEffects() const
{
	return fill != TextFill::Solid || outline.enabled || shadow.enabled;
}

double TextStyle::effectBleed() const
{
	double bleed = 0.0;

	if (outline.enabled)
		bleed = std::max(bleed, outline.width);

	if (shadow.enabled) {
		const double reach = std::max(std::abs(shadow.offsetX), std::abs(shadow.offsetY)) + shadow.blur;
		/* The shadow carries the outline out with it, since it is cast by both together. */
		bleed = std::max(bleed, reach + (outline.enabled ? outline.width : 0.0));
	}

	return bleed;
}

void TextStyle::save(obs_data_t *data) const
{
	obs_data_set_string(data, "family", family.toUtf8().constData());
	obs_data_set_string(data, "style_name", styleName.toUtf8().constData());
	obs_data_set_int(data, "pixel_size", pixelSize);
	/*
	 * Written beside the face name rather than instead of it. They are what the roll falls back
	 * to on a machine that does not have that exact face, and they are also what a reader older
	 * than the picker sees -- which is the whole of what it sees, so a bold face has to leave
	 * `bold` true behind it.
	 */
	obs_data_set_bool(data, "bold", bold);
	obs_data_set_bool(data, "italic", italic);
	obs_data_set_bool(data, "underline", underline);
	obs_data_set_bool(data, "strikeout", strikeOut);
	obs_data_set_int(data, "color", static_cast<long long>(color.rgba()));
	obs_data_set_string(data, "align", hAlignId(align));
	obs_data_set_double(data, "line_spacing", lineSpacing);
	obs_data_set_double(data, "letter_spacing", letterSpacing);
	obs_data_set_string(data, "text_case", textCaseId(textCase));
	obs_data_set_bool(data, "shrink_to_fit", shrinkToFit);
	obs_data_set_string(data, "fill", textFillId(fill));

	OBSDataAutoRelease gradientData = obs_data_create();
	gradient.save(gradientData);
	obs_data_set_obj(data, "gradient", gradientData);

	OBSDataAutoRelease outlineData = obs_data_create();
	obs_data_set_bool(outlineData, "enabled", outline.enabled);
	obs_data_set_double(outlineData, "width", outline.width);
	obs_data_set_int(outlineData, "color", static_cast<long long>(outline.color.rgba()));
	obs_data_set_obj(data, "outline", outlineData);

	OBSDataAutoRelease shadowData = obs_data_create();
	obs_data_set_bool(shadowData, "enabled", shadow.enabled);
	obs_data_set_double(shadowData, "offset_x", shadow.offsetX);
	obs_data_set_double(shadowData, "offset_y", shadow.offsetY);
	obs_data_set_double(shadowData, "blur", shadow.blur);
	obs_data_set_int(shadowData, "color", static_cast<long long>(shadow.color.rgba()));
	obs_data_set_obj(data, "shadow", shadowData);
}

void TextStyle::load(obs_data_t *data)
{
	family = QString::fromUtf8(obs_data_get_string(data, "family"));
	if (family.isEmpty())
		family = QStringLiteral("Sans Serif");

	/*
	 * Absent in every document written before the font picker existed, where the family's own
	 * default face was the only one a style could name. Empty is exactly that, so there is
	 * nothing to migrate: the bold and italic flags below carry those styles as they always did.
	 */
	styleName = QString::fromUtf8(obs_data_get_string(data, "style_name"));

	pixelSize = static_cast<int>(obs_data_get_int(data, "pixel_size"));
	if (pixelSize <= 0)
		pixelSize = 32;

	bold = obs_data_get_bool(data, "bold");
	italic = obs_data_get_bool(data, "italic");
	underline = obs_data_get_bool(data, "underline");
	strikeOut = obs_data_get_bool(data, "strikeout");
	color = QColor::fromRgba(static_cast<QRgb>(obs_data_get_int(data, "color")));
	align = hAlignFromId(obs_data_get_string(data, "align"), HAlign::Center);

	lineSpacing = obs_data_get_double(data, "line_spacing");
	if (lineSpacing <= 0.0)
		lineSpacing = 1.0;

	/* Absent before typography options existed, and absent reads as none of them. */
	letterSpacing = std::clamp(obs_data_get_double(data, "letter_spacing"), -64.0, 512.0);
	textCase = textCaseFromId(obs_data_get_string(data, "text_case"));
	shrinkToFit = obs_data_get_bool(data, "shrink_to_fit");

	/* Absent in documents written before fills existed, which were all solid color. */
	fill = textFillFromId(obs_data_get_string(data, "fill"), TextFill::Solid);

	OBSDataAutoRelease gradientData = obs_data_get_obj(data, "gradient");
	if (gradientData)
		gradient.load(gradientData);

	OBSDataAutoRelease outlineData = obs_data_get_obj(data, "outline");
	if (outlineData) {
		outline.enabled = obs_data_get_bool(outlineData, "enabled");
		outline.width = std::max(0.0, obs_data_get_double(outlineData, "width"));
		outline.color = QColor::fromRgba(static_cast<QRgb>(obs_data_get_int(outlineData, "color")));
	}

	OBSDataAutoRelease shadowData = obs_data_get_obj(data, "shadow");
	if (shadowData) {
		shadow.enabled = obs_data_get_bool(shadowData, "enabled");
		shadow.offsetX = obs_data_get_double(shadowData, "offset_x");
		shadow.offsetY = obs_data_get_double(shadowData, "offset_y");
		shadow.blur = std::max(0.0, obs_data_get_double(shadowData, "blur"));
		shadow.color = QColor::fromRgba(static_cast<QRgb>(obs_data_get_int(shadowData, "color")));
	}
}

void TextStyle::defaults(obs_data_t *data, int pixelSize, bool bold)
{
	obs_data_set_default_string(data, "family", "Sans Serif");
	obs_data_set_default_string(data, "style_name", "");
	obs_data_set_default_int(data, "pixel_size", pixelSize);
	obs_data_set_default_bool(data, "bold", bold);
	obs_data_set_default_bool(data, "italic", false);
	obs_data_set_default_bool(data, "underline", false);
	obs_data_set_default_bool(data, "strikeout", false);
	obs_data_set_default_int(data, "color", static_cast<long long>(qRgba(255, 255, 255, 255)));
	obs_data_set_default_string(data, "align", "center");
	obs_data_set_default_double(data, "line_spacing", 1.0);
	obs_data_set_default_string(data, "fill", textFillId(TextFill::Solid));
}

void StylePreset::save(obs_data_t *data) const
{
	obs_data_set_string(data, "name", name.toUtf8().constData());
	obs_data_set_bool(data, "linked", linked);

	OBSDataAutoRelease styleData = obs_data_create();
	style.save(styleData);
	obs_data_set_obj(data, "style", styleData);
}

void StylePreset::load(obs_data_t *data)
{
	name = QString::fromUtf8(obs_data_get_string(data, "name"));
	/* Absent in a document written before the library existed, which is exactly a local preset. */
	linked = obs_data_get_bool(data, "linked");

	OBSDataAutoRelease styleData = obs_data_get_obj(data, "style");
	if (styleData)
		style.load(styleData);
}

void LogoPlayback::save(obs_data_t *data) const
{
	obs_data_set_bool(data, "loop", loop);
	obs_data_set_bool(data, "start_on_enter", startOnEnter);
	obs_data_set_double(data, "speed", speed);
	obs_data_set_bool(data, "animated_shadow", animatedShadow);
}

void LogoPlayback::load(obs_data_t *data)
{
	/*
	 * Defaulted rather than read straight, so a logo saved before any of this existed loads as
	 * a looping animation at its native rate rather than as one frozen on its first frame.
	 */
	obs_data_set_default_bool(data, "loop", true);
	obs_data_set_default_double(data, "speed", 1.0);

	loop = obs_data_get_bool(data, "loop");
	startOnEnter = obs_data_get_bool(data, "start_on_enter");
	speed = std::clamp(obs_data_get_double(data, "speed"), kMinLogoSpeed, kMaxLogoSpeed);
	animatedShadow = obs_data_get_bool(data, "animated_shadow");
}

void LogoRef::save(obs_data_t *data) const
{
	obs_data_set_string(data, "path", path.toUtf8().constData());
	obs_data_set_int(data, "max_height", maxHeight);

	OBSDataAutoRelease playbackData = obs_data_create();
	playback.save(playbackData);
	obs_data_set_obj(data, "playback", playbackData);
}

void LogoRef::load(obs_data_t *data)
{
	path = QString::fromUtf8(obs_data_get_string(data, "path"));
	maxHeight = static_cast<int>(obs_data_get_int(data, "max_height"));
	if (maxHeight <= 0)
		maxHeight = 96;

	playback = LogoPlayback();
	OBSDataAutoRelease playbackData = obs_data_get_obj(data, "playback");
	if (playbackData)
		playback.load(playbackData);
}

void Entry::save(obs_data_t *data) const
{
	obs_data_set_string(data, "text", text.toUtf8().constData());
	obs_data_set_string(data, "secondary_text", secondaryText.toUtf8().constData());
	obs_data_set_string(data, "subtitle", subtitle.toUtf8().constData());
	obs_data_set_string(data, "secondary_subtitle", secondarySubtitle.toUtf8().constData());
	obs_data_set_int(data, "indent", indent);
	saveStrings(data, "extra", extra);

	OBSDataAutoRelease logoData = obs_data_create();
	logo.save(logoData);
	obs_data_set_obj(data, "logo", logoData);
}

const QString &Entry::cell(int column) const
{
	static const QString none;
	const QString *const texts[] = {&text, &secondaryText, &subtitle, &secondarySubtitle};
	if (column >= 0 && column < kStackLines)
		return *texts[column];
	return column >= 0 && column - kStackLines < extra.size() ? extra.at(column - kStackLines) : none;
}

void Entry::setCell(int column, const QString &value)
{
	QString *const texts[] = {&text, &secondaryText, &subtitle, &secondarySubtitle};
	if (column < 0 || column >= kMaxTableColumns)
		return;
	if (column < kStackLines) {
		*texts[column] = value;
		return;
	}
	while (extra.size() <= column - kStackLines)
		extra.append(QString());
	extra[column - kStackLines] = value;
}

void Entry::load(obs_data_t *data)
{
	text = QString::fromUtf8(obs_data_get_string(data, "text"));
	secondaryText = QString::fromUtf8(obs_data_get_string(data, "secondary_text"));
	/* Absent in every entry written before bridged rows could carry them, and an absent
	 * subtitle is an empty one: nothing is drawn and nothing has to be migrated. */
	subtitle = QString::fromUtf8(obs_data_get_string(data, "subtitle"));
	secondarySubtitle = QString::fromUtf8(obs_data_get_string(data, "secondary_subtitle"));
	/* Absent from anything written before entries could be tabbed, which read as flush. */
	indent = static_cast<int>(obs_data_get_int(data, "indent"));
	extra = loadStrings(data, "extra").mid(0, kMaxTableColumns - kStackLines);

	OBSDataAutoRelease logoData = obs_data_get_obj(data, "logo");
	if (logoData)
		logo.load(logoData);
}

const BackgroundPanel &Section::background(BackgroundSlot slot) const
{
	for (const SectionBackground &entry : backgrounds) {
		if (entry.slot == slot)
			return entry.panel;
	}

	/*
	 * A panel that draws nothing, shared by every slot that has not been given one. Returned by
	 * reference so a caller can hold on to it exactly as it holds on to a real one, which is what
	 * lets every paint site read a slot without first asking whether it is there.
	 */
	static const BackgroundPanel none;
	return none;
}

QString Section::backgroundPresetName(BackgroundSlot slot) const
{
	for (const SectionBackground &entry : backgrounds) {
		if (entry.slot == slot)
			return entry.presetName;
	}
	return QString();
}

bool Section::hasBackground(BackgroundSlot slot) const
{
	return std::any_of(backgrounds.cbegin(), backgrounds.cend(),
			   [slot](const SectionBackground &entry) { return entry.slot == slot; });
}

SectionBackground &Section::backgroundEntry(BackgroundSlot slot)
{
	for (SectionBackground &entry : backgrounds) {
		if (entry.slot == slot)
			return entry;
	}

	backgrounds.append(SectionBackground{slot, BackgroundPanel(), QString()});
	return backgrounds.last();
}

void Section::clearBackground(BackgroundSlot slot)
{
	for (int i = 0; i < backgrounds.size(); ++i) {
		if (backgrounds.at(i).slot == slot) {
			backgrounds.removeAt(i);
			return;
		}
	}
}

void Section::save(obs_data_t *data) const
{
	obs_data_set_string(data, "type", sectionTypeId(type));
	obs_data_set_string(data, "label", label.toUtf8().constData());
	obs_data_set_string(data, "text", text.toUtf8().constData());
	obs_data_set_string(data, "secondary_text", secondaryText.toUtf8().constData());
	obs_data_set_string(data, "logo_side", logoSideId(logoSide));
	obs_data_set_string(data, "logo_placement", logoPlacementId(logoPlacement));
	obs_data_set_int(data, "logo_gap", logoGap);
	obs_data_set_string(data, "bridge_type", bridgeTypeId(bridgeType));
	obs_data_set_string(data, "bridge", bridge.toUtf8().constData());
	obs_data_set_string(data, "bridge_svg", bridgeSvg.toUtf8().constData());
	obs_data_set_double(data, "bridge_thickness", bridgeThickness);
	obs_data_set_double(data, "bridge_offset", bridgeOffset);
	obs_data_set_double(data, "bridge_gap", bridgeGap);
	obs_data_set_double(data, "bridge_min_gap", bridgeMinGap);
	obs_data_set_bool(data, "bridge_tint", bridgeTint);
	obs_data_set_string(data, "bridge_fill", bridgeFillId(bridgeFill));
	obs_data_set_string(data, "bridge_sizing", bridgeSizingId(bridgeSizing));
	obs_data_set_double(data, "bridge_split", bridgeSplit);
	obs_data_set_string(data, "bridge_row_align", hAlignId(bridgeRowAlign));
	obs_data_set_bool(data, "bridge_span_empty", bridgeSpanEmpty);
	obs_data_set_bool(data, "row_subtitles", rowSubtitles);
	/*
	 * Under one object of its own, which is how an older reader tells a divider in the new shape
	 * from one written with the fixed slots: see Divider::fromLegacy.
	 */
	{
		OBSDataAutoRelease dividerData = obs_data_create();
		divider.save(dividerData);
		obs_data_set_obj(data, "divider", dividerData);
	}
	if (!tableColumns.isEmpty()) {
		saveArray(
			data, "table_columns", tableColumns.size(),
			[](obs_data_t *item, int index, const void *context) {
				const TableColumn &column =
					static_cast<const QVector<TableColumn> *>(context)->at(index);
				obs_data_set_string(item, "header", column.header.toUtf8().constData());
				obs_data_set_string(item, "align", hAlignId(column.align));
				obs_data_set_double(item, "weight", column.weight);
			},
			&tableColumns);
	}
	obs_data_set_bool(data, "table_header", tableHeader);
	obs_data_set_string(data, "entry_sort", entrySortId(entrySort));
	obs_data_set_string(data, "entry_sort_key", entrySortKeyId(entrySortKey));
	obs_data_set_bool(data, "dedupe_entries", dedupeEntries);
	obs_data_set_bool(data, "balance_columns", balanceColumns);
	obs_data_set_string(data, "import_source", importSource.toUtf8().constData());
	saveStrings(data, "import_mapping", importMapping);
	obs_data_set_bool(data, "import_header", importHeader);
	obs_data_set_string(data, "cell_align", stickyAnchorId(cellAlign));
	obs_data_set_string(data, "condition", sectionConditionId(condition));
	obs_data_set_string(data, "condition_variable", conditionVariable.toUtf8().constData());

	obs_data_set_int(data, "columns", columns);
	obs_data_set_int(data, "column_gap", columnGap);
	obs_data_set_int(data, "entry_gap", entryGap);
	obs_data_set_int(data, "subtitle_gap", subtitleGap);
	obs_data_set_bool(data, "subtitle_first", subtitleFirst);
	obs_data_set_bool(data, "fill_across", fillAcross);
	obs_data_set_int(data, "padding_top", paddingTop);
	obs_data_set_int(data, "padding_bottom", paddingBottom);
	obs_data_set_int(data, "margin_x", marginX);
	obs_data_set_int(data, "content_offset_x", contentOffsetX);
	obs_data_set_int(data, "indent_step", indentStep);
	obs_data_set_double(data, "section_width", sectionWidth);
	obs_data_set_string(data, "section_align", hAlignId(sectionAlign));
	obs_data_set_int(data, "spacer_height", spacerHeight);
	obs_data_set_int(data, "paragraph_gap", paragraphGap);
	obs_data_set_bool(data, "justify_text", justifyText);
	obs_data_set_string(data, "qr_text", qrText.toUtf8().constData());
	obs_data_set_int(data, "qr_size", qrSize);
	obs_data_set_int(data, "qr_quiet_zone", qrQuietZone);
	obs_data_set_string(data, "qr_error_correction", qrErrorCorrectionId(qrErrorCorrection));
	obs_data_set_int(data, "qr_foreground", static_cast<long long>(qrForeground.rgba()));
	obs_data_set_int(data, "qr_background", static_cast<long long>(qrBackground.rgba()));
	obs_data_set_double(data, "icon_scale", iconScale);
	{
		OBSDataAutoRelease designData = obs_data_create();
		qrDesign.save(designData);
		obs_data_set_obj(data, "qr_design", designData);
	}
	obs_data_set_string(data, "sticky_entrance", stickyEntranceId(stickyEntrance));
	obs_data_set_double(data, "sticky_fade_in", stickyFadeIn);
	obs_data_set_string(data, "sticky_anchor", stickyAnchorId(stickyAnchor));
	obs_data_set_double(data, "sticky_canvas_position", stickyCanvasPosition);
	obs_data_set_double(data, "sticky_offset", stickyOffset);
	obs_data_set_double(data, "sticky_hold", stickyHold);
	obs_data_set_bool(data, "sticky_hold_forever", stickyHoldForever);
	obs_data_set_string(data, "sticky_release", stickyReleaseId(stickyRelease));
	obs_data_set_double(data, "action_line", actionLine);
	/* Written only when there are any, for the same reason a block's children are. */
	if (!actions.isEmpty()) {
		saveArray(
			data, "actions", actions.size(),
			[](obs_data_t *item, int index, const void *context) {
				static_cast<const QVector<EndingActionConfig> *>(context)->at(index).save(item, "");
			},
			&actions);
	}
	obs_data_set_bool(data, "visible", visible);
	obs_data_set_bool(data, "use_secondary_style", useSecondaryStyle);
	obs_data_set_bool(data, "use_bridge_style", useBridgeStyle);
	obs_data_set_string(data, "style_preset", stylePresetName.toUtf8().constData());
	obs_data_set_string(data, "secondary_style_preset", secondaryStylePresetName.toUtf8().constData());
	obs_data_set_string(data, "bridge_style_preset", bridgeStylePresetName.toUtf8().constData());
	obs_data_set_string(data, "row_subtitle_style_preset", rowSubtitleStylePresetName.toUtf8().constData());
	obs_data_set_string(data, "row_secondary_subtitle_style_preset",
			    rowSecondarySubtitleStylePresetName.toUtf8().constData());

	OBSDataAutoRelease logoData = obs_data_create();
	logo.save(logoData);
	obs_data_set_obj(data, "logo", logoData);

	OBSDataAutoRelease styleData = obs_data_create();
	style.save(styleData);
	obs_data_set_obj(data, "style", styleData);

	OBSDataAutoRelease secondaryData = obs_data_create();
	secondaryStyle.save(secondaryData);
	obs_data_set_obj(data, "secondary_style", secondaryData);

	OBSDataAutoRelease bridgeStyleData = obs_data_create();
	bridgeStyle.save(bridgeStyleData);
	obs_data_set_obj(data, "bridge_style", bridgeStyleData);

	OBSDataAutoRelease rowSubtitleStyleData = obs_data_create();
	rowSubtitleStyle.save(rowSubtitleStyleData);
	obs_data_set_obj(data, "row_subtitle_style", rowSubtitleStyleData);

	OBSDataAutoRelease rowSecondarySubtitleStyleData = obs_data_create();
	rowSecondarySubtitleStyle.save(rowSecondarySubtitleStyleData);
	obs_data_set_obj(data, "row_secondary_subtitle_style", rowSecondarySubtitleStyleData);

	saveArray(
		data, "entries", entries.size(),
		[](obs_data_t *item, int index, const void *context) {
			static_cast<const QVector<Entry> *>(context)->at(index).save(item);
		},
		&entries);

	/*
	 * Written only when there are any, for the same reason the children are: a section with no
	 * panels is every section in every roll written before panels existed, and an empty array
	 * apiece would grow every one of those scene collections for nothing.
	 */
	if (!backgrounds.isEmpty()) {
		saveArray(
			data, "backgrounds", backgrounds.size(),
			[](obs_data_t *item, int index, const void *context) {
				static_cast<const QVector<SectionBackground> *>(context)->at(index).save(item);
			},
			&backgrounds);
	}

	/*
	 * A container's children are sections, saved by the very same call that saved this one.
	 *
	 * Written only when there are any: every other section in every document would otherwise
	 * carry an empty array it has no use for, in settings that are rewritten on every save and
	 * read back on every load.
	 */
	if (!children.empty()) {
		saveArray(
			data, "children", static_cast<int>(children.size()),
			[](obs_data_t *item, int index, const void *context) {
				static_cast<const std::vector<Section> *>(context)
					->at(static_cast<size_t>(index))
					.save(item);
			},
			&children);
	}
}

void Section::load(obs_data_t *data)
{
	type = sectionTypeFromId(obs_data_get_string(data, "type"), SectionType::Title);
	label = QString::fromUtf8(obs_data_get_string(data, "label"));
	text = QString::fromUtf8(obs_data_get_string(data, "text"));
	/* Absent in every document written before the subtitle headings existed, none of which had a
	 * second line to carry -- and an empty one draws nothing, so there is no fallback to pick. */
	secondaryText = QString::fromUtf8(obs_data_get_string(data, "secondary_text"));
	logoSide = logoSideFromId(obs_data_get_string(data, "logo_side"), LogoSide::Left);
	/* Documents written before this setting existed were laid out against Edge. */
	logoPlacement = logoPlacementFromId(obs_data_get_string(data, "logo_placement"), LogoPlacement::Edge);
	logoGap = static_cast<int>(obs_data_get_int(data, "logo_gap"));
	/* Documents written before the art types existed carried a string bridge and nothing else. */
	bridgeType = bridgeTypeFromId(obs_data_get_string(data, "bridge_type"), BridgeType::Text);
	bridge = QString::fromUtf8(obs_data_get_string(data, "bridge"));
	bridgeSvg = QString::fromUtf8(obs_data_get_string(data, "bridge_svg"));
	bridgeOffset = obs_data_get_double(data, "bridge_offset");
	/*
	 * 0 is a legitimate gap -- art running right up to the words -- so a missing key has to be
	 * told apart from a stored zero. Absent, it takes the same default a new section gets, so
	 * a document that predates the art types is not handed a worse one on switching to it.
	 */
	bridgeGap = obs_data_has_user_value(data, "bridge_gap") ? obs_data_get_double(data, "bridge_gap") : 8.0;
	bridgeGap = std::max(0.0, bridgeGap);
	/*
	 * Nor is a zero minimum gap absurd -- two columns set hard against each other is a layout,
	 * if an unusual one -- so this is read the same careful way, and a document written before
	 * the empty bridge existed gets the default rather than a gap of nothing.
	 */
	bridgeMinGap = obs_data_has_user_value(data, "bridge_min_gap") ? obs_data_get_double(data, "bridge_min_gap")
								       : 24.0;
	bridgeMinGap = std::max(0.0, bridgeMinGap);
	/* A thickness of zero would draw nothing at all, which no document ever means. */
	bridgeThickness = obs_data_get_double(data, "bridge_thickness");
	if (bridgeThickness <= 0.0)
		bridgeThickness = 4.0;
	/* Absent in documents that predate custom art, whose built-in tiles are tinted regardless. */
	bridgeTint = obs_data_has_user_value(data, "bridge_tint") ? obs_data_get_bool(data, "bridge_tint") : true;
	bridgeFill = bridgeFillFromId(obs_data_get_string(data, "bridge_fill"), BridgeFill::Fixed);
	bridgeSizing = bridgeSizingFromId(obs_data_get_string(data, "bridge_sizing"), BridgeSizing::Split);
	bridgeRowAlign = hAlignFromId(obs_data_get_string(data, "bridge_row_align"), HAlign::Center);
	bridgeSpanEmpty = obs_data_get_bool(data, "bridge_span_empty");
	/* Off in every document written before a bridged row could carry subtitles, which is also
	 * what an entry with nothing in either subtitle draws. */
	rowSubtitles = obs_data_get_bool(data, "row_subtitles");

	/*
	 * 0.0 is a legitimate split -- everything to the right of the bridge -- so a missing
	 * key has to be told apart from a stored zero rather than inferred from the value.
	 */
	bridgeSplit = obs_data_has_user_value(data, "bridge_split") ? obs_data_get_double(data, "bridge_split") : 0.5;
	bridgeSplit = std::clamp(bridgeSplit, 0.0, 1.0);

	tableColumns.clear();
	loadArray(data, "table_columns", [&](obs_data_t *item) {
		if (tableColumns.size() < kMaxTableColumns)
			tableColumns.append(TableColumn{QString::fromUtf8(obs_data_get_string(item, "header")),
							hAlignFromId(obs_data_get_string(item, "align"), HAlign::Left),
							std::clamp(obs_data_get_double(item, "weight"), 0.05, 100.0)});
	});
	tableHeader = !obs_data_has_user_value(data, "table_header") || obs_data_get_bool(data, "table_header");
	entrySort = entrySortFromId(obs_data_get_string(data, "entry_sort"));
	entrySortKey = entrySortKeyFromId(obs_data_get_string(data, "entry_sort_key"));
	dedupeEntries = obs_data_get_bool(data, "dedupe_entries");
	balanceColumns = obs_data_get_bool(data, "balance_columns");
	importSource = QString::fromUtf8(obs_data_get_string(data, "import_source"));
	importMapping = loadStrings(data, "import_mapping");
	importHeader = obs_data_get_bool(data, "import_header");
	cellAlign = stickyAnchorFromId(obs_data_get_string(data, "cell_align"), StickyAnchor::Top);
	condition = sectionConditionFromId(obs_data_get_string(data, "condition"));
	conditionVariable = QString::fromUtf8(obs_data_get_string(data, "condition_variable"));

	columns = static_cast<int>(obs_data_get_int(data, "columns"));
	columnGap = static_cast<int>(obs_data_get_int(data, "column_gap"));
	entryGap = static_cast<int>(obs_data_get_int(data, "entry_gap"));
	/*
	 * 0 is a legitimate gap -- a subtitle set tight under its title -- so a missing key has to
	 * be told apart from a stored zero rather than inferred from the value.
	 */
	subtitleGap = obs_data_has_user_value(data, "subtitle_gap")
			      ? static_cast<int>(obs_data_get_int(data, "subtitle_gap"))
			      : 4;
	subtitleFirst = obs_data_get_bool(data, "subtitle_first");
	fillAcross = obs_data_get_bool(data, "fill_across");
	paddingTop = static_cast<int>(obs_data_get_int(data, "padding_top"));
	paddingBottom = static_cast<int>(obs_data_get_int(data, "padding_bottom"));
	marginX = static_cast<int>(obs_data_get_int(data, "margin_x"));
	/* Absent from anything written before a section could be nudged, which sat where its box put it. */
	contentOffsetX = static_cast<int>(obs_data_get_int(data, "content_offset_x"));
	/*
	 * A step of zero is a tab that tabs nothing, which no stored list means: absent, it is the
	 * documented default rather than the number an unset key reads as.
	 */
	indentStep = obs_data_has_user_value(data, "indent_step")
			     ? static_cast<int>(obs_data_get_int(data, "indent_step"))
			     : 24;
	/*
	 * Absent in every document written before the section box existed, all of which were laid
	 * out across the full canvas width. A stored 0 would collapse the section to nothing, so a
	 * missing key has to be told apart from one rather than inferred from the value.
	 */
	sectionWidth = obs_data_has_user_value(data, "section_width") ? obs_data_get_double(data, "section_width")
								      : 1.0;
	sectionWidth = std::clamp(sectionWidth, 0.0, 1.0);
	sectionAlign = hAlignFromId(obs_data_get_string(data, "section_align"), HAlign::Center);
	spacerHeight = static_cast<int>(obs_data_get_int(data, "spacer_height"));
	/*
	 * Every key below is absent from anything written before its type existed, and each is read
	 * the careful way -- a stored zero told apart from a missing key -- wherever zero means
	 * something: paragraphs set tight together, a code drawn with no quiet zone at all.
	 */
	paragraphGap = obs_data_has_user_value(data, "paragraph_gap")
			       ? static_cast<int>(obs_data_get_int(data, "paragraph_gap"))
			       : 16;
	paragraphGap = std::clamp(paragraphGap, 0, 4096);
	justifyText = obs_data_get_bool(data, "justify_text");
	qrText = QString::fromUtf8(obs_data_get_string(data, "qr_text"));
	qrSize = obs_data_has_user_value(data, "qr_size") ? static_cast<int>(obs_data_get_int(data, "qr_size")) : 240;
	/* A code the size of nothing draws nothing, and one past the strip's width is a typo. */
	qrSize = std::clamp(qrSize, 21, 8192);
	qrQuietZone = obs_data_has_user_value(data, "qr_quiet_zone")
			      ? static_cast<int>(obs_data_get_int(data, "qr_quiet_zone"))
			      : 4;
	qrQuietZone = std::clamp(qrQuietZone, 0, 16);
	qrErrorCorrection =
		qrErrorCorrectionFromId(obs_data_get_string(data, "qr_error_correction"), QrErrorCorrection::Medium);
	qrForeground = obs_data_has_user_value(data, "qr_foreground")
			       ? QColor::fromRgba(static_cast<QRgb>(obs_data_get_int(data, "qr_foreground")))
			       : QColor(0, 0, 0);
	qrBackground = obs_data_has_user_value(data, "qr_background")
			       ? QColor::fromRgba(static_cast<QRgb>(obs_data_get_int(data, "qr_background")))
			       : QColor(255, 255, 255);
	iconScale = obs_data_has_user_value(data, "icon_scale") ? obs_data_get_double(data, "icon_scale") : 1.4;
	iconScale = std::clamp(iconScale, 0.1, 10.0);
	/* Absent from a code written before codes could be styled, which drew plain squares. */
	qrDesign = QrDesign{};
	{
		OBSDataAutoRelease designData = obs_data_get_obj(data, "qr_design");
		if (designData)
			qrDesign.load(designData);
	}
	stickyEntrance = stickyEntranceFromId(obs_data_get_string(data, "sticky_entrance"), StickyEntrance::WithRoll);
	/* Zero is a cut rather than no answer, so a stored one has to be told apart from a missing key. */
	stickyFadeIn = obs_data_has_user_value(data, "sticky_fade_in") ? obs_data_get_double(data, "sticky_fade_in")
								       : 0.75;
	stickyFadeIn = std::max(0.0, stickyFadeIn);
	stickyAnchor = stickyAnchorFromId(obs_data_get_string(data, "sticky_anchor"), StickyAnchor::Center);
	/*
	 * 0.0 is the top of the canvas and a perfectly ordinary place to pin something, so a missing
	 * key has to be told apart from a stored zero here as everywhere else.
	 */
	stickyCanvasPosition = obs_data_has_user_value(data, "sticky_canvas_position")
				       ? obs_data_get_double(data, "sticky_canvas_position")
				       : 0.5;
	stickyCanvasPosition = std::clamp(stickyCanvasPosition, 0.0, 1.0);
	stickyOffset = obs_data_get_double(data, "sticky_offset");
	stickyHold = obs_data_has_user_value(data, "sticky_hold") ? obs_data_get_double(data, "sticky_hold") : 5.0;
	stickyHold = std::max(0.0, stickyHold);
	stickyHoldForever = obs_data_get_bool(data, "sticky_hold_forever");
	stickyRelease = stickyReleaseFromId(obs_data_get_string(data, "sticky_release"), StickyRelease::EndAtHold);
	actionLine = obs_data_has_user_value(data, "action_line") ? obs_data_get_double(data, "action_line") : 1.0;
	actionLine = std::clamp(actionLine, 0.0, 1.0);
	actions.clear();
	{
		OBSDataArrayAutoRelease actionArray = obs_data_get_array(data, "actions");
		const size_t count = actionArray ? obs_data_array_count(actionArray) : 0;
		for (size_t i = 0; i < count; ++i) {
			OBSDataAutoRelease item = obs_data_array_item(actionArray, i);
			EndingActionConfig action;
			action.load(item, "");
			actions.append(action);
		}
	}
	visible = obs_data_get_bool(data, "visible");
	useSecondaryStyle = obs_data_get_bool(data, "use_secondary_style");
	/* Absent in every document written before the bridge had ink of its own, all of which took the row's. */
	useBridgeStyle = obs_data_get_bool(data, "use_bridge_style");
	stylePresetName = QString::fromUtf8(obs_data_get_string(data, "style_preset"));
	secondaryStylePresetName = QString::fromUtf8(obs_data_get_string(data, "secondary_style_preset"));
	bridgeStylePresetName = QString::fromUtf8(obs_data_get_string(data, "bridge_style_preset"));
	rowSubtitleStylePresetName = QString::fromUtf8(obs_data_get_string(data, "row_subtitle_style_preset"));
	rowSecondarySubtitleStylePresetName =
		QString::fromUtf8(obs_data_get_string(data, "row_secondary_subtitle_style_preset"));

	if (columns < 1)
		columns = 1;
	if (spacerHeight < 0)
		spacerHeight = 0;
	if (entryGap < 0)
		entryGap = 0;
	if (subtitleGap < 0)
		subtitleGap = 0;

	OBSDataAutoRelease logoData = obs_data_get_obj(data, "logo");
	if (logoData)
		logo.load(logoData);

	OBSDataAutoRelease styleData = obs_data_get_obj(data, "style");
	if (styleData)
		style.load(styleData);

	OBSDataAutoRelease secondaryData = obs_data_get_obj(data, "secondary_style");
	if (secondaryData)
		secondaryStyle.load(secondaryData);
	else
		secondaryStyle = style;

	/*
	 * Seeded from the row's own style when absent, so switching the override on starts from the
	 * leader as it is drawn now and the first edit is the one the user meant to make. Only the
	 * ink of it is ever read (see Document::effectiveBridgeStyle); the font it carries along is
	 * what keeps a preset saved from this editor a whole style rather than a half of one.
	 */
	OBSDataAutoRelease bridgeStyleData = obs_data_get_obj(data, "bridge_style");
	if (bridgeStyleData)
		bridgeStyle.load(bridgeStyleData);
	else
		bridgeStyle = style;

	/*
	 * A subtitle style absent from the document is seeded the way a new section's is: the line
	 * it sits under, a size down. Falling back to the line's own style outright would draw a
	 * subtitle indistinguishable from the text above it, which is the one thing a subtitle must
	 * not be -- and a document that predates these has no opinion to preserve, since it carried
	 * no subtitles for them to be wrong about.
	 */
	const auto seedSubtitleStyle = [](const TextStyle &from) {
		TextStyle seeded = from;
		seeded.pixelSize = std::max(1, static_cast<int>(std::lround(from.pixelSize * 0.7)));
		seeded.bold = false;
		return seeded;
	};

	OBSDataAutoRelease rowSubtitleStyleData = obs_data_get_obj(data, "row_subtitle_style");
	if (rowSubtitleStyleData)
		rowSubtitleStyle.load(rowSubtitleStyleData);
	else
		rowSubtitleStyle = seedSubtitleStyle(style);

	OBSDataAutoRelease rowSecondarySubtitleStyleData = obs_data_get_obj(data, "row_secondary_subtitle_style");
	if (rowSecondarySubtitleStyleData)
		rowSecondarySubtitleStyle.load(rowSecondarySubtitleStyleData);
	else
		rowSecondarySubtitleStyle = seedSubtitleStyle(useSecondaryStyle ? secondaryStyle : style);

	entries.clear();
	OBSDataArrayAutoRelease array = obs_data_get_array(data, "entries");
	if (array) {
		const size_t count = obs_data_array_count(array);
		entries.reserve(static_cast<int>(count));
		for (size_t i = 0; i < count; ++i) {
			OBSDataAutoRelease item = obs_data_array_item(array, i);
			Entry entry;
			entry.load(item);
			entries.append(entry);
		}
	}

	/*
	 * A divider in the shape it is written in now, or -- for every document from before lanes --
	 * the divider its fixed slots describe, built once here so nothing past the loader ever sees
	 * the old shape.
	 */
	{
		OBSDataAutoRelease dividerData = obs_data_get_obj(data, "divider");
		if (dividerData)
			divider.load(dividerData);
		else
			divider = Divider::fromLegacy(data);
	}

	backgrounds.clear();
	OBSDataArrayAutoRelease backgroundArray = obs_data_get_array(data, "backgrounds");
	if (backgroundArray) {
		const size_t count = obs_data_array_count(backgroundArray);
		backgrounds.reserve(static_cast<int>(count));
		for (size_t i = 0; i < count; ++i) {
			OBSDataAutoRelease item = obs_data_array_item(backgroundArray, i);

			SectionBackground entry;
			entry.load(item);

			/*
			 * One panel per slot. A hand-written document carrying two for the same slot would
			 * otherwise leave which of them is drawn to the order of a lookup, so the first is
			 * kept and the rest dropped rather than the question being left open.
			 */
			if (hasBackground(entry.slot))
				continue;

			backgrounds.append(entry);
		}
	}

	/* Children nest, but only so far: a hand-written document is not a reason to recurse without end. */
	children.clear();
	if (loadDepth < kMaxSectionDepth) {
		++loadDepth;
		loadArray(data, "children", [&](obs_data_t *item) { children.emplace_back().load(item); });
		--loadDepth;
	}
}

Section Section::makeDefault(SectionType type)
{
	Section section;
	section.type = type;

	switch (type) {
	case SectionType::Title:
	case SectionType::TitleWithLogo:
		section.text = QStringLiteral("Title");
		section.style.pixelSize = 72;
		section.style.bold = true;
		section.paddingTop = 48;
		section.paddingBottom = 32;
		break;

	case SectionType::TitleWithSubtitle:
	case SectionType::TitleWithSubtitleAndLogo:
	case SectionType::HeaderWithSubtitle:
	case SectionType::HeaderWithSubtitleAndLogo: {
		/*
		 * The heading's own defaults, with a second line under it set at roughly half the size
		 * and without the weight. The difference between the two lines is the whole point of the
		 * type -- a pair drawn in one style at one size is two headings that happen to touch --
		 * so the secondary style is turned on here rather than left for the user to find.
		 */
		const bool title = type == SectionType::TitleWithSubtitle ||
				   type == SectionType::TitleWithSubtitleAndLogo;

		section.text = title ? QStringLiteral("Title") : QStringLiteral("Header");
		section.secondaryText = QStringLiteral("Subtitle");
		section.style.pixelSize = title ? 72 : 44;
		section.style.bold = true;
		section.secondaryStyle = section.style;
		section.secondaryStyle.pixelSize = title ? 36 : 26;
		section.secondaryStyle.bold = false;
		section.useSecondaryStyle = true;
		/*
		 * Wider than the 4 px a list entry starts at, because a heading's two lines are set
		 * larger than a list's and the same absolute gap under them reads as the pair being
		 * crushed together rather than as one item.
		 */
		section.subtitleGap = 8;
		section.paddingTop = title ? 48 : 32;
		section.paddingBottom = title ? 32 : 16;
		break;
	}

	case SectionType::LogoTitle:
		section.logo.maxHeight = 200;
		section.paddingTop = 48;
		section.paddingBottom = 32;
		break;

	case SectionType::Header:
	case SectionType::HeaderWithLogo:
		section.text = QStringLiteral("Header");
		section.style.pixelSize = 44;
		section.style.bold = true;
		section.paddingTop = 32;
		section.paddingBottom = 16;
		break;

	case SectionType::LogoHeader:
		section.logo.maxHeight = 120;
		section.paddingTop = 32;
		section.paddingBottom = 16;
		break;

	case SectionType::Bridged:
		section.style.pixelSize = 32;
		section.style.align = HAlign::Right;
		section.secondaryStyle = section.style;
		section.secondaryStyle.align = HAlign::Left;
		section.useSecondaryStyle = true;
		section.marginX = 160;
		section.entries.append(Entry{QStringLiteral("Role"), QStringLiteral("Name"), {}, {}, {}});
		break;

	case SectionType::TextList:
		section.style.pixelSize = 32;
		section.entries.append(Entry{QStringLiteral("Name"), {}, {}, {}, {}});
		break;

	case SectionType::TitleSubtitleList:
	case SectionType::MultiTitleSubtitleList: {
		/*
		 * The subtitle is handed its own style set a size down from the title, and turned
		 * on, because a pair drawn in one style is a Text List with twice as many rows: it
		 * is the difference between the two lines that says which is which. Both are the
		 * section's own styles rather than presets, so either can be retyped or bound to a
		 * preset without disturbing the other.
		 */
		section.style.pixelSize = 32;
		section.style.bold = true;
		section.secondaryStyle = section.style;
		section.secondaryStyle.pixelSize = 26;
		section.secondaryStyle.bold = false;
		section.useSecondaryStyle = true;
		/*
		 * Wider than the default so the space between one pair and the next reads as larger
		 * than the space inside a pair, which is what groups the two lines together.
		 */
		section.entryGap = 24;

		const int count = type == SectionType::MultiTitleSubtitleList ? 3 : 1;
		if (type == SectionType::MultiTitleSubtitleList) {
			section.columns = 3;
			section.marginX = 120;
		}
		for (int i = 0; i < count; ++i)
			section.entries.append(
				Entry{QStringLiteral("Position"), QStringLiteral("Full Name"), {}, {}, {}});
		break;
	}

	case SectionType::LogoList:
		section.entries.append(Entry{});
		break;

	case SectionType::MultiTextList:
		section.style.pixelSize = 32;
		section.columns = 3;
		section.marginX = 120;
		for (int i = 0; i < 3; ++i)
			section.entries.append(Entry{QStringLiteral("Name"), {}, {}, {}, {}});
		break;

	case SectionType::MultiLogoList:
		section.columns = 3;
		section.marginX = 120;
		for (int i = 0; i < 3; ++i)
			section.entries.append(Entry{});
		break;

	case SectionType::StackedList:
	case SectionType::MultiStackedList: {
		/*
		 * A music cue, which is what a stack of four lines is most often for: the song set
		 * heaviest, the credits under it a size down, and the licensing line smaller and
		 * dimmer again, since it is the line a reader is least looking for.
		 */
		section.style.pixelSize = 32;
		section.style.bold = true;
		section.secondaryStyle = section.style;
		section.secondaryStyle.pixelSize = 26;
		section.secondaryStyle.bold = false;
		section.useSecondaryStyle = true;
		section.entryGap = 32;

		const bool multi = type == SectionType::MultiStackedList;
		if (multi) {
			section.columns = 2;
			section.marginX = 120;
		}
		for (int i = 0; i < (multi ? 2 : 1); ++i)
			section.entries.append(Entry{QStringLiteral("\"Song Title\""),
						     QStringLiteral("Written by A. Writer"),
						     QStringLiteral("Performed by The Band"),
						     QStringLiteral("Courtesy of Label Records"),
						     {}});
		break;
	}

	case SectionType::CardList:
	case SectionType::MultiCardList: {
		/*
		 * A cast grid: a portrait over a name over a role. The picture is the card, so the
		 * text under it is set smaller than a list's would be and held close to it.
		 */
		section.style.pixelSize = 28;
		section.style.bold = true;
		section.secondaryStyle = section.style;
		section.secondaryStyle.pixelSize = 22;
		section.secondaryStyle.bold = false;
		section.useSecondaryStyle = true;
		section.logoGap = 12;
		section.entryGap = 40;

		const bool multi = type == SectionType::MultiCardList;
		if (multi) {
			section.columns = 4;
			section.columnGap = 32;
			section.marginX = 120;
		}
		for (int i = 0; i < (multi ? 4 : 1); ++i) {
			Entry entry{QStringLiteral("Full Name"), QStringLiteral("Role"), {}, {}, {}};
			entry.logo.maxHeight = 200;
			section.entries.append(entry);
		}
		break;
	}

	case SectionType::IconList:
	case SectionType::MultiIconList: {
		/* Where to find the show afterwards: a mark and a handle a line. */
		section.style.pixelSize = 32;
		section.logoGap = 14;
		section.logoSide = LogoSide::Left;

		const bool multi = type == SectionType::MultiIconList;
		if (multi) {
			section.columns = 2;
			section.marginX = 160;
		}
		for (int i = 0; i < (multi ? 2 : 1); ++i)
			section.entries.append(Entry{QStringLiteral("@handle"), {}, {}, {}, {}});
		break;
	}

	case SectionType::Paragraph:
		/*
		 * Prose is read rather than glanced at, so it is set smaller than a credit, with more
		 * room between its lines and held in from the edges to a measure a reader can follow.
		 */
		section.text =
			QStringLiteral("In loving memory.\n\nThe events, characters and firms depicted in this "
				       "program are fictitious. Any similarity to actual persons, living or dead, "
				       "or to actual firms is purely coincidental.");
		section.style.pixelSize = 26;
		section.style.lineSpacing = 1.25;
		section.sectionWidth = 0.6;
		section.paddingTop = 24;
		section.paddingBottom = 24;
		break;

	case SectionType::QrCode:
		section.qrText = QStringLiteral("https://example.com");
		section.text = QStringLiteral("Scan to visit");
		section.style.pixelSize = 26;
		section.logoGap = 16;
		section.paddingTop = 32;
		section.paddingBottom = 32;
		break;

	case SectionType::SectionDivider:
		/*
		 * The arrow rule: a plain bar between two arrowheads, broken in the middle by a
		 * diamond with a dot either side of it. Deliberately a compound rather than a
		 * single ornament, because the first thing anyone does with a new divider is take a
		 * piece out or put one in, and starting from three shows that the center is a list.
		 *
		 * Taken from the design table rather than written out here, so the designer's design
		 * picker names what a new divider is instead of calling it the section's own.
		 */
		if (const DividerDesign *design = findDividerDesign("arrow_rule"))
			applyDividerDesign(section, *design);
		/*
		 * Narrower than the canvas and generously padded, because a divider that runs edge to
		 * edge and sits tight against the text above it reads as a border rather than as a
		 * break in the roll.
		 */
		section.sectionWidth = 0.6;
		section.paddingTop = 28;
		section.paddingBottom = 28;
		break;

	case SectionType::Spacer:
		section.paddingTop = 0;
		section.paddingBottom = 0;
		break;

	case SectionType::PageBreak:
		section.paddingTop = 0;
		section.paddingBottom = 0;
		break;

	case SectionType::Action:
		/*
		 * No padding, though nothing would read it: the type is a marker, and a section that saved
		 * padding it never uses would show it the moment its type was changed to anything else.
		 * Starts with one action to fill in, since an Action section with none does nothing.
		 */
		section.paddingTop = 0;
		section.paddingBottom = 0;
		section.actions.append(EndingActionConfig{});
		section.actions.front().type = EndingActionType::SetSourceVisible;
		break;

	case SectionType::StickyBlock:
		/*
		 * A closing card to start from, because an empty block is invisible in the preview and
		 * gives the reader nothing to drag other sections next to. Held in the middle of the
		 * frame for five seconds and then treated as the end of the roll, which is the thing
		 * the type is named after; everything else about it is one control away.
		 */
		section.children.push_back(makeDefault(SectionType::Title));
		section.children.front().text = QStringLiteral("The End");
		section.paddingTop = 0;
		section.paddingBottom = 0;
		break;
	case SectionType::Group:
		section.children = {makeDefault(SectionType::Header), makeDefault(SectionType::TextList)};
		section.paddingTop = 0;
		section.paddingBottom = 0;
		break;
	case SectionType::Row:
		section.children = {makeDefault(SectionType::TextList), makeDefault(SectionType::TextList)};
		section.paddingTop = 0;
		section.paddingBottom = 0;
		break;
	case SectionType::Table:
		section.tableColumns = {{QStringLiteral("Team"), HAlign::Left, 3.0},
					{QStringLiteral("W"), HAlign::Center, 1.0},
					{QStringLiteral("L"), HAlign::Center, 1.0}};
		for (const char *team : {"First Team", "Second Team", "Third Team"}) {
			Entry entry;
			entry.text = QString::fromUtf8(team);
			entry.secondaryText = QStringLiteral("0");
			entry.subtitle = QStringLiteral("0");
			section.entries.append(entry);
		}
		section.style.pixelSize = 30;
		section.secondaryStyle = section.style;
		section.secondaryStyle.bold = true;
		section.useSecondaryStyle = true;
		section.columnGap = 32;
		section.sectionWidth = 0.6;
		break;
	}

	/*
	 * A section being added now gets the placement that actually honors logoGap. Edge
	 * stays the load-time fallback, so documents predating the setting keep the layout they
	 * were built against.
	 */
	if (sectionUsesLogos(type) && sectionUsesText(type) && !sectionUsesEntries(type))
		section.logoPlacement = LogoPlacement::Hug;

	/*
	 * Likewise for the bridge: a section being added now gets drawn art, tiled across the
	 * gap, rather than a string of full stops that depends on the font to look like a leader.
	 * Text stays the load-time fallback for documents written before the art types existed.
	 */
	if (type == SectionType::Bridged ||
	    (sectionUsesLogos(type) && sectionUsesText(type) && !sectionUsesEntries(type))) {
		section.bridgeType = BridgeType::Dots;
		section.bridgeFill = BridgeFill::Repeat;
	}

	/*
	 * The two subtitles a bridged row can carry are seeded from the line each of them sits
	 * under, a size down and without its weight, whatever the type -- switching a section to
	 * Bridged and turning the subtitles on then draws something that reads as a subtitle
	 * straight away, rather than a second line indistinguishable from the first.
	 *
	 * Done here for every type rather than in the Bridged arm because changing a section's type
	 * is non-destructive: the fields a type does not read are kept, so they had better be worth
	 * keeping by the time another type does read them.
	 */
	const auto subtitleOf = [](const TextStyle &line) {
		TextStyle subtitle = line;
		subtitle.pixelSize = std::max(1, static_cast<int>(std::lround(line.pixelSize * 0.7)));
		subtitle.bold = false;
		return subtitle;
	};
	section.rowSubtitleStyle = subtitleOf(section.style);
	section.rowSecondarySubtitleStyle =
		subtitleOf(section.useSecondaryStyle ? section.secondaryStyle : section.style);

	/*
	 * A stack's third and fourth lines are those same two styles. The third is the second line's
	 * size; the fourth, the courtesy line, a size down again and dimmed.
	 */
	if (sectionStacksLines(type)) {
		section.rowSubtitleStyle = section.secondaryStyle;
		section.rowSecondarySubtitleStyle = section.secondaryStyle;
		section.rowSecondarySubtitleStyle.pixelSize = 20;
		section.rowSecondarySubtitleStyle.italic = true;
		section.rowSecondarySubtitleStyle.color = QColor(200, 200, 200);
	}

	return section;
}

QString Section::displayLabel() const
{
	if (!label.isEmpty())
		return label;

	switch (type) {
	case SectionType::Title:
	case SectionType::TitleWithSubtitle:
	case SectionType::TitleWithLogo:
	case SectionType::TitleWithSubtitleAndLogo:
	case SectionType::Header:
	case SectionType::HeaderWithSubtitle:
	case SectionType::HeaderWithLogo:
	case SectionType::HeaderWithSubtitleAndLogo:
		/*
		 * The title names the section even when a subtitle is set: a list of headings reads by
		 * the line the eye lands on, and falling back to the subtitle would put the smaller of
		 * the two lines in the list for a heading whose title is still to be typed.
		 */
		return text.isEmpty() ? QString::fromUtf8(sectionTypeName(type)) : text;

	case SectionType::LogoTitle:
	case SectionType::LogoHeader:
		return logo.isEmpty() ? QString::fromUtf8(sectionTypeName(type))
				      : QFileInfo(logo.path).completeBaseName();

	case SectionType::SectionDivider: {
		/*
		 * A labeled break names itself: the one thing in a divider a user can pick out of a
		 * list at a glance is a word they typed into it. Everything else falls back to the
		 * type and the rule it is drawn from, which at least tells two dividers apart.
		 */
		const QString word = divider.firstText();
		if (!word.isEmpty())
			return word;

		DividerShape line = DividerShape::None;
		for (const DividerLane &lane : divider.lanes) {
			for (const DividerElement &element : lane.elements) {
				if (element.isLine() && !dividerShapeIsEmpty(element.lineShape)) {
					line = element.lineShape;
					break;
				}
			}
			if (line != DividerShape::None)
				break;
		}
		return line == DividerShape::None
			       ? QString::fromUtf8(sectionTypeName(type))
			       : QStringLiteral("%1 (%2)").arg(QString::fromUtf8(sectionTypeName(type)),
							       QString::fromUtf8(dividerShapeName(line)));
	}

	case SectionType::Paragraph: {
		/* Named by its opening words, which is what a reader will recognize it by. */
		const QString opening = text.simplified();
		if (opening.isEmpty())
			return QString::fromUtf8(sectionTypeName(type));
		return opening.size() > 32 ? opening.left(31) + QChar(0x2026) : opening;
	}

	case SectionType::QrCode:
		return qrText.isEmpty()
			       ? QString::fromUtf8(sectionTypeName(type))
			       : QStringLiteral("%1: %2").arg(QString::fromUtf8(sectionTypeName(type)), qrText);

	case SectionType::Spacer:
		return QStringLiteral("%1 (%2 px)").arg(QString::fromUtf8(sectionTypeName(type))).arg(spacerHeight);

	case SectionType::Action: {
		/* Named by what it does, since that is the only thing about it there is to tell apart. */
		const QString name = QString::fromUtf8(sectionTypeName(type));
		if (actions.isEmpty())
			return QStringLiteral("%1 (none)").arg(name);
		if (actions.size() == 1)
			return QStringLiteral("%1: %2").arg(name, actions.front().summary());
		return QStringLiteral("%1: %2 +%3").arg(name, actions.front().summary()).arg(actions.size() - 1);
	}

	case SectionType::PageBreak:
		return QString::fromUtf8(sectionTypeName(type));

	case SectionType::Group:
	case SectionType::Row:
	case SectionType::StickyBlock:
		/*
		 * Named by what it holds rather than by how long it holds for: the list is a list of
		 * content, and the children are indented under it saying the same thing in more detail.
		 */
		return QStringLiteral("%1 (%2)")
			.arg(QString::fromUtf8(sectionTypeName(type)))
			.arg(static_cast<int>(children.size()));

	default:
		break;
	}

	return QStringLiteral("%1 (%2)").arg(QString::fromUtf8(sectionTypeName(type))).arg(entries.size());
}

QString Document::variableValue(const QString &name) const
{
	for (const QVector<Variable> *list : {&variables, &ambientVariables}) {
		for (const Variable &variable : *list) {
			if (variable.name.compare(name.trimmed(), Qt::CaseInsensitive) == 0)
				return variable.value.isNull() ? QStringLiteral("") : variable.value;
		}
	}
	return QString();
}

bool Document::refreshAmbientVariables(const QString &sourceName)
{
	const QDateTime now = QDateTime::currentDateTime();
	const QLocale locale;
	const auto owned = [](char *text) {
		const QString value = QString::fromUtf8(text);
		bfree(text);
		return value;
	};
	OBSSourceAutoRelease scene = obs_frontend_get_current_scene();

	const QVector<Variable> next = {
		{QStringLiteral("year"), now.toString(QStringLiteral("yyyy"))},
		{QStringLiteral("month"), locale.monthName(now.date().month())},
		{QStringLiteral("day"), QString::number(now.date().day())},
		{QStringLiteral("weekday"), locale.dayName(now.date().dayOfWeek())},
		{QStringLiteral("date"), locale.toString(now.date(), QLocale::LongFormat)},
		{QStringLiteral("time"), locale.toString(now.time(), QLocale::ShortFormat)},
		{QStringLiteral("scene"), scene ? QString::fromUtf8(obs_source_get_name(scene)) : QString()},
		{QStringLiteral("profile"), owned(obs_frontend_get_current_profile())},
		{QStringLiteral("collection"), owned(obs_frontend_get_current_scene_collection())},
		{QStringLiteral("source"), sourceName},
	};
	if (next == ambientVariables)
		return false;
	ambientVariables = next;
	return true;
}

bool Document::setVariable(const QString &name, const QString &value)
{
	const QString key = name.trimmed();
	if (key.isEmpty())
		return false;
	for (Variable &variable : variables) {
		if (variable.name.compare(key, Qt::CaseInsensitive) == 0) {
			const bool changed = variable.value != value;
			variable.value = value;
			return changed;
		}
	}
	variables.append(Variable{key, value});
	return true;
}

namespace {

bool isBlank(const QString &text)
{
	return withoutMarks(text).trimmed().isEmpty();
}

/* Whether a section has anything to show, for SectionCondition::HasContent. */
bool hasContent(const Section &section)
{
	if (sectionHoldsSections(section.type)) {
		/* Judged by its lists when it has any, so a heading does not keep an empty list's group. */
		bool lists = false, listed = false, other = false;
		const std::function<void(const Section &)> walk = [&](const Section &parent) {
			for (const Section &child : parent.children) {
				if (!child.visible)
					continue;
				if (sectionHoldsSections(child.type)) {
					walk(child);
				} else if (sectionUsesEntries(child.type)) {
					lists = true;
					listed = listed || hasContent(child);
				} else {
					other = other || hasContent(child);
				}
			}
		};
		walk(section);
		return lists ? listed : other;
	}
	if (sectionUsesEntries(section.type)) {
		return std::any_of(section.entries.begin(), section.entries.end(), [](const Entry &entry) {
			return !entry.logo.isEmpty() || !isBlank(entry.text) || !isBlank(entry.secondaryText) ||
			       !isBlank(entry.subtitle) || !isBlank(entry.secondarySubtitle);
		});
	}
	if (section.type == SectionType::QrCode)
		return !section.qrText.trimmed().isEmpty();
	if (sectionUsesText(section.type))
		return !isBlank(section.text) || !isBlank(section.secondaryText);
	return !sectionUsesLogos(section.type) || !section.logo.isEmpty();
}

/* What a list is sorted by. A surname sorts ahead of the rest of the name it ends. */
QString sortKey(const Entry &entry, EntrySortKey key)
{
	const QString text =
		withoutMarks(key == EntrySortKey::Secondary ? entry.secondaryText : entry.text).simplified();
	return key == EntrySortKey::LastWord ? text.section(QLatin1Char(' '), -1) + QLatin1Char(' ') + text : text;
}

void arrangeEntries(Section &section)
{
	if (section.dedupeEntries) {
		QSet<QString> seen;
		QVector<Entry> kept;
		for (const Entry &entry : std::as_const(section.entries)) {
			QString key = entry.logo.path;
			for (int column = 0; column < kStackLines + entry.extra.size(); ++column)
				key += QChar(0x1f) + withoutMarks(entry.cell(column)).simplified().toCaseFolded();
			if (!seen.contains(key)) {
				seen.insert(key);
				kept.append(entry);
			}
		}
		section.entries = kept;
	}
	if (section.entrySort != EntrySort::None) {
		/* Keys made once a row, not once a comparison, and the rows moved once at the end. */
		QVector<std::pair<QString, int>> order;
		for (int i = 0; i < section.entries.size(); ++i)
			order.append({sortKey(section.entries.at(i), section.entrySortKey), i});
		const bool descending = section.entrySort == EntrySort::Descending;
		std::stable_sort(order.begin(), order.end(), [descending](const auto &a, const auto &b) {
			return descending ? naturalLess(b.first, a.first) : naturalLess(a.first, b.first);
		});
		QVector<Entry> sorted;
		for (const auto &[key, index] : std::as_const(order))
			sorted.append(section.entries.at(index));
		section.entries = sorted;
	}
}

} // namespace

Document Document::resolved() const
{
	Document out = *this;
	const QVector<Variable> all = variables + ambientVariables;

	const std::function<void(Section &)> walk = [&](Section &section) {
		for (Section &child : section.children)
			walk(child);

		if (markup) {
			const auto read = [&](QString &text) {
				text = expandMarkup(text, all);
			};
			read(section.text);
			read(section.secondaryText);
			section.qrText = expandMarkup(section.qrText, all, false);
			for (TableColumn &column : section.tableColumns)
				read(column.header);
			for (Entry &entry : section.entries) {
				for (QString *text :
				     {&entry.text, &entry.secondaryText, &entry.subtitle, &entry.secondarySubtitle})
					read(*text);
				for (QString &text : entry.extra)
					read(text);
			}
			for (DividerLane &lane : section.divider.lanes) {
				for (DividerElement &element : lane.elements)
					read(element.text);
			}
		}
		arrangeEntries(section);

		if (section.condition == SectionCondition::Always || !section.visible)
			return;
		const bool set = !variableValue(section.conditionVariable).trimmed().isEmpty();
		section.visible = section.condition == SectionCondition::HasContent    ? hasContent(section)
				  : section.condition == SectionCondition::VariableSet ? set
										       : !set;
	};
	for (Section &section : out.sections)
		walk(section);
	return out;
}

const TextStyle *Document::findStylePreset(const QString &name) const
{
	if (name.isEmpty())
		return nullptr;

	for (const StylePreset &preset : stylePresets) {
		if (preset.name == name)
			return &preset.style;
	}
	return nullptr;
}

const TextStyle &Document::effectiveStyle(const Section &section) const
{
	const TextStyle *preset = findStylePreset(section.stylePresetName);
	return preset ? *preset : section.style;
}

const TextStyle &Document::effectiveSecondaryStyle(const Section &section) const
{
	if (!section.useSecondaryStyle)
		return effectiveStyle(section);

	const TextStyle *preset = findStylePreset(section.secondaryStylePresetName);
	return preset ? *preset : section.secondaryStyle;
}

const TextStyle &Document::effectiveRowSubtitleStyle(const Section &section) const
{
	const TextStyle *preset = findStylePreset(section.rowSubtitleStylePresetName);
	return preset ? *preset : section.rowSubtitleStyle;
}

const TextStyle &Document::effectiveRowSecondarySubtitleStyle(const Section &section) const
{
	const TextStyle *preset = findStylePreset(section.rowSecondarySubtitleStylePresetName);
	return preset ? *preset : section.rowSecondarySubtitleStyle;
}

TextStyle Document::effectiveBridgeStyle(const Section &section) const
{
	TextStyle style = effectiveStyle(section);
	if (!section.useBridgeStyle)
		return style;

	const TextStyle *preset = findStylePreset(section.bridgeStylePresetName);
	const TextStyle &ink = preset ? *preset : section.bridgeStyle;

	/*
	 * Ink only. Everything the layout measures with -- family, size, weight, alignment, line
	 * spacing -- is left as the row's, so a bridge that has been recolored occupies exactly the
	 * space it did before and nothing else in the row moves for it. It also means a preset
	 * written for a run of headings can be pointed at a leader without dragging a heading's font
	 * size across with it.
	 */
	style.color = ink.color;
	style.fill = ink.fill;
	style.gradient = ink.gradient;
	style.outline = ink.outline;
	style.shadow = ink.shadow;

	return style;
}

const BackgroundPanel *Document::findBackgroundPreset(const QString &name) const
{
	if (name.isEmpty())
		return nullptr;

	for (const BackgroundPreset &preset : backgroundPresets) {
		if (preset.name == name)
			return &preset.panel;
	}
	return nullptr;
}

const BackgroundPanel &Document::effectiveBackground(const Section &section, BackgroundSlot slot) const
{
	const BackgroundPanel *preset = findBackgroundPreset(section.backgroundPresetName(slot));
	return preset ? *preset : section.background(slot);
}

void Document::setBackgroundPreset(const QString &name, const BackgroundPanel &panel)
{
	if (name.isEmpty())
		return;

	for (BackgroundPreset &preset : backgroundPresets) {
		if (preset.name == name) {
			preset.panel = panel;
			return;
		}
	}

	backgroundPresets.append(BackgroundPreset{name, panel, false});
}

bool Document::linkBackgroundPreset(const QString &name)
{
	BackgroundPanel panel;
	if (name.isEmpty() || !StyleLibrary::instance().findBackground(name, &panel))
		return false;

	for (BackgroundPreset &preset : backgroundPresets) {
		if (preset.name != name)
			continue;

		preset.panel = panel;
		preset.linked = true;
		return true;
	}

	backgroundPresets.append(BackgroundPreset{name, panel, true});
	return true;
}

bool Document::refreshLinkedBackgroundPresets()
{
	const StyleLibrary &library = StyleLibrary::instance();
	bool changed = false;

	for (BackgroundPreset &preset : backgroundPresets) {
		if (!preset.linked)
			continue;

		BackgroundPanel panel;
		if (!library.findBackground(preset.name, &panel))
			continue;

		if (panel == preset.panel)
			continue;

		preset.panel = panel;
		changed = true;
	}

	return changed;
}

void Document::removeBackgroundPreset(const QString &name)
{
	if (name.isEmpty())
		return;

	for (int i = 0; i < backgroundPresets.size(); ++i) {
		if (backgroundPresets.at(i).name == name) {
			backgroundPresets.removeAt(i);
			break;
		}
	}

	/* Cleared rather than left dangling, for the reason removeStylePreset gives. */
	visitSections(sections, [&name](Section &section) {
		for (SectionBackground &entry : section.backgrounds) {
			if (entry.presetName == name)
				entry.presetName.clear();
		}
	});
}

void Document::setStylePreset(const QString &name, const TextStyle &style)
{
	if (name.isEmpty())
		return;

	for (StylePreset &preset : stylePresets) {
		if (preset.name == name) {
			preset.style = style;
			return;
		}
	}

	stylePresets.append(StylePreset{name, style, false});
}

bool Document::linkStylePreset(const QString &name)
{
	TextStyle style;
	if (name.isEmpty() || !StyleLibrary::instance().find(name, &style))
		return false;

	for (StylePreset &preset : stylePresets) {
		if (preset.name != name)
			continue;

		preset.style = style;
		preset.linked = true;
		return true;
	}

	stylePresets.append(StylePreset{name, style, true});
	return true;
}

bool Document::applyLibraryRenames()
{
	const StyleLibrary &library = StyleLibrary::instance();
	bool changed = false;

	for (StylePreset &preset : stylePresets) {
		if (!preset.linked)
			continue;

		QString renamed;
		if (!library.renamedTo(preset.name, &renamed))
			continue;

		/* The rename is only worth following to a preset that is actually there to follow. */
		if (!library.contains(renamed))
			continue;

		const QString from = preset.name;
		const bool taken = std::any_of(stylePresets.cbegin(), stylePresets.cend(),
					       [&renamed](const StylePreset &other) { return other.name == renamed; });
		if (taken)
			continue;

		preset.name = renamed;

		/* Every binding that named it, or the roll would follow the rename into nothing. */
		visitSections(sections, [&](Section &section) {
			if (section.stylePresetName == from)
				section.stylePresetName = renamed;
			if (section.secondaryStylePresetName == from)
				section.secondaryStylePresetName = renamed;
			if (section.bridgeStylePresetName == from)
				section.bridgeStylePresetName = renamed;
			if (section.rowSubtitleStylePresetName == from)
				section.rowSubtitleStylePresetName = renamed;
			if (section.rowSecondarySubtitleStylePresetName == from)
				section.rowSecondarySubtitleStylePresetName = renamed;
		});

		changed = true;
	}

	/*
	 * And the same again for the backgrounds, against the library's own background trail. Two
	 * trails rather than one, because the two collections are two namespaces: a background renamed
	 * from "Card" to "Panel" must not drag a text style that happens to be called "Card" along
	 * with it.
	 */
	for (BackgroundPreset &preset : backgroundPresets) {
		if (!preset.linked)
			continue;

		QString renamed;
		if (!library.backgroundRenamedTo(preset.name, &renamed))
			continue;

		if (!library.containsBackground(renamed))
			continue;

		const QString from = preset.name;
		const bool taken =
			std::any_of(backgroundPresets.cbegin(), backgroundPresets.cend(),
				    [&renamed](const BackgroundPreset &other) { return other.name == renamed; });
		if (taken)
			continue;

		preset.name = renamed;

		visitSections(sections, [&](Section &section) {
			for (SectionBackground &entry : section.backgrounds) {
				if (entry.presetName == from)
					entry.presetName = renamed;
			}
		});

		changed = true;
	}

	return changed;
}

bool Document::refreshLinkedPresets()
{
	const StyleLibrary &library = StyleLibrary::instance();
	/*
	 * Renames first: a preset that has been renamed has to be found under its new name before
	 * there is any point asking the library what style is under it. One call covers both
	 * collections, so a caller brings the whole document up to date rather than half of it.
	 */
	bool changed = applyLibraryRenames();

	/*
	 * Backgrounds are refreshed here too rather than being left to a second call the caller has to
	 * remember. Everything that wants one wants the other -- the designer's file watcher and the
	 * source's poll both mean "the library moved" -- and a roll that followed its styles but not
	 * its panels would be the kind of half-update nobody would think to look for.
	 */
	if (refreshLinkedBackgroundPresets())
		changed = true;

	for (StylePreset &preset : stylePresets) {
		if (!preset.linked)
			continue;

		TextStyle style;
		if (!library.find(preset.name, &style))
			continue;

		if (style == preset.style)
			continue;

		preset.style = style;
		changed = true;
	}

	return changed;
}

void Document::removeStylePreset(const QString &name)
{
	if (name.isEmpty())
		return;

	for (int i = 0; i < stylePresets.size(); ++i) {
		if (stylePresets.at(i).name == name) {
			stylePresets.removeAt(i);
			break;
		}
	}

	/*
	 * Bindings are cleared rather than left dangling. Resolution would fall back to the
	 * section's own style either way, but clearing them means a later preset that happens
	 * to reuse the name does not silently recapture sections the user had unbound.
	 */
	visitSections(sections, [&name](Section &section) {
		if (section.stylePresetName == name)
			section.stylePresetName.clear();
		if (section.secondaryStylePresetName == name)
			section.secondaryStylePresetName.clear();
		if (section.bridgeStylePresetName == name)
			section.bridgeStylePresetName.clear();
		if (section.rowSubtitleStylePresetName == name)
			section.rowSubtitleStylePresetName.clear();
		if (section.rowSecondarySubtitleStylePresetName == name)
			section.rowSecondarySubtitleStylePresetName.clear();
	});
}

QStringList Document::usedFontFamilies() const
{
	QStringList families;
	for (const FontUse &use : usedFonts())
		families.append(use.family);

	return families;
}

QVector<FontUse> Document::usedFonts() const
{
	QVector<FontUse> fonts;

	const auto consider = [&fonts](const TextStyle &style) {
		if (style.family.isEmpty())
			return;

		for (FontUse &use : fonts) {
			if (use.family != style.family)
				continue;

			if (!use.styleNames.contains(style.styleName))
				use.styleNames.append(style.styleName);
			return;
		}

		fonts.append(FontUse{style.family, {style.styleName}});
	};

	visitSections(sections, [&](const Section &section) {
		if (!section.visible)
			return;

		/*
		 * A divider draws text only when its center stack holds some, so it is asked rather
		 * than assumed: reporting a font for a roll whose every divider is pure artwork
		 * would send the user hunting for a substitution that never happened.
		 */
		const bool dividerText = section.type == SectionType::SectionDivider && section.divider.hasText();

		if (!sectionUsesText(section.type) && !dividerText)
			return;

		/* A code with no caption draws no text at all. */
		if (section.type == SectionType::QrCode && section.text.isEmpty())
			return;

		consider(effectiveStyle(section));
		consider(effectiveSecondaryStyle(section));

		/*
		 * The subtitles of a bridged row are asked for the same reason a divider's text is:
		 * they are drawn only when the section turns them on, and a family reported for a
		 * roll that never draws it is a font hunt with nothing at the end of it.
		 */
		if (sectionStacksSubtitles(section) && section.type == SectionType::Bridged) {
			consider(effectiveRowSubtitleStyle(section));
			consider(effectiveRowSecondarySubtitleStyle(section));
		}

		/* A stack's third and fourth lines, the same two styles, drawn whenever they hold text. */
		if (sectionStacksLines(section.type)) {
			const auto holds = [&section](QString Entry::*field) {
				return std::any_of(section.entries.cbegin(), section.entries.cend(),
						   [field](const Entry &entry) { return !(entry.*field).isEmpty(); });
			};
			if (holds(&Entry::subtitle))
				consider(effectiveRowSubtitleStyle(section));
			if (holds(&Entry::secondarySubtitle))
				consider(effectiveRowSecondarySubtitleStyle(section));
		}
	});

	std::sort(fonts.begin(), fonts.end(), [](const FontUse &left, const FontUse &right) {
		return left.family.compare(right.family, Qt::CaseInsensitive) < 0;
	});

	for (FontUse &use : fonts)
		use.styleNames.sort(Qt::CaseInsensitive);

	return fonts;
}

QString Document::fontSubstitute(const QString &family) const
{
	for (const FontSubstitution &substitution : fontSubstitutions) {
		if (substitution.from.compare(family, Qt::CaseInsensitive) == 0)
			return substitution.to;
	}

	return QString();
}

void Document::setFontSubstitute(const QString &from, const QString &to)
{
	if (from.isEmpty())
		return;

	for (int i = 0; i < fontSubstitutions.size(); ++i) {
		if (fontSubstitutions.at(i).from.compare(from, Qt::CaseInsensitive) != 0)
			continue;

		if (to.isEmpty())
			fontSubstitutions.removeAt(i);
		else
			fontSubstitutions[i].to = to;
		return;
	}

	if (!to.isEmpty())
		fontSubstitutions.append(FontSubstitution{from, to});
}

bool Document::applyFontSubstitutions(const QStringList &families)
{
	if (fontSubstitutions.isEmpty() || families.isEmpty())
		return false;

	bool changed = false;

	const auto rewrite = [this, &families, &changed](TextStyle &style) {
		if (style.family.isEmpty() || !families.contains(style.family))
			return;

		const QString substitute = fontSubstitute(style.family);
		if (substitute.isEmpty() || substitute == style.family)
			return;

		style.family = substitute;
		changed = true;
	};

	for (StylePreset &preset : stylePresets)
		rewrite(preset.style);

	visitSections(sections, [&rewrite](Section &section) {
		rewrite(section.style);
		rewrite(section.secondaryStyle);
		rewrite(section.rowSubtitleStyle);
		rewrite(section.rowSecondarySubtitleStyle);
		/*
		 * `bridgeStyle` is deliberately left alone: a bridge keeps the row's own font and
		 * takes only ink from it, so the family recorded there is never drawn with.
		 */
	});

	return changed;
}

bool Document::refreshFontBundle(QStringList *skipped, bool recollect)
{
	const QVector<BundledFont> before = bundledFonts;

	if (!bundleFonts) {
		bundledFonts.clear();
		return !before.isEmpty();
	}

	QVector<BundledFont> kept;

	for (const FontUse &use : usedFonts()) {
		/*
		 * A family with a stand-in recorded is one the designer has already answered for, and
		 * on the machine that recorded it there was no file to find anyway.
		 */
		if (!fontSubstitute(use.family).isEmpty())
			continue;

		QVector<BundledFont> carried;
		for (const BundledFont &font : before) {
			if (font.family.compare(use.family, Qt::CaseInsensitive) == 0)
				carried.append(font);
		}

		/*
		 * Whether what is already carried covers every face the roll now names. Asked per face
		 * rather than per family, because setting one heading to the family's semibold changes
		 * nothing about the family and everything about which file has to travel: a bundle that
		 * stopped at "this family is carried" would leave that heading rendering in the nearest
		 * weight on every other machine, silently.
		 */
		bool complete = !carried.isEmpty();
		for (const QString &styleName : use.styleNames) {
			bool supplied = false;
			for (const BundledFont &font : carried)
				supplied = supplied || font.supplies(use.family, styleName);

			complete = complete && supplied;
		}

		/*
		 * Already carried, covering every face, and nobody asked for a fresh read: nothing to go
		 * to the disk for. This is the common case on every Apply after the first, and it is what
		 * keeps the machine's font directories out of the path of an ordinary edit.
		 */
		if (complete && !recollect) {
			kept += carried;
			continue;
		}

		const QVector<BundledFont> found = collectBundledFonts({use}, skipped);

		/*
		 * A file that cannot be found here does not un-carry the one already in hand. This is
		 * the machine that does not have the font -- the one the bundle exists for -- and
		 * dropping it because a local file could not be read would throw the roll's fonts away
		 * on the first edit made anywhere but home.
		 */
		kept += found.isEmpty() ? carried : found;
	}

	bundledFonts = kept;

	if (bundledFonts.size() != before.size())
		return true;

	for (int i = 0; i < bundledFonts.size(); ++i) {
		if (bundledFonts.at(i).family != before.at(i).family ||
		    bundledFonts.at(i).styleNames != before.at(i).styleNames ||
		    bundledFonts.at(i).data != before.at(i).data)
			return true;
	}

	return false;
}

Document Document::contentOnly() const
{
	Document content = *this;

	content.scrollSpeed = 0.0;
	content.loop = false;
	content.startOnShow = false;
	content.startDelay = 0.0;
	content.manualScroll = false;
	content.scrollPosition = 0.0;
	content.endingAction = EndingActionConfig();
	content.endingActions.clear();
	content.fitMediaSource.clear();
	content.fitMediaSeconds = 0.0;
	/*
	 * The playback mode, the fit, the edge fade and the page settings all decide when and where
	 * pictures are shown, never what is in them: pages are cut from the strip as it is laid out, and
	 * a fade is applied as the frame is drawn.
	 */
	const Document plain;
	content.playbackMode = plain.playbackMode;
	content.fitDuration = plain.fitDuration;
	content.fitSeconds = plain.fitSeconds;
	content.edgeFadeTop = plain.edgeFadeTop;
	content.edgeFadeBottom = plain.edgeFadeBottom;
	content.pageHold = plain.pageHold;
	content.pageTransition = plain.pageTransition;
	content.pageTransitionTime = plain.pageTransitionTime;
	content.pageAnchor = plain.pageAnchor;
	content.pageMargin = plain.pageMargin;

	return content;
}

bool Document::sameContent(const Document &other) const
{
	return contentOnly() == other.contentOnly();
}

void Document::save(obs_data_t *data) const
{
	obs_data_set_int(data, "schema_version", kSchemaVersion);
	obs_data_set_int(data, "width", width);
	obs_data_set_int(data, "height", height);
	obs_data_set_int(data, "background", static_cast<long long>(background.rgba()));
	obs_data_set_double(data, "scroll_speed", scrollSpeed);
	obs_data_set_int(data, "lead_in", leadIn);
	obs_data_set_int(data, "lead_out", leadOut);
	obs_data_set_bool(data, "loop", loop);
	obs_data_set_bool(data, "start_on_show", startOnShow);
	obs_data_set_double(data, "start_delay", startDelay);
	obs_data_set_bool(data, "manual_scroll", manualScroll);
	obs_data_set_double(data, "scroll_position", scrollPosition);
	obs_data_set_string(data, "playback_mode", playbackModeId(playbackMode));
	obs_data_set_bool(data, "fit_duration", fitDuration);
	obs_data_set_double(data, "fit_seconds", fitSeconds);
	obs_data_set_int(data, "edge_fade_top", edgeFadeTop);
	obs_data_set_int(data, "edge_fade_bottom", edgeFadeBottom);
	obs_data_set_double(data, "page_hold", pageHold);
	obs_data_set_string(data, "page_transition", pageTransitionId(pageTransition));
	obs_data_set_double(data, "page_transition_time", pageTransitionTime);
	obs_data_set_string(data, "page_anchor", stickyAnchorId(pageAnchor));
	obs_data_set_int(data, "page_margin", pageMargin);

	endingAction.save(data);
	saveArray(
		data, "ending_actions", endingActions.size(),
		[](obs_data_t *item, int index, const void *context) {
			static_cast<const QVector<EndingActionConfig> *>(context)->at(index).save(item, "");
		},
		&endingActions);
	obs_data_set_string(data, "fit_media_source", fitMediaSource.toUtf8().constData());
	obs_data_set_bool(data, "markup", markup);
	saveVariables(data, variables);

	saveArray(
		data, "style_presets", stylePresets.size(),
		[](obs_data_t *item, int index, const void *context) {
			static_cast<const QVector<StylePreset> *>(context)->at(index).save(item);
		},
		&stylePresets);

	saveArray(
		data, "background_presets", backgroundPresets.size(),
		[](obs_data_t *item, int index, const void *context) {
			static_cast<const QVector<BackgroundPreset> *>(context)->at(index).save(item);
		},
		&backgroundPresets);

	saveArray(
		data, "sections", sections.size(),
		[](obs_data_t *item, int index, const void *context) {
			static_cast<const QVector<Section> *>(context)->at(index).save(item);
		},
		&sections);

	obs_data_set_bool(data, "bundle_fonts", bundleFonts);

	saveArray(
		data, "bundled_fonts", bundledFonts.size(),
		[](obs_data_t *item, int index, const void *context) {
			static_cast<const QVector<BundledFont> *>(context)->at(index).save(item);
		},
		&bundledFonts);

	saveArray(
		data, "font_substitutions", fontSubstitutions.size(),
		[](obs_data_t *item, int index, const void *context) {
			static_cast<const QVector<FontSubstitution> *>(context)->at(index).save(item);
		},
		&fontSubstitutions);
}

void Document::load(obs_data_t *data, bool *migrated)
{
	/*
	 * Missing means version 1: everything written before versions were recorded. Nothing below
	 * branches on the number -- every reader recognizes the shape it is given, which is what lets a
	 * version 1 document load exactly as it always did -- but an older document is reported back
	 * as migrated, so its settings are written again in the current shape, and a newer one is
	 * worth a line in the log.
	 */
	if (migrated)
		*migrated = false;

	const int schema = obs_data_has_user_value(data, "schema_version")
				   ? static_cast<int>(obs_data_get_int(data, "schema_version"))
				   : 1;
	if (schema > kSchemaVersion)
		obs_log(LOG_WARNING,
			"a credit roll was saved by a newer Closing Time (format %d, this reads %d); "
			"anything it does not recognize is left out",
			schema, kSchemaVersion);

	width = static_cast<int>(obs_data_get_int(data, "width"));
	height = static_cast<int>(obs_data_get_int(data, "height"));
	background = QColor::fromRgba(static_cast<QRgb>(obs_data_get_int(data, "background")));
	scrollSpeed = obs_data_get_double(data, "scroll_speed");
	leadIn = static_cast<int>(obs_data_get_int(data, "lead_in"));
	leadOut = static_cast<int>(obs_data_get_int(data, "lead_out"));
	loop = obs_data_get_bool(data, "loop");
	startOnShow = obs_data_get_bool(data, "start_on_show");
	startDelay = obs_data_get_double(data, "start_delay");
	manualScroll = obs_data_get_bool(data, "manual_scroll");
	scrollPosition = std::clamp(obs_data_get_double(data, "scroll_position"), 0.0, 100.0);

	/* Guard against hand-edited or truncated scene collections. */
	if (width < 1)
		width = 1920;
	if (height < 1)
		height = 1080;
	if (leadIn < 0)
		leadIn = 0;
	if (leadOut < 0)
		leadOut = 0;
	if (startDelay < 0.0)
		startDelay = 0.0;

	/*
	 * Every key below is absent from a roll written before it existed, which scrolled at its speed
	 * with hard edges. Each is read the careful way, so a stored zero -- no fade, a cut with no time
	 * to it, pages with no margin -- is kept rather than taken for the default.
	 */
	const auto number = [data](const char *key, double fallback) {
		return obs_data_has_user_value(data, key) || obs_data_has_default_value(data, key)
			       ? obs_data_get_double(data, key)
			       : fallback;
	};
	const auto whole = [data](const char *key, int fallback) {
		return obs_data_has_user_value(data, key) || obs_data_has_default_value(data, key)
			       ? static_cast<int>(obs_data_get_int(data, key))
			       : fallback;
	};

	playbackMode = playbackModeFromId(obs_data_get_string(data, "playback_mode"), PlaybackMode::Scroll);
	fitDuration = obs_data_get_bool(data, "fit_duration");
	/* Under a second is not a credit roll, and a day is a typo. */
	fitSeconds = std::clamp(number("fit_seconds", 60.0), 1.0, 86400.0);
	edgeFadeTop = std::clamp(whole("edge_fade_top", 0), 0, 4096);
	edgeFadeBottom = std::clamp(whole("edge_fade_bottom", 0), 0, 4096);
	pageHold = std::clamp(number("page_hold", 4.0), 0.0, 3600.0);
	pageTransition = pageTransitionFromId(obs_data_get_string(data, "page_transition"), PageTransition::Fade);
	pageTransitionTime = std::clamp(number("page_transition_time", 0.6), 0.0, 60.0);
	pageAnchor = stickyAnchorFromId(obs_data_get_string(data, "page_anchor"), StickyAnchor::Center);
	pageMargin = std::clamp(whole("page_margin", 48), 0, 4096);

	endingAction.load(data);
	endingActions.clear();
	loadArray(data, "ending_actions", [&](obs_data_t *item) { endingActions.emplace_back().load(item, ""); });
	fitMediaSource = QString::fromUtf8(obs_data_get_string(data, "fit_media_source"));

	/*
	 * A roll written before markup existed keeps its asterisks and braces as typed; a new one, and
	 * one saved since, reads them unless it says otherwise.
	 */
	markup = obs_data_has_user_value(data, "markup") ? obs_data_get_bool(data, "markup")
							 : schema >= 3 || !obs_data_has_user_value(data, "sections");
	variables = loadVariables(data);

	stylePresets.clear();
	OBSDataArrayAutoRelease presetArray = obs_data_get_array(data, "style_presets");
	if (presetArray) {
		const size_t count = obs_data_array_count(presetArray);
		stylePresets.reserve(static_cast<int>(count));
		for (size_t i = 0; i < count; ++i) {
			OBSDataAutoRelease item = obs_data_array_item(presetArray, i);
			StylePreset preset;
			preset.load(item);
			/* An unnamed preset can never be resolved, so it is dropped on load. */
			if (!preset.name.isEmpty())
				stylePresets.append(preset);
		}
	}

	backgroundPresets.clear();
	OBSDataArrayAutoRelease backgroundArray = obs_data_get_array(data, "background_presets");
	if (backgroundArray) {
		const size_t count = obs_data_array_count(backgroundArray);
		backgroundPresets.reserve(static_cast<int>(count));
		for (size_t i = 0; i < count; ++i) {
			OBSDataAutoRelease item = obs_data_array_item(backgroundArray, i);
			BackgroundPreset preset;
			preset.load(item);
			/* An unnamed preset can never be resolved, so it is dropped on load. */
			if (!preset.name.isEmpty())
				backgroundPresets.append(preset);
		}
	}

	sections.clear();
	OBSDataArrayAutoRelease array = obs_data_get_array(data, "sections");
	if (array) {
		const size_t count = obs_data_array_count(array);
		sections.reserve(static_cast<int>(count));
		for (size_t i = 0; i < count; ++i) {
			OBSDataAutoRelease item = obs_data_array_item(array, i);
			Section section;
			section.load(item);
			sections.append(section);
		}
	}

	/*
	 * Off is a deliberate choice -- a roll whose fonts may not be passed on -- and a document
	 * written before fonts could travel has made no choice at all, so a missing key has to be
	 * told apart from a stored false rather than inferred from it.
	 */
	bundleFonts = obs_data_has_user_value(data, "bundle_fonts") ? obs_data_get_bool(data, "bundle_fonts") : true;

	bundledFonts.clear();
	OBSDataArrayAutoRelease fontArray = obs_data_get_array(data, "bundled_fonts");
	if (fontArray) {
		const size_t count = obs_data_array_count(fontArray);
		bundledFonts.reserve(static_cast<int>(count));
		for (size_t i = 0; i < count; ++i) {
			OBSDataAutoRelease item = obs_data_array_item(fontArray, i);
			BundledFont font;
			bool legacyFont = false;
			font.load(item, &legacyFont);
			if (legacyFont && migrated)
				*migrated = true;
			/* A font with no family names nothing and can resolve nothing. */
			if (!font.family.isEmpty() && !font.isEmpty())
				bundledFonts.append(font);
		}
	}

	fontSubstitutions.clear();
	OBSDataArrayAutoRelease substitutionArray = obs_data_get_array(data, "font_substitutions");
	if (substitutionArray) {
		const size_t count = obs_data_array_count(substitutionArray);
		fontSubstitutions.reserve(static_cast<int>(count));
		for (size_t i = 0; i < count; ++i) {
			OBSDataAutoRelease item = obs_data_array_item(substitutionArray, i);
			FontSubstitution substitution;
			substitution.load(item);
			/* Neither half is any use without the other. */
			if (!substitution.from.isEmpty() && !substitution.to.isEmpty())
				fontSubstitutions.append(substitution);
		}
	}

	/*
	 * A document arriving from a scene collection carries whatever the library held when it was
	 * last saved, under whatever names it held them under. Bringing it up to date here -- renames
	 * followed, copies refreshed -- means a roll is styled by the library from the first frame it
	 * draws, rather than by a copy that is however many edits out of date until something happens
	 * to poll. It is also the only chance a collection that has been closed for a year gets to
	 * follow a rename made while it was away.
	 */
	const bool changed = refreshLinkedPresets();
	if (migrated)
		*migrated = *migrated || changed;
}

void Document::defaults(obs_data_t *data)
{
	obs_data_set_default_int(data, "width", 1920);
	obs_data_set_default_int(data, "height", 1080);
	obs_data_set_default_int(data, "background", 0);
	obs_data_set_default_double(data, "scroll_speed", 90.0);
	obs_data_set_default_int(data, "lead_in", 0);
	obs_data_set_default_int(data, "lead_out", 0);
	obs_data_set_default_bool(data, "loop", false);
	obs_data_set_default_bool(data, "start_on_show", true);
	obs_data_set_default_double(data, "start_delay", 0.0);
	obs_data_set_default_bool(data, "manual_scroll", false);
	obs_data_set_default_double(data, "scroll_position", 0.0);
	obs_data_set_default_string(data, "playback_mode", "scroll");
	obs_data_set_default_bool(data, "fit_duration", false);
	obs_data_set_default_double(data, "fit_seconds", 60.0);
	obs_data_set_default_int(data, "edge_fade_top", 0);
	obs_data_set_default_int(data, "edge_fade_bottom", 0);
	obs_data_set_default_double(data, "page_hold", 4.0);
	obs_data_set_default_string(data, "page_transition", "fade");
	obs_data_set_default_double(data, "page_transition_time", 0.6);
	obs_data_set_default_string(data, "page_anchor", "center");
	obs_data_set_default_int(data, "page_margin", 48);
	obs_data_set_default_bool(data, "bundle_fonts", true);

	EndingActionConfig::defaults(data);
}

QString Document::toJson() const
{
	OBSDataAutoRelease data = obs_data_create();
	save(data);
	return QString::fromUtf8(obs_data_get_json_pretty(data));
}

bool Document::fromJson(const QString &json, QString *error)
{
	OBSDataAutoRelease data = obs_data_create_from_json(json.toUtf8().constData());
	if (!data) {
		if (error)
			*error = QStringLiteral("The file is not valid Closing Time JSON.");
		return false;
	}

	load(data);
	return true;
}

} // namespace closingtime
