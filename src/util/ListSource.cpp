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

#include "util/ListSource.hpp"

#include <QEventLoop>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QUrl>
#include <QUrlQuery>

namespace closingtime {

bool readListSource(const QString &source, QChar delimiter, CsvTable *table, QString *error)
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

} // namespace closingtime
