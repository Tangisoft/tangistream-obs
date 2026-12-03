#include "ts-api.hpp"

#include <plugin-support.h>

#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

TsApi::TsApi(QObject *parent) : QObject(parent) {}

QNetworkReply *TsApi::get(const QString &path, Done done)
{
	return send("GET", path, {}, {}, 15000, std::move(done));
}

QNetworkReply *TsApi::post(const QString &path, const QJsonObject &body, Done done)
{
	return send("POST", path, QJsonDocument(body).toJson(QJsonDocument::Compact), "application/json", 15000,
		    std::move(done));
}

QNetworkReply *TsApi::upload(const QString &path, const QByteArray &data, std::function<void(qint64)> progress,
			     Done done)
{
	QNetworkReply *r = send("POST", path, data, "application/octet-stream", 60000, std::move(done));
	connect(r, &QNetworkReply::uploadProgress, this, [progress](qint64 sent, qint64) { progress(sent); });
	return r;
}

QNetworkReply *TsApi::send(const QByteArray &verb, const QString &path, const QByteArray &body,
			   const QByteArray &contentType, int timeoutMs, Done done)
{
	QNetworkRequest req(QUrl(server + path));
	req.setTransferTimeout(timeoutMs);
	req.setHeader(QNetworkRequest::UserAgentHeader, QByteArray("TangiStream-OBS/") + PLUGIN_VERSION);
	if (!contentType.isEmpty())
		req.setHeader(QNetworkRequest::ContentTypeHeader, contentType);
	if (!token.isEmpty())
		req.setRawHeader("Authorization", "Bearer " + token.toUtf8());
	QNetworkReply *r = nam.sendCustomRequest(req, verb, body);
	connect(r, &QNetworkReply::finished, this, [r, done]() {
		r->deleteLater();
		int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		QJsonObject json = QJsonDocument::fromJson(r->readAll()).object();
		QString error;
		if (status == 0)
			error = r->errorString();
		else if (status >= 400)
			error = json.value("error").toString(QString("HTTP %1").arg(status));
		done(status, json, error);
	});
	return r;
}
