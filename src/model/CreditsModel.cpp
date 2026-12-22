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
	SectionShape shape;
};

constexpr SectionShape heading(bool title, bool subtitle, SectionLogo logo)
{
	return SectionShape{SectionKind::Heading, title, subtitle, logo};
}

constexpr SectionShape list(SectionListContent content, bool multiColumn)
{
	return SectionShape{SectionKind::List, true, false, SectionLogo::None, content, multiColumn};
}

constexpr SectionShape only(SectionKind kind)
{
	return SectionShape{kind};
}

/*
 * Every name a shape goes by, in the order the designer's "Add Section" menu presents them. What a
 * type uses -- text, logos, entries, columns, subtitles -- is asked of its shape, not listed here.
 */
const SectionTypeInfo kSectionTypes[] = {
	{SectionType::Title, "title", "Title", heading(true, false, SectionLogo::None)},
	{SectionType::TitleWithSubtitle, "title_with_subtitle", "Title w/ Subtitle",
	 heading(true, true, SectionLogo::None)},
	{SectionType::TitleWithLogo, "title_with_logo", "Title w/ Logo", heading(true, false, SectionLogo::Beside)},
	{SectionType::TitleWithSubtitleAndLogo, "title_with_subtitle_logo", "Title w/ Subtitle & Logo",
	 heading(true, true, SectionLogo::Beside)},
	{SectionType::LogoTitle, "logo_title", "Logo Title", heading(true, false, SectionLogo::Only)},
	{SectionType::Header, "header", "Header", heading(false, false, SectionLogo::None)},
	{SectionType::HeaderWithSubtitle, "header_with_subtitle", "Header w/ Subtitle",
	 heading(false, true, SectionLogo::None)},
	{SectionType::HeaderWithLogo, "header_with_logo", "Header w/ Logo", heading(false, false, SectionLogo::Beside)},
	{SectionType::HeaderWithSubtitleAndLogo, "header_with_subtitle_logo", "Header w/ Subtitle & Logo",
	 heading(false, true, SectionLogo::Beside)},
	{SectionType::LogoHeader, "logo_header", "Logo Header", heading(false, false, SectionLogo::Only)},
	{SectionType::Bridged, "bridged", "Text to Text Bridged", only(SectionKind::Bridged)},
	{SectionType::TextList, "text_list", "Text List", list(SectionListContent::Text, false)},
	{SectionType::TitleSubtitleList, "title_subtitle_list", "Title and Subtitle List",
	 list(SectionListContent::Pairs, false)},
	{SectionType::LogoList, "logo_list", "Logo List", list(SectionListContent::Logos, false)},
	{SectionType::MultiTextList, "multi_text_list", "Multi-List of Text", list(SectionListContent::Text, true)},
	{SectionType::MultiTitleSubtitleList, "multi_title_subtitle_list", "Title and Subtitle Multi-List",
	 list(SectionListContent::Pairs, true)},
	{SectionType::MultiLogoList, "multi_logo_list", "Multi-List of Logos", list(SectionListContent::Logos, true)},
	{SectionType::StackedList, "stacked_list", "Stacked List", list(SectionListContent::Stacks, false)},
	{SectionType::MultiStackedList, "multi_stacked_list", "Stacked Multi-List",
	 list(SectionListContent::Stacks, true)},
	{SectionType::CardList, "card_list", "Image Card List", list(SectionListContent::Cards, false)},
	{SectionType::MultiCardList, "multi_card_list", "Image Card Multi-List", list(SectionListContent::Cards, true)},
	{SectionType::IconList, "icon_list", "Icon List", list(SectionListContent::Icons, false)},
	{SectionType::MultiIconList, "multi_icon_list", "Icon Multi-List", list(SectionListContent::Icons, true)},
	{SectionType::Paragraph, "paragraph", "Paragraph", only(SectionKind::Paragraph)},
	{SectionType::QrCode, "qr_code", "QR Code", only(SectionKind::QrCode)},
	{SectionType::SectionDivider, "section_divider", "Section Divider", only(SectionKind::Divider)},
	{SectionType::Spacer, "spacer", "Spacer", only(SectionKind::Spacer)},
	{SectionType::StickyBlock, "sticky_block", "Sticky Ending Block", only(SectionKind::Sticky)},
	{SectionType::Action, "action", "Action", only(SectionKind::Action)},
	{SectionType::PageBreak, "page_break", "Page Break", only(SectionKind::PageBreak)},
	{SectionType::Group, "group", "Group", only(SectionKind::Group)},
	{SectionType::Row, "row", "Side by Side", only(SectionKind::Row)},
	{SectionType::Table, "table", "Table", only(SectionKind::Table)},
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

SectionShape shapeOf(SectionType type)
{
	return sectionTypeInfo(type).shape;
}

SectionType typeOf(const SectionShape &shape)
{
	if (shape.isHeading()) {
		if (shape.logo == SectionLogo::Only)
			return shape.title ? SectionType::LogoTitle : SectionType::LogoHeader;
		if (shape.subtitle && shape.logo == SectionLogo::Beside)
			return shape.title ? SectionType::TitleWithSubtitleAndLogo
					   : SectionType::HeaderWithSubtitleAndLogo;
		if (shape.subtitle)
			return shape.title ? SectionType::TitleWithSubtitle : SectionType::HeaderWithSubtitle;
		if (shape.logo == SectionLogo::Beside)
			return shape.title ? SectionType::TitleWithLogo : SectionType::HeaderWithLogo;
		return shape.title ? SectionType::Title : SectionType::Header;
	}

	/* Every other name is its kind, and a list's is its kind, what it holds and whether it has columns. */
	for (const auto &info : kSectionTypes) {
		if (info.shape.kind == shape.kind && (!shape.isList() || (info.shape.content == shape.content &&
									  info.shape.multiColumn == shape.multiColumn)))
			return info.type;
	}
	return SectionType::Title;
}

SectionType baseTypeOf(const SectionShape &shape)
{
	if (shape.isHeading())
		return shape.title ? SectionType::Title : SectionType::Header;
	return shape.isList() ? SectionType::TextList : typeOf(shape);
}

bool SectionShape::operator==(const SectionShape &other) const
{
	return typeOf(*this) == typeOf(other);
}

bool SectionShape::usesText() const
{
	switch (kind) {
	case SectionKind::Heading:
		return logo != SectionLogo::Only;
	case SectionKind::List:
		return content != SectionListContent::Logos;
	case SectionKind::Bridged:
	case SectionKind::Paragraph:
	case SectionKind::Table:
	case SectionKind::QrCode:
		return true;
	default:
		return false;
	}
}

bool SectionShape::usesLogos() const
{
	if (isHeading())
		return logo != SectionLogo::None;
	return holds(SectionListContent::Logos) || usesCards() || usesIcons();
}

bool SectionShape::usesSubtitles() const
{
	/* A stack's second line *is* the subtitle of a pair, and a card is a pair with a picture over it. */
	if (isHeading())
		return subtitle && logo != SectionLogo::Only;
	return holds(SectionListContent::Pairs) || stacksLines() || usesCards();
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

namespace {

/* The characters a backslash makes literal. */
bool escapable(QChar c)
{
	return c == QLatin1Char('\\') || c == QLatin1Char('{') || c == QLatin1Char('*');
}

} // namespace

QString escapeMarkup(const QString &text)
{
	QString out;
	out.reserve(text.size());
	for (const QChar c : text) {
		if (escapable(c))
			out += QLatin1Char('\\');
		out += c;
	}
	return out;
}

QString expandVariables(const QString &text, const QVector<Variable> &variables, bool asMarkup)
{
	QString out;
	out.reserve(text.size());
	const int size = text.size();

	for (int i = 0; i < size; ++i) {
		const QChar c = text.at(i);

		if (c == QLatin1Char('\\') && i + 1 < size && escapable(text.at(i + 1))) {
			if (asMarkup)
				out += c;
			out += text.at(++i);
			continue;
		}

		const int close = c == QLatin1Char('{') ? text.indexOf(QLatin1Char('}'), i) : -1;
		const QString name = close > i ? text.mid(i + 1, close - i - 1).trimmed() : QString();
		const auto found =
			name.isEmpty() || name.startsWith(kIconScheme)
				? variables.end()
				: std::find_if(variables.begin(), variables.end(), [&](const Variable &variable) {
					  return variable.name.compare(name, Qt::CaseInsensitive) == 0;
				  });
		if (found != variables.end()) {
			out += asMarkup ? escapeMarkup(found->value) : found->value;
			i = close;
		} else {
			out += c;
		}
	}
	return out;
}

RichText parseMarkup(const QString &markup)
{
	/* A toggle (italic 0, bold 1) or an icon (2), and where in the text it falls. */
	struct Mark {
		int at;
		int kind;
		QString icon;
	};
	RichText out;
	QVector<Mark> marks;
	bool open[2] = {false, false};
	const int size = markup.size();
	out.text.reserve(size);

	for (int i = 0; i < size; ++i) {
		const QChar c = markup.at(i);

		if (c == QLatin1Char('\\') && i + 1 < size && escapable(markup.at(i + 1))) {
			out.text += markup.at(++i);
			continue;
		}

		const int close = c == QLatin1Char('{') ? markup.indexOf(QLatin1Char('}'), i) : -1;
		const QString name = close > i ? markup.mid(i + 1, close - i - 1).trimmed() : QString();
		if (name.startsWith(kIconScheme) && name.size() > kIconScheme.size()) {
			marks.append({static_cast<int>(out.text.size()), 2, name.mid(kIconScheme.size())});
			out.text += QChar(QChar::ObjectReplacementCharacter);
			i = close;
			continue;
		}

		if (c == QLatin1Char('*')) {
			const int bold = i + 1 < size && markup.at(i + 1) == c ? 1 : 0;
			const int length = bold + 1;
			const bool fits = open[bold] ? (i > 0 && !markup.at(i - 1).isSpace())
						     : (i + length < size && !markup.at(i + length).isSpace());
			if (fits) {
				marks.append({static_cast<int>(out.text.size()), bold, {}});
				open[bold] = !open[bold];
				i += bold;
				continue;
			}
		}

		out.text += c;
	}

	/* A toggle never closed was never markup: its stars go back as they were typed. */
	for (int kind = 0; kind < 2; ++kind) {
		if (!open[kind])
			continue;
		const auto last =
			std::find_if(marks.rbegin(), marks.rend(), [&](const Mark &mark) { return mark.kind == kind; });
		out.text.insert(last->at, QString(kind + 1, QLatin1Char('*')));
		for (auto later = last.base(); later != marks.end(); ++later)
			later->at += kind + 1;
		marks.erase(std::next(last).base());
	}

	bool on[2] = {false, false};
	int from = 0;
	const auto closeRun = [&](int to) {
		if ((on[0] || on[1]) && to > from)
			out.runs.append({from, to - from, on[1], on[0], {}});
		from = to;
	};
	for (const Mark &mark : std::as_const(marks)) {
		closeRun(mark.at);
		if (mark.kind == 2) {
			out.runs.append({mark.at, 1, false, false, mark.icon});
			from = mark.at + 1;
		} else {
			on[mark.kind] = !on[mark.kind];
		}
	}
	closeRun(out.text.size());
	return out;
}

QString RichText::plain() const
{
	QString out = text;
	for (auto run = runs.rbegin(); run != runs.rend(); ++run) {
		if (!run->icon.isEmpty())
			out.remove(run->start, 1);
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
	if (section.type() == SectionType::Bridged)
		return section.rowSubtitles;

	return section.shape.usesSubtitles();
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

namespace {

bool is(const Section &section, SectionKind kind)
{
	return section.shape.kind == kind;
}

/* A heading with a logo beside its text, which is what the logo's side, gap and placement are about. */
bool logoBeside(const Section &section)
{
	return section.shape.isHeading() && section.shape.logo == SectionLogo::Beside;
}

/* A leader is drawn by a bridged list, and by a heading whose logo is bridged across to it. */
bool usesBridge(const Section &section)
{
	return is(section, SectionKind::Bridged) ||
	       (logoBeside(section) && section.logoPlacement == LogoPlacement::Bridged);
}

/* An empty leader has nothing to repeat or stretch, whatever its fill is set to. */
BridgeFill bridgeFillOf(const Section &section)
{
	return bridgeTypeIsEmpty(section.bridgeType) ? BridgeFill::Fixed : section.bridgeFill;
}

/* Everything but a sticky block and a marker has a box of its own to be sized and placed. */
bool placeable(const Section &section)
{
	return !is(section, SectionKind::Sticky) && !section.shape.isMarker();
}

} // namespace

/*
 * Every plain setting, with the sections that have a use for it. Adding one is a line here, a
 * member on Section, and -- for a row in the editor -- a widget bound to its key.
 */
const QVector<Field<Section>> &sectionFields()
{
	using S = Section;
	constexpr double kAny = 1e9;
	constexpr int kMany = 1 << 30;
	static const QVector<Field<S>> fields = {
		value("label", &S::label),
		value("text", &S::text),
		value("secondary_text", &S::secondaryText),
		value("visible", &S::visible),
		object("logo", &S::logo),
		choice("logo_side", &S::logoSide, logoSideId, logoSideFromId, 2).when([](const S &s) {
			return logoBeside(s) || s.shape.usesIcons();
		}),
		choice("logo_placement", &S::logoPlacement, logoPlacementId, logoPlacementFromId, 3)
			.when([](const S &s) { return logoBeside(s); }),
		value("logo_gap", &S::logoGap).when([](const S &s) {
			return logoBeside(s) || s.shape.usesCards() || s.shape.usesIcons() ||
			       is(s, SectionKind::QrCode);
		}),

		choice("bridge_type", &S::bridgeType, bridgeTypeId, bridgeTypeFromId).when([](const S &s) {
			return usesBridge(s);
		}),
		value("bridge", &S::bridge).when([](const S &s) {
			return usesBridge(s) && !bridgeTypeUsesArt(s.bridgeType) && !bridgeTypeIsEmpty(s.bridgeType);
		}),
		value("bridge_svg", &S::bridgeSvg).when([](const S &s) {
			return usesBridge(s) && bridgeTypeUsesFile(s.bridgeType);
		}),
		value("bridge_thickness", &S::bridgeThickness).when([](const S &s) {
			return usesBridge(s) && bridgeTypeUsesArt(s.bridgeType);
		}),
		value("bridge_offset", &S::bridgeOffset).when([](const S &s) {
			return usesBridge(s) && bridgeTypeUsesArt(s.bridgeType);
		}),
		value("bridge_gap", &S::bridgeGap, 0.0, kAny).when([](const S &s) {
			return usesBridge(s) && bridgeTypeUsesArt(s.bridgeType);
		}),
		value("bridge_min_gap", &S::bridgeMinGap, 0.0, kAny).when([](const S &s) {
			return is(s, SectionKind::Bridged) && bridgeTypeIsEmpty(s.bridgeType);
		}),
		value("bridge_tint", &S::bridgeTint).when([](const S &s) {
			return usesBridge(s) && bridgeTypeUsesFile(s.bridgeType);
		}),
		choice("bridge_fill", &S::bridgeFill, bridgeFillId, bridgeFillFromId, 3).when([](const S &s) {
			return usesBridge(s) && !bridgeTypeIsEmpty(s.bridgeType);
		}),
		choice("bridge_sizing", &S::bridgeSizing, bridgeSizingId, bridgeSizingFromId, 2).when([](const S &s) {
			return is(s, SectionKind::Bridged);
		}),
		value("bridge_split", &S::bridgeSplit, 0.0, 1.0).when([](const S &s) {
			return is(s, SectionKind::Bridged) && s.bridgeSizing == BridgeSizing::Split;
		}),
		choice("bridge_row_align", &S::bridgeRowAlign, hAlignId, hAlignFromId, 3).when([](const S &s) {
			return is(s, SectionKind::Bridged) && s.bridgeSizing == BridgeSizing::Natural &&
			       bridgeFillOf(s) == BridgeFill::Fixed;
		}),
		value("bridge_span_empty", &S::bridgeSpanEmpty).when([](const S &s) {
			return is(s, SectionKind::Bridged) && bridgeFillOf(s) != BridgeFill::Fixed;
		}),
		value("row_subtitles", &S::rowSubtitles).when([](const S &s) { return is(s, SectionKind::Bridged); }),

		value("table_header", &S::tableHeader).when([](const S &s) { return is(s, SectionKind::Table); }),
		choice("entry_sort", &S::entrySort, entrySortId, entrySortFromId, 3).when([](const S &s) {
			return s.shape.usesEntries();
		}),
		choice("entry_sort_key", &S::entrySortKey, entrySortKeyId, entrySortKeyFromId, 3).when([](const S &s) {
			return s.shape.usesEntries() && s.entrySort != EntrySort::None;
		}),
		value("dedupe_entries", &S::dedupeEntries).when([](const S &s) { return s.shape.usesEntries(); }),
		value("balance_columns", &S::balanceColumns).when([](const S &s) { return s.shape.usesColumns(); }),
		object("binding", &S::binding),
		choice("cell_align", &S::cellAlign, stickyAnchorId, stickyAnchorFromId, 3).when([](const S &s) {
			return is(s, SectionKind::Row);
		}),
		choice("condition", &S::condition, sectionConditionId, sectionConditionFromId, 4).when([](const S &s) {
			return !s.shape.isMarker();
		}),
		value("condition_variable", &S::conditionVariable).when([](const S &s) {
			return s.condition == SectionCondition::VariableSet ||
			       s.condition == SectionCondition::VariableEmpty;
		}),

		value("columns", &S::columns, 1, kMany).when([](const S &s) { return s.shape.isList(); }),
		value("column_gap", &S::columnGap).when([](const S &s) {
			return s.shape.usesColumns() || is(s, SectionKind::Table) || is(s, SectionKind::Row);
		}),
		value("entry_gap", &S::entryGap, 0, kMany).when([](const S &s) { return s.shape.usesEntries(); }),
		value("subtitle_gap", &S::subtitleGap, 0, kMany).when([](const S &s) {
			return sectionStacksSubtitles(s);
		}),
		value("subtitle_first", &S::subtitleFirst),
		value("fill_across", &S::fillAcross).when([](const S &s) { return s.shape.usesColumns(); }),
		value("padding_top", &S::paddingTop),
		value("padding_bottom", &S::paddingBottom),
		value("margin_x", &S::marginX),
		value("content_offset_x", &S::contentOffsetX),
		value("indent_step", &S::indentStep).when([](const S &s) { return s.shape.usesEntries(); }),
		value("section_width", &S::sectionWidth, 0.0, 1.0).when([](const S &s) { return placeable(s); }),
		choice("section_align", &S::sectionAlign, hAlignId, hAlignFromId, 3).when([](const S &s) {
			return placeable(s);
		}),
		value("spacer_height", &S::spacerHeight, 0, kMany).when([](const S &s) {
			return is(s, SectionKind::Spacer);
		}),
		value("paragraph_gap", &S::paragraphGap, 0, 4096).when([](const S &s) {
			return is(s, SectionKind::Paragraph);
		}),
		value("justify_text", &S::justifyText).when([](const S &s) { return is(s, SectionKind::Paragraph); }),

		value("qr_text", &S::qrText).when([](const S &s) { return is(s, SectionKind::QrCode); }),
		value("qr_size", &S::qrSize, 21, 8192).when([](const S &s) { return is(s, SectionKind::QrCode); }),
		value("qr_quiet_zone", &S::qrQuietZone, 0, 16).when([](const S &s) {
			return is(s, SectionKind::QrCode);
		}),
		choice("qr_error_correction", &S::qrErrorCorrection, qrErrorCorrectionId, qrErrorCorrectionFromId, 4)
			.when([](const S &s) { return is(s, SectionKind::QrCode); }),
		value("qr_foreground", &S::qrForeground),
		value("qr_background", &S::qrBackground).when([](const S &s) { return is(s, SectionKind::QrCode); }),
		object("qr_design", &S::qrDesign),
		value("icon_scale", &S::iconScale, 0.1, 10.0).when([](const S &s) { return s.shape.usesIcons(); }),

		choice("sticky_entrance", &S::stickyEntrance, stickyEntranceId, stickyEntranceFromId, 2)
			.when([](const S &s) { return is(s, SectionKind::Sticky); }),
		value("sticky_fade_in", &S::stickyFadeIn, 0.0, kAny).when([](const S &s) {
			return is(s, SectionKind::Sticky) && stickyEntranceWaitsForRoll(s.stickyEntrance);
		}),
		choice("sticky_anchor", &S::stickyAnchor, stickyAnchorId, stickyAnchorFromId, 3).when([](const S &s) {
			return is(s, SectionKind::Sticky);
		}),
		value("sticky_canvas_position", &S::stickyCanvasPosition, 0.0, 1.0).when([](const S &s) {
			return is(s, SectionKind::Sticky);
		}),
		value("sticky_offset", &S::stickyOffset).when([](const S &s) { return is(s, SectionKind::Sticky); }),
		value("sticky_hold", &S::stickyHold, 0.0, kAny).when([](const S &s) {
			return is(s, SectionKind::Sticky) && !s.stickyHoldForever;
		}),
		value("sticky_hold_forever", &S::stickyHoldForever).when([](const S &s) {
			return is(s, SectionKind::Sticky);
		}),
		choice("sticky_release", &S::stickyRelease, stickyReleaseId, stickyReleaseFromId).when([](const S &s) {
			return is(s, SectionKind::Sticky);
		}),
		value("action_line", &S::actionLine, 0.0, 1.0).when([](const S &s) {
			return is(s, SectionKind::Action);
		}),

		value("use_secondary_style", &S::useSecondaryStyle),
		value("use_bridge_style", &S::useBridgeStyle),
		value("style_preset", &S::stylePresetName),
		value("secondary_style_preset", &S::secondaryStylePresetName),
		value("bridge_style_preset", &S::bridgeStylePresetName),
		value("row_subtitle_style_preset", &S::rowSubtitleStylePresetName),
		value("row_secondary_subtitle_style_preset", &S::rowSecondarySubtitleStylePresetName),
		object("style", &S::style),
	};
	return fields;
}

namespace {

/* A list of things that save themselves, one object each. Nothing is written for an empty one. */
template<typename List> void saveList(obs_data_t *data, const char *key, const List &list)
{
	if (list.empty())
		return;
	OBSDataArrayAutoRelease array = obs_data_array_create();
	for (const auto &item : list) {
		OBSDataAutoRelease entry = obs_data_create();
		item.save(entry);
		obs_data_array_push_back(array, entry);
	}
	obs_data_set_array(data, key, array);
}

void saveObject(obs_data_t *data, const char *key, const TextStyle &style)
{
	OBSDataAutoRelease inner = obs_data_create();
	style.save(inner);
	obs_data_set_obj(data, key, inner);
}

/* A style that was saved, or the one a roll from before it existed would have drawn with. */
TextStyle loadStyle(obs_data_t *data, const char *key, const TextStyle &otherwise)
{
	OBSDataAutoRelease inner = obs_data_get_obj(data, key);
	TextStyle style = otherwise;
	if (inner)
		style.load(inner);
	return style;
}

} // namespace

void Section::save(obs_data_t *data) const
{
	obs_data_set_string(data, "type", sectionTypeId(type()));
	saveFields(sectionFields(), *this, data);

	saveObject(data, "secondary_style", secondaryStyle);
	saveObject(data, "bridge_style", bridgeStyle);
	saveObject(data, "row_subtitle_style", rowSubtitleStyle);
	saveObject(data, "row_secondary_subtitle_style", rowSecondarySubtitleStyle);
	{
		OBSDataAutoRelease dividerData = obs_data_create();
		divider.save(dividerData);
		obs_data_set_obj(data, "divider", dividerData);
	}

	if (!tableColumns.isEmpty()) {
		OBSDataArrayAutoRelease array = obs_data_array_create();
		for (const TableColumn &column : tableColumns) {
			OBSDataAutoRelease item = obs_data_create();
			obs_data_set_string(item, "header", column.header.toUtf8().constData());
			obs_data_set_string(item, "align", hAlignId(column.align));
			obs_data_set_double(item, "weight", column.weight);
			obs_data_array_push_back(array, item);
		}
		obs_data_set_array(data, "table_columns", array);
	}
	if (!actions.isEmpty()) {
		OBSDataArrayAutoRelease array = obs_data_array_create();
		for (const EndingActionConfig &action : actions) {
			OBSDataAutoRelease item = obs_data_create();
			action.save(item, "");
			obs_data_array_push_back(array, item);
		}
		obs_data_set_array(data, "actions", array);
	}

	/* Always written, empty or not: a list with nothing in it is still the section's list. */
	OBSDataArrayAutoRelease entryArray = obs_data_array_create();
	for (const Entry &entry : entries) {
		OBSDataAutoRelease item = obs_data_create();
		entry.save(item);
		obs_data_array_push_back(entryArray, item);
	}
	obs_data_set_array(data, "entries", entryArray);
	saveList(data, "backgrounds", backgrounds);
	saveList(data, "children", children);
}

void Section::load(obs_data_t *data)
{
	setType(sectionTypeFromId(obs_data_get_string(data, "type"), SectionType::Title));
	loadFields(sectionFields(), *this, data);
	if (bridgeThickness <= 0.0)
		bridgeThickness = 4.0;

	/*
	 * A style that was never saved is seeded from the one it would have been drawn in before it
	 * existed: the second style and the bridge's from the first, and a row's subtitles from the
	 * line they sit under, smaller and lighter.
	 */
	const auto seedSubtitleStyle = [](const TextStyle &from) {
		TextStyle seeded = from;
		seeded.pixelSize = std::max(1, static_cast<int>(std::lround(from.pixelSize * 0.7)));
		seeded.bold = false;
		return seeded;
	};
	secondaryStyle = loadStyle(data, "secondary_style", style);
	bridgeStyle = loadStyle(data, "bridge_style", style);
	rowSubtitleStyle = loadStyle(data, "row_subtitle_style", seedSubtitleStyle(style));
	rowSecondarySubtitleStyle = loadStyle(data, "row_secondary_subtitle_style",
					      seedSubtitleStyle(useSecondaryStyle ? secondaryStyle : style));
	{
		OBSDataAutoRelease dividerData = obs_data_get_obj(data, "divider");
		if (dividerData)
			divider.load(dividerData);
		else
			divider = Divider::fromLegacy(data);
	}

	tableColumns.clear();
	loadArray(data, "table_columns", [&](obs_data_t *item) {
		if (tableColumns.size() < kMaxTableColumns)
			tableColumns.append(TableColumn{QString::fromUtf8(obs_data_get_string(item, "header")),
							hAlignFromId(obs_data_get_string(item, "align"), HAlign::Left),
							std::clamp(obs_data_get_double(item, "weight"), 0.05, 100.0)});
	});
	actions.clear();
	loadArray(data, "actions", [&](obs_data_t *item) { actions.emplace_back().load(item, ""); });
	entries.clear();
	loadArray(data, "entries", [&](obs_data_t *item) { entries.emplace_back().load(item); });

	backgrounds.clear();
	loadArray(data, "backgrounds", [&](obs_data_t *item) {
		SectionBackground entry;
		entry.load(item);
		/* One panel a slot: the first one in the file wins. */
		if (!hasBackground(entry.slot))
			backgrounds.append(entry);
	});

	/* No deeper than the cap, however deep a hand-written file goes; see kMaxSectionDepth. */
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
	section.setType(type);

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

	switch (type()) {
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
		return text.isEmpty() ? QString::fromUtf8(sectionTypeName(type())) : text;

	case SectionType::LogoTitle:
	case SectionType::LogoHeader:
		return logo.isEmpty() ? QString::fromUtf8(sectionTypeName(type()))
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
			       ? QString::fromUtf8(sectionTypeName(type()))
			       : QStringLiteral("%1 (%2)").arg(QString::fromUtf8(sectionTypeName(type())),
							       QString::fromUtf8(dividerShapeName(line)));
	}

	case SectionType::Paragraph: {
		/* Named by its opening words, which is what a reader will recognize it by. */
		const QString opening = text.simplified();
		if (opening.isEmpty())
			return QString::fromUtf8(sectionTypeName(type()));
		return opening.size() > 32 ? opening.left(31) + QChar(0x2026) : opening;
	}

	case SectionType::QrCode:
		return qrText.isEmpty()
			       ? QString::fromUtf8(sectionTypeName(type()))
			       : QStringLiteral("%1: %2").arg(QString::fromUtf8(sectionTypeName(type())), qrText);

	case SectionType::Spacer:
		return QStringLiteral("%1 (%2 px)").arg(QString::fromUtf8(sectionTypeName(type()))).arg(spacerHeight);

	case SectionType::Action: {
		/* Named by what it does, since that is the only thing about it there is to tell apart. */
		const QString name = QString::fromUtf8(sectionTypeName(type()));
		if (actions.isEmpty())
			return QStringLiteral("%1 (none)").arg(name);
		if (actions.size() == 1)
			return QStringLiteral("%1: %2").arg(name, actions.front().summary());
		return QStringLiteral("%1: %2 +%3").arg(name, actions.front().summary()).arg(actions.size() - 1);
	}

	case SectionType::PageBreak:
		return QString::fromUtf8(sectionTypeName(type()));

	case SectionType::Group:
	case SectionType::Row:
	case SectionType::StickyBlock:
		/*
		 * Named by what it holds rather than by how long it holds for: the list is a list of
		 * content, and the children are indented under it saying the same thing in more detail.
		 */
		return QStringLiteral("%1 (%2)")
			.arg(QString::fromUtf8(sectionTypeName(type())))
			.arg(static_cast<int>(children.size()));

	default:
		break;
	}

	return QStringLiteral("%1 (%2)").arg(QString::fromUtf8(sectionTypeName(type()))).arg(entries.size());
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

/* What a text of the resolved document reads as; see Document::resolved. */
QString plainOf(const QString &markup)
{
	return parseMarkup(markup).plain();
}

bool isBlank(const QString &text)
{
	return plainOf(text).trimmed().isEmpty();
}

/* Whether a section has anything to show, for SectionCondition::HasContent. */
bool hasContent(const Section &section)
{
	if (section.shape.holdsSections()) {
		/* Judged by its lists when it has any, so a heading does not keep an empty list's group. */
		bool lists = false, listed = false, other = false;
		const std::function<void(const Section &)> walk = [&](const Section &parent) {
			for (const Section &child : parent.children) {
				if (!child.visible)
					continue;
				if (child.shape.holdsSections()) {
					walk(child);
				} else if (child.shape.usesEntries()) {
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
	if (section.shape.usesEntries()) {
		return std::any_of(section.entries.begin(), section.entries.end(), [](const Entry &entry) {
			return !entry.logo.isEmpty() || !isBlank(entry.text) || !isBlank(entry.secondaryText) ||
			       !isBlank(entry.subtitle) || !isBlank(entry.secondarySubtitle);
		});
	}
	if (section.type() == SectionType::QrCode)
		return !section.qrText.trimmed().isEmpty();
	if (section.shape.usesText())
		return !isBlank(section.text) || !isBlank(section.secondaryText);
	return !section.shape.usesLogos() || !section.logo.isEmpty();
}

/* What a list is sorted by. A surname sorts ahead of the rest of the name it ends. */
QString sortKey(const Entry &entry, EntrySortKey key)
{
	const QString text = plainOf(key == EntrySortKey::Secondary ? entry.secondaryText : entry.text).simplified();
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
				key += QChar(0x1f) + plainOf(entry.cell(column)).simplified().toCaseFolded();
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

QString ListBinding::feed() const
{
	static const QString scheme = QStringLiteral("feed:");
	const QString name = source.trimmed();
	return name.startsWith(scheme, Qt::CaseInsensitive) ? name.mid(scheme.size()).trimmed() : QString();
}

QVector<Entry> ListBinding::read(const CsvTable &table, bool skipEmpty) const
{
	enum { None, Text, LastText = 4, LogoPath, LogoHeight, Cell };

	QVector<Entry> entries;
	for (int row = header && !table.isEmpty() ? 1 : 0; row < table.size(); ++row) {
		const QStringList &cells = table.at(row);

		Entry entry;
		bool hasContent = false;
		for (int column = 0; column < cells.size(); ++column) {
			if (!mapping.isEmpty() && column >= mapping.size())
				break;
			const int field = mapping.isEmpty() ? Text + column : mapping.at(column).toInt();
			const QString value = cells.at(column).trimmed();
			if (field <= None)
				continue;

			/* The four texts are a row's first four cells, whatever the list calls them. */
			if (mapping.isEmpty() || field <= LastText)
				entry.setCell(field - Text, value);
			else if (field == LogoPath)
				entry.logo.path = value;
			else if (field >= Cell)
				entry.setCell(field - Cell, value);
			else if (const int height = value.toInt(); height > 0)
				entry.logo.maxHeight = height;

			hasContent = hasContent || !value.isEmpty();
		}

		if (!skipEmpty || hasContent)
			entries.append(entry);
	}
	return entries;
}

void ListBinding::save(obs_data_t *data) const
{
	putValue(data, "source", source);
	putValue(data, "header", header);
	putValue(data, "live", live);
	saveStrings(data, "mapping", mapping);
}

void ListBinding::load(obs_data_t *data)
{
	getValue(data, "source", source);
	getValue(data, "header", header);
	getValue(data, "live", live);
	mapping = loadStrings(data, "mapping");
}

namespace {

/* Every section of the roll, containers and what they hold alike. */
template<typename Sections, typename Visit> void eachSection(Sections &sections, const Visit &visit)
{
	for (auto &section : sections) {
		visit(section);
		eachSection(section.children, visit);
	}
}

template<typename Mine, typename Theirs> void takeRows(Mine &mine, const Theirs &theirs)
{
	if (std::size(mine) != std::size(theirs))
		return;
	auto other = std::begin(theirs);
	for (Section &section : mine) {
		if (section.binding.isBound() && section.binding == other->binding)
			section.entries = other->entries;
		takeRows(section.children, other->children);
		++other;
	}
}

} // namespace

bool Document::fillLists(const std::function<const CsvTable *(const ListBinding &)> &rows, bool append)
{
	bool changed = false;
	eachSection(sections, [&](Section &section) {
		const CsvTable *table = section.binding.isBound() ? rows(section.binding) : nullptr;
		if (!table)
			return;
		const QVector<Entry> entries =
			(append ? section.entries : QVector<Entry>()) + section.binding.read(*table);
		changed = changed || entries != section.entries;
		section.entries = entries;
	});
	return changed;
}

void Document::takeBoundRows(const Document &from)
{
	takeRows(sections, from.sections);
}

QStringList Document::listSources(bool liveOnly) const
{
	QStringList sources;
	eachSection(sections, [&](const Section &section) {
		const ListBinding &binding = section.binding;
		if (binding.isBound() && binding.feed().isEmpty() && (binding.live || !liveOnly) &&
		    !sources.contains(binding.source))
			sources.append(binding.source);
	});
	return sources;
}

Document Document::resolved() const
{
	Document out = *this;
	const QVector<Variable> all = variables + ambientVariables;

	const std::function<void(Section &)> walk = [&](Section &section) {
		for (Section &child : section.children)
			walk(child);

		{
			/*
			 * Every text leaves here as markup, whichever way the roll is set: with markup on,
			 * as typed with its variables filled in; with it off, escaped so that it reads as
			 * exactly what was typed. The renderer then has one thing to read and no flag to ask.
			 */
			const auto read = [&](QString &text) {
				text = markup ? expandVariables(text, all) : escapeMarkup(text);
			};
			read(section.text);
			read(section.secondaryText);
			if (markup)
				section.qrText = expandVariables(section.qrText, all, false);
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
		const bool dividerText = section.type() == SectionType::SectionDivider && section.divider.hasText();

		if (!section.shape.usesText() && !dividerText)
			return;

		/* A code with no caption draws no text at all. */
		if (section.type() == SectionType::QrCode && section.text.isEmpty())
			return;

		consider(effectiveStyle(section));
		consider(effectiveSecondaryStyle(section));

		/*
		 * The subtitles of a bridged row are asked for the same reason a divider's text is:
		 * they are drawn only when the section turns them on, and a family reported for a
		 * roll that never draws it is a font hunt with nothing at the end of it.
		 */
		if (sectionStacksSubtitles(section) && section.type() == SectionType::Bridged) {
			consider(effectiveRowSubtitleStyle(section));
			consider(effectiveRowSecondarySubtitleStyle(section));
		}

		/* A stack's third and fourth lines, the same two styles, drawn whenever they hold text. */
		if (section.shape.stacksLines()) {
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
