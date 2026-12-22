/*
Closing Time
Copyright (C) 2026 Voidscape Development <Eiondailey@live.com>

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#pragma once

#include <obs.hpp>

#include <QColor>
#include <QString>
#include <QVariant>
#include <QVector>

#include <algorithm>
#include <functional>

/*
 * A struct's fields, described once.
 *
 * A setting used to be written out in five places -- saved, loaded, clamped, shown in the editor,
 * hidden when its section has no use for it -- and adding one meant finding all five. A Field says
 * where the value lives, what it is called on disk, what range it may take and which sections use
 * it, and saving, loading and the editor's plain rows are loops over the table.
 *
 * A key that is not in the data leaves the field at what a default-constructed struct holds, so a
 * setting added later reads as its default from a roll saved before it existed, with nothing
 * written to say so.
 */
namespace closingtime {

enum class FieldKind { Bool, Int, Real, Text, Color, Choice, Other };

inline void putValue(obs_data_t *data, const char *key, bool value)
{
	obs_data_set_bool(data, key, value);
}
inline void putValue(obs_data_t *data, const char *key, int value)
{
	obs_data_set_int(data, key, value);
}
inline void putValue(obs_data_t *data, const char *key, double value)
{
	obs_data_set_double(data, key, value);
}
inline void putValue(obs_data_t *data, const char *key, const QString &value)
{
	obs_data_set_string(data, key, value.toUtf8().constData());
}
inline void putValue(obs_data_t *data, const char *key, const QColor &value)
{
	obs_data_set_int(data, key, static_cast<long long>(value.rgba()));
}

inline void getValue(obs_data_t *data, const char *key, bool &value)
{
	value = obs_data_get_bool(data, key);
}
inline void getValue(obs_data_t *data, const char *key, int &value)
{
	value = static_cast<int>(obs_data_get_int(data, key));
}
inline void getValue(obs_data_t *data, const char *key, double &value)
{
	value = obs_data_get_double(data, key);
}
inline void getValue(obs_data_t *data, const char *key, QString &value)
{
	value = QString::fromUtf8(obs_data_get_string(data, key));
}
inline void getValue(obs_data_t *data, const char *key, QColor &value)
{
	value = QColor::fromRgba(static_cast<QRgb>(obs_data_get_int(data, key)));
}

inline FieldKind kindOf(const bool *)
{
	return FieldKind::Bool;
}
inline FieldKind kindOf(const int *)
{
	return FieldKind::Int;
}
inline FieldKind kindOf(const double *)
{
	return FieldKind::Real;
}
inline FieldKind kindOf(const QString *)
{
	return FieldKind::Text;
}
inline FieldKind kindOf(const QColor *)
{
	return FieldKind::Color;
}

template<typename T> struct Field {
	const char *key = "";
	FieldKind kind = FieldKind::Other;

	std::function<void(const T &, obs_data_t *)> save;
	/* Called only when the key is there. */
	std::function<void(T &, obs_data_t *)> load;
	/* Puts back what a fresh T holds. */
	std::function<void(T &)> reset;

	/* The value as the editor handles it: a choice is its number. Empty for a field with no plain row. */
	std::function<QVariant(const T &)> get;
	std::function<void(T &, const QVariant &)> set;

	/* The range a number is held to, loaded or typed; equal for none. */
	double min = 0.0;
	double max = 0.0;
	/* A choice's ids, in the order of its values. */
	QVector<const char *> choices;
	/* Whether a given T has any use for the field; null for always. */
	bool (*uses)(const T &) = nullptr;

	Field &when(bool (*predicate)(const T &))
	{
		uses = predicate;
		return *this;
	}
};

/* A fresh T, for the values a missing key falls back to. */
template<typename T> const T &pristine()
{
	static const T fresh;
	return fresh;
}

/* A flag, a number, a string or a color. */
template<typename T, typename M> Field<T> value(const char *key, M T::*member)
{
	Field<T> field;
	field.key = key;
	field.kind = kindOf(static_cast<const M *>(nullptr));
	field.save = [=](const T &from, obs_data_t *data) {
		putValue(data, key, from.*member);
	};
	field.load = [=](T &into, obs_data_t *data) {
		getValue(data, key, into.*member);
	};
	field.reset = [=](T &into) {
		into.*member = pristine<T>().*member;
	};
	field.get = [=](const T &from) {
		return QVariant::fromValue(from.*member);
	};
	field.set = [=](T &into, const QVariant &to) {
		into.*member = to.value<M>();
	};
	return field;
}

/* A number held between two bounds. */
template<typename T, typename M> Field<T> value(const char *key, M T::*member, M min, M max)
{
	Field<T> field = value(key, member);
	field.min = min;
	field.max = max;
	field.load = [=](T &into, obs_data_t *data) {
		getValue(data, key, into.*member);
		into.*member = std::clamp(into.*member, min, max);
	};
	return field;
}

/* One of an enum's values, saved by its id. `count` is how many there are, counted up from zero. */
template<typename T, typename E>
Field<T> choice(const char *key, E T::*member, const char *(*id)(E), E (*fromId)(const char *, E), int count = 0)
{
	Field<T> field;
	field.key = key;
	field.kind = FieldKind::Choice;
	field.save = [=](const T &from, obs_data_t *data) {
		obs_data_set_string(data, key, id(from.*member));
	};
	field.load = [=](T &into, obs_data_t *data) {
		into.*member = fromId(obs_data_get_string(data, key), pristine<T>().*member);
	};
	field.reset = [=](T &into) {
		into.*member = pristine<T>().*member;
	};
	field.get = [=](const T &from) {
		return QVariant(static_cast<int>(from.*member));
	};
	field.set = [=](T &into, const QVariant &to) {
		into.*member = static_cast<E>(to.toInt());
	};
	for (int i = 0; i < count; ++i)
		field.choices.append(id(static_cast<E>(i)));
	return field;
}

/* A member that saves and loads itself, kept in an object of its own. */
template<typename T, typename M> Field<T> object(const char *key, M T::*member)
{
	Field<T> field;
	field.key = key;
	field.save = [=](const T &from, obs_data_t *data) {
		OBSDataAutoRelease inner = obs_data_create();
		(from.*member).save(inner);
		obs_data_set_obj(data, key, inner);
	};
	field.load = [=](T &into, obs_data_t *data) {
		OBSDataAutoRelease inner = obs_data_get_obj(data, key);
		into.*member = pristine<T>().*member;
		if (inner)
			(into.*member).load(inner);
	};
	field.reset = [=](T &into) {
		into.*member = pristine<T>().*member;
	};
	return field;
}

template<typename T> void saveFields(const QVector<Field<T>> &fields, const T &from, obs_data_t *data)
{
	for (const Field<T> &field : fields)
		field.save(from, data);
}

template<typename T> void loadFields(const QVector<Field<T>> &fields, T &into, obs_data_t *data)
{
	for (const Field<T> &field : fields) {
		if (obs_data_has_user_value(data, field.key))
			field.load(into, data);
		else
			field.reset(into);
	}
}

template<typename T> const Field<T> *findField(const QVector<Field<T>> &fields, const char *key)
{
	for (const Field<T> &field : fields) {
		if (qstrcmp(field.key, key) == 0)
			return &field;
	}
	return nullptr;
}

} // namespace closingtime
