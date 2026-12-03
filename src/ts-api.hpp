#pragma once
// TangiStream's API (/api/v1, Bearer token from device sign-in). Every call is
// async on the UI thread; the callback gets the HTTP status (0 = no answer), the
// JSON body and an error in words.
#include <functional>

#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>

class QNetworkReply;

class TsApi : public QObject {
	Q_OBJECT

public:
	using Done = std::function<void(int status, const QJsonObject &body, const QString &error)>;

	explicit TsApi(QObject *parent = nullptr);
	void setServer(const QString &s) { server = s; }
	void setToken(const QString &t) { token = t; }
	QString serverUrl() const { return server; }

	QNetworkReply *get(const QString &path, Done done);
	QNetworkReply *post(const QString &path, const QJsonObject &body, Done done);
	/** raw bytes, for the speed test; progress(bytesSent) as it goes */
	QNetworkReply *upload(const QString &path, const QByteArray &data, std::function<void(qint64)> progress,
			      Done done);

private:
	QNetworkReply *send(const QByteArray &verb, const QString &path, const QByteArray &body,
			    const QByteArray &contentType, int timeoutMs, Done done);
	QNetworkAccessManager nam;
	QString server;
	QString token;
};
