#include "ts-api.hpp"

#include <obs-module.h>
#include <plugin-support.h>

#include <curl/curl.h>

#include <QJsonDocument>
#include <QPointer>

namespace {
struct Transfer {
	QByteArray body;
	qint64 readPos = 0;
	QByteArray response;
	std::shared_ptr<TsCall> call;
	std::shared_ptr<std::atomic<bool>> closing;
};

size_t onWrite(char *data, size_t size, size_t n, void *user)
{
	auto *t = static_cast<Transfer *>(user);
	// a body bigger than any answer we expect is not ours
	if (t->response.size() > (8 << 20))
		return 0;
	t->response.append(data, (qsizetype)(size * n));
	return size * n;
}

size_t onRead(char *buffer, size_t size, size_t n, void *user)
{
	auto *t = static_cast<Transfer *>(user);
	size_t left = (size_t)(t->body.size() - t->readPos);
	size_t len = (std::min)(size * n, left); // parenthesised: windows.h defines a min() macro
	memcpy(buffer, t->body.constData() + t->readPos, len);
	t->readPos += (qint64)len;
	return len;
}

int onProgress(void *user, curl_off_t, curl_off_t, curl_off_t, curl_off_t ulnow)
{
	auto *t = static_cast<Transfer *>(user);
	t->call->sent = (qint64)ulnow;
	return (t->call->aborted || *t->closing) ? 1 : 0;
}
} // namespace

TsApi::TsApi(QObject *parent) : QObject(parent)
{
	curl_global_init(CURL_GLOBAL_DEFAULT);
	pool.setMaxThreadCount(4);
}

TsApi::~TsApi()
{
	*closing = true;
	// running calls see `closing` within a second (progress callback) and return
	pool.waitForDone(3000);
}

std::shared_ptr<TsCall> TsApi::get(const QString &path, Done done)
{
	return send("GET", path, {}, {}, 15000, std::move(done));
}

std::shared_ptr<TsCall> TsApi::post(const QString &path, const QJsonObject &body, Done done)
{
	return send("POST", path, QJsonDocument(body).toJson(QJsonDocument::Compact), "application/json", 15000,
		    std::move(done));
}

std::shared_ptr<TsCall> TsApi::upload(const QString &path, const QByteArray &data, Done done)
{
	return send("POST", path, data, "application/octet-stream", 60000, std::move(done));
}

std::shared_ptr<TsCall> TsApi::send(const QByteArray &verb, const QString &path, const QByteArray &body,
				    const QByteArray &contentType, long timeoutMs, Done done)
{
	auto call = std::make_shared<TsCall>();
	QByteArray url = (server + path).toUtf8();
	QByteArray auth = token.isEmpty() ? QByteArray() : "Authorization: Bearer " + token.toUtf8();
	QPointer<TsApi> self(this);
	auto closingFlag = closing;

	pool.start([=]() {
		Transfer t;
		t.body = body;
		t.call = call;
		t.closing = closingFlag;
		CURL *c = curl_easy_init();
		struct curl_slist *headers = nullptr;
		if (!auth.isEmpty())
			headers = curl_slist_append(headers, auth.constData());
		if (!contentType.isEmpty())
			headers = curl_slist_append(headers, ("Content-Type: " + contentType).constData());
		// no "Expect: 100-continue" pause before the speed test's body
		headers = curl_slist_append(headers, "Expect:");
		curl_easy_setopt(c, CURLOPT_URL, url.constData());
		curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
		curl_easy_setopt(c, CURLOPT_USERAGENT, (QByteArray("TangiStream-OBS/") + PLUGIN_VERSION).constData());
		curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, timeoutMs);
		curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
		curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
		curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onWrite);
		curl_easy_setopt(c, CURLOPT_WRITEDATA, &t);
		curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
		curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, onProgress);
		curl_easy_setopt(c, CURLOPT_XFERINFODATA, &t);
#ifdef _WIN32
		// Schannel: the Windows certificate store, and no revocation lookups that
		// fail behind some firewalls and antivirus
		curl_easy_setopt(c, CURLOPT_SSL_OPTIONS, (long)(CURLSSLOPT_NATIVE_CA | CURLSSLOPT_NO_REVOKE));
#endif
		if (verb == "POST") {
			curl_easy_setopt(c, CURLOPT_POST, 1L);
			curl_easy_setopt(c, CURLOPT_READFUNCTION, onRead);
			curl_easy_setopt(c, CURLOPT_READDATA, &t);
			curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)t.body.size());
		}

		CURLcode rc = curl_easy_perform(c);
		long status = 0;
		curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
		curl_slist_free_all(headers);
		curl_easy_cleanup(c);

		QString error;
		if (rc == CURLE_ABORTED_BY_CALLBACK) {
			status = 0;
			error = "stopped";
		} else if (rc != CURLE_OK) {
			status = 0;
			error = QString::fromUtf8(curl_easy_strerror(rc));
		}
		QJsonObject json = QJsonDocument::fromJson(t.response).object();
		if (!error.isEmpty())
			obs_log(LOG_WARNING, "%s %s: %s", verb.constData(), url.constData(),
				error.toUtf8().constData());
		else if (status >= 400)
			error = json.value("error").toString(QString("HTTP %1").arg(status));
		if (*closingFlag || !self)
			return;
		QMetaObject::invokeMethod(
			self.data(),
			[self, done, status, json, error]() {
				if (self)
					done((int)status, json, error);
			},
			Qt::QueuedConnection);
	});
	return call;
}
