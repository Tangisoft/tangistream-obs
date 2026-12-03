#pragma once
// TangiStream's API (/api/v1, Bearer token from device sign-in) over libcurl.
// Not Qt's network: OBS for Windows ships Qt6Network without Qt's TLS backends, so
// every HTTPS call failed with "TLS initialization failed". OBS ships libcurl itself
// (Windows: bin/64bit/libcurl.dll on Schannel; macOS and Linux: the system's).
//
// Each call runs on a worker thread; `done` runs on the UI thread with the HTTP status
// (0 = no answer), the JSON body and an error in words.
#include <atomic>
#include <functional>
#include <memory>

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QThreadPool>

/** A call in flight: abort() stops it (done then gets status 0, "stopped") */
class TsCall {
public:
	void abort() { aborted = true; }
	std::atomic<bool> aborted{false};
	/** bytes of the body sent so far (the speed test reads it) */
	std::atomic<qint64> sent{0};
};

class TsApi : public QObject {
	Q_OBJECT

public:
	using Done = std::function<void(int status, const QJsonObject &body, const QString &error)>;

	explicit TsApi(QObject *parent = nullptr);
	~TsApi() override;
	void setServer(const QString &s) { server = s; }
	void setToken(const QString &t) { token = t; }
	QString serverUrl() const { return server; }

	std::shared_ptr<TsCall> get(const QString &path, Done done);
	std::shared_ptr<TsCall> post(const QString &path, const QJsonObject &body, Done done);
	/** raw bytes, for the speed test */
	std::shared_ptr<TsCall> upload(const QString &path, const QByteArray &data, Done done);

private:
	std::shared_ptr<TsCall> send(const QByteArray &verb, const QString &path, const QByteArray &body,
				     const QByteArray &contentType, long timeoutMs, Done done);
	QThreadPool pool;
	QString server;
	QString token;
	/** set when OBS closes: calls still running stop, and nothing calls back into a dead dock */
	std::shared_ptr<std::atomic<bool>> closing = std::make_shared<std::atomic<bool>>(false);
};
