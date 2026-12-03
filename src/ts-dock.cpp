#include "ts-dock.hpp"

#include <obs-module.h>
#include <plugin-support.h>

#include <QCheckBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRandomGenerator>
#include <QStackedWidget>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

#include "ts-setup.hpp"

// The API's destination ids and how a streamer says them
static QString destName(const QString &id)
{
	static const QMap<QString, QString> names = {
		{"twitch-h", "Twitch"},   {"youtube-h", "YouTube"}, {"youtube-v", "YouTube vertical"}, {"kick", "Kick"},
		{"facebook", "Facebook"}, {"tiktok", "TikTok"},     {"instagram", "Instagram"},
	};
	return names.value(id, id);
}

static QString joinNames(const QStringList &ids)
{
	QStringList n;
	for (const QString &id : ids)
		n << destName(id);
	if (n.size() <= 1)
		return n.value(0);
	QString last = n.takeLast();
	return n.join(", ") + " and " + last;
}

static qint64 nowMs()
{
	return QDateTime::currentMSecsSinceEpoch();
}

TangiStreamDock::TangiStreamDock(QWidget *parent) : QWidget(parent), cfg(tsLoadConfig()), api(this)
{
	api.setServer(cfg.server);
	api.setToken(cfg.token);
	setMinimumWidth(240);

	pages = new QStackedWidget(this);
	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(8, 8, 8, 8);
	outer->addWidget(pages);

	// ---------- sign in ----------
	auto *sign = new QWidget;
	auto *sl = new QVBoxLayout(sign);
	auto *hello = new QLabel("<b>TangiStream</b>");
	signText = new QLabel("Stream once from OBS, go live on Twitch, YouTube, Kick and more. "
			      "Sign in to connect this OBS to your account.");
	signText->setWordWrap(true);
	codeLabel = new QLabel;
	codeLabel->setAlignment(Qt::AlignCenter);
	codeLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
	codeLabel->setStyleSheet("font-size: 26px; font-weight: 700; letter-spacing: 3px; padding: 8px;");
	codeLabel->hide();
	signButton = new QPushButton("Sign in");
	signButton->setMinimumHeight(40);
	openButton = new QPushButton("Open the sign-in page again");
	openButton->hide();
	sl->addWidget(hello);
	sl->addWidget(signText);
	sl->addWidget(codeLabel);
	sl->addWidget(signButton);
	sl->addWidget(openButton);
	sl->addStretch();
	pages->addWidget(sign);
	signTimer = new QTimer(this);
	signTimer->setSingleShot(true);
	connect(signTimer, &QTimer::timeout, this, &TangiStreamDock::pollSignIn);
	connect(signButton, &QPushButton::clicked, this, &TangiStreamDock::startSignIn);
	connect(openButton, &QPushButton::clicked, this, [this]() { QDesktopServices::openUrl(QUrl(verifyUrl)); });

	// ---------- main ----------
	auto *main = new QWidget;
	auto *ml = new QVBoxLayout(main);
	ml->setContentsMargins(0, 0, 0, 0);
	auto *head = new QHBoxLayout;
	light = new QLabel;
	light->setFixedSize(14, 14);
	title = new QLabel;
	title->setWordWrap(true);
	title->setStyleSheet("font-weight: 700; font-size: 14px;");
	head->addWidget(light, 0, Qt::AlignTop);
	head->addWidget(title, 1);
	detail = new QLabel;
	detail->setWordWrap(true);
	actionButton = new QPushButton;
	actionButton->hide();
	ml->addLayout(head);
	ml->addWidget(detail);
	ml->addWidget(actionButton);

	auto *where = new QLabel("<b>Where to go live</b>");
	ml->addSpacing(6);
	ml->addWidget(where);
	destBox = new QVBoxLayout;
	ml->addLayout(destBox);
	bigButton = new QPushButton;
	bigButton->setMinimumHeight(44);
	ml->addWidget(bigButton);

	ml->addSpacing(6);
	setupButton = new QPushButton("Set up OBS for TangiStream");
	setupNote = new QLabel;
	setupNote->setWordWrap(true);
	ml->addWidget(setupButton);
	ml->addWidget(setupNote);
	ml->addStretch();
	account = new QLabel;
	account->setWordWrap(true);
	account->setOpenExternalLinks(false);
	ml->addWidget(account);
	pages->addWidget(main);

	connect(bigButton, &QPushButton::clicked, this, &TangiStreamDock::pressBig);
	connect(setupButton, &QPushButton::clicked, this, &TangiStreamDock::runSetup);
	connect(account, &QLabel::linkActivated, this, [this](const QString &link) {
		if (link == "signout")
			signOut();
		else
			QDesktopServices::openUrl(QUrl(link));
	});

	pollTimer = new QTimer(this);
	connect(pollTimer, &QTimer::timeout, this, &TangiStreamDock::refresh);
	sampleTimer = new QTimer(this);
	connect(sampleTimer, &QTimer::timeout, this, &TangiStreamDock::sample);
	sampleTimer->start(2000);

	obs_frontend_add_event_callback(onFrontendEvent, this);

	if (cfg.token.isEmpty()) {
		pages->setCurrentIndex(0);
	} else {
		pages->setCurrentIndex(1);
		loadProfile();
		refresh();
		pollTimer->start(4000);
	}
	render();
}

TangiStreamDock::~TangiStreamDock()
{
	obs_frontend_remove_event_callback(onFrontendEvent, this);
}

void TangiStreamDock::onFrontendEvent(enum obs_frontend_event event, void *data)
{
	auto *self = static_cast<TangiStreamDock *>(data);
	switch (event) {
	case OBS_FRONTEND_EVENT_STREAMING_STARTING:
		self->reached = false;
		self->obsError.clear();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		self->streaming = true;
		self->obsError.clear();
		self->streamStartedMs = nowMs();
		self->lastBytes = 0;
		self->lastDropped = 0;
		self->lastTotal = 0;
		self->lastSampleMs = 0;
		self->refresh();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED: {
		// OBS says why in its own dialog; the light says it too, in our words
		obs_output_t *out = obs_frontend_get_streaming_output();
		const char *e = out ? obs_output_get_last_error(out) : nullptr;
		self->obsError = e && *e ? QString::fromUtf8(e) : QString();
		// a failed connect (bad address, blocked port) often leaves no error text at all
		if (self->obsError.isEmpty() && !self->reached)
			self->obsError = "OBS stopped before it connected.";
		obs_output_release(out);
		self->streaming = false;
		self->sendKbps = 0;
		self->droppedPct = 0;
		self->refresh();
		break;
	}
	case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
		self->render();
		break;
	default:
		break;
	}
}

// ---------- sign in: a code, approved in the browser ----------

void TangiStreamDock::startSignIn()
{
	signButton->setEnabled(false);
	signText->setText("Getting a code…");
	QJsonObject body{{"name", "OBS on " + QSysInfo::machineHostName()}};
	api.post("/api/v1/device/code", body, [this](int status, const QJsonObject &b, const QString &err) {
		signButton->setEnabled(true);
		if (status != 200) {
			signText->setText("Couldn't reach TangiStream: " + err);
			return;
		}
		deviceCode = b["device_code"].toString();
		verifyUrl = b["verification_uri_complete"].toString();
		pollSeconds = qMax(2, b["interval"].toInt(5));
		codeLabel->setText(b["user_code"].toString());
		codeLabel->show();
		openButton->show();
		signButton->setText("Get a new code");
		signText->setText("Your browser opened TangiStream. Check the code matches, then press Connect there. "
				  "(Not signed in there? Sign in first.)");
		QDesktopServices::openUrl(QUrl(verifyUrl));
		signTimer->start(pollSeconds * 1000);
	});
}

void TangiStreamDock::pollSignIn()
{
	QJsonObject body{{"device_code", deviceCode}};
	api.post("/api/v1/device/token", body, [this](int status, const QJsonObject &b, const QString &) {
		if (status == 200) {
			signedIn(b["access_token"].toString());
			return;
		}
		QString e = b["error"].toString();
		if (e == "authorization_pending" || status == 0) {
			signTimer->start(pollSeconds * 1000);
			return;
		}
		codeLabel->hide();
		openButton->hide();
		signText->setText(e == "expired_token"
					  ? "That code ran out. Press Get a new code."
					  : "Sign-in failed: " + (e.isEmpty() ? QString::number(status) : e));
	});
}

void TangiStreamDock::signedIn(const QString &token)
{
	cfg.token = token;
	api.setToken(token);
	tsSaveConfig(cfg);
	codeLabel->hide();
	openButton->hide();
	signButton->setText("Sign in");
	api.get("/api/v1/me", [this](int status, const QJsonObject &b, const QString &) {
		if (status == 200) {
			cfg.username = b["username"].toString();
			tsSaveConfig(cfg);
			render();
		}
	});
	pages->setCurrentIndex(1);
	loadProfile();
	refresh();
	pollTimer->start(4000);
}

void TangiStreamDock::signOut()
{
	cfg.token.clear();
	cfg.username.clear();
	tsSaveConfig(cfg);
	api.setToken({});
	pollTimer->stop();
	outputs = {};
	signText->setText("Signed out. Sign in to connect this OBS to your account.");
	pages->setCurrentIndex(0);
}

// ---------- the server's view ----------

void TangiStreamDock::loadProfile()
{
	api.get("/api/v1/obs/profile", [this](int status, const QJsonObject &b, const QString &) {
		if (status == 401) {
			signOut();
			return;
		}
		if (status == 200) {
			profile = b;
			render();
		}
	});
}

void TangiStreamDock::refresh()
{
	if (cfg.token.isEmpty())
		return;
	api.get("/api/v1/outputs", [this](int status, const QJsonObject &b, const QString &) {
		if (status == 401) {
			// the token was revoked in the panel
			signOut();
			return;
		}
		serverReachable = status == 200;
		if (serverReachable)
			outputs = b;
		render();
	});
}

/** What OBS itself is sending: rate and dropped frames over the last 2 s */
void TangiStreamDock::sample()
{
	obs_output_t *out = obs_frontend_get_streaming_output();
	if (!out)
		return;
	if (obs_output_active(out)) {
		qint64 bytes = (qint64)obs_output_get_total_bytes(out);
		int dropped = obs_output_get_frames_dropped(out);
		int total = obs_output_get_total_frames(out);
		qint64 t = nowMs();
		if (lastSampleMs && t > lastSampleMs) {
			sendKbps = (bytes - lastBytes) * 8.0 / (double)(t - lastSampleMs);
			int frames = total - lastTotal;
			droppedPct = frames > 0 ? 100.0 * (dropped - lastDropped) / frames : 0;
		}
		lastBytes = bytes;
		lastDropped = dropped;
		lastTotal = total;
		lastSampleMs = t;
		streaming = true;
	}
	obs_output_release(out);
	render();
}

// ---------- the one light, the places, the big button ----------

struct Job {
	QString id;
	bool onAir;
	bool hasKey;
	QString state;
	QString lastError;
};

static QList<Job> destJobs(const QJsonObject &outputs)
{
	QList<Job> jobs;
	for (const QJsonValue v : outputs["jobs"].toArray()) {
		QJsonObject j = v.toObject();
		if (!j["dest"].toBool())
			continue;
		Job job{j["id"].toString(), j["onAir"].toBool(), j["hasKey"].toBool(), j["state"].toString(),
			j["lastError"].toString()};
		// Kick, Facebook, TikTok and Instagram only show once they're set up (like the panel)
		bool core = job.id == "twitch-h" || job.id == "youtube-h" || job.id == "youtube-v";
		if (core || job.hasKey || job.onAir)
			jobs << job;
	}
	return jobs;
}

void TangiStreamDock::render()
{
	if (pages->currentIndex() != 1)
		return;
	QString color = "#8d95a8", t, d, action;
	bool setUp = !profile.isEmpty() && tsIsSetUp(profile);
	QList<Job> jobs = destJobs(outputs);
	bool obsSeen = outputs["live"].toObject()["main"].toBool();
	if (streaming && obsSeen)
		reached = true;
	QStringList on, live;
	const Job *broken = nullptr;
	for (const Job &j : jobs) {
		if (j.onAir && j.hasKey) {
			on << j.id;
			if (j.state == "live")
				live << j.id;
			if ((j.state == "error" || j.state == "retrying") && !broken)
				broken = &j;
		}
	}

	if (!serverReachable) {
		color = "#f2b544";
		t = "Can't reach TangiStream";
		d = "Check your internet. Your stream (if it's on) keeps going.";
	} else if (outputs.isEmpty()) {
		t = "Loading…";
	} else if (!outputs["engine"].toBool(true)) {
		color = "#ef5a5a";
		t = "TangiStream's video server is restarting";
		d = "It comes back on its own in a few seconds.";
	} else if (!setUp) {
		color = "#f2b544";
		t = "OBS isn't set up for TangiStream yet";
		d = "One click: we test your upload and set the server, encoder and audio tracks.";
		action = "Set up OBS";
	} else if (std::none_of(jobs.begin(), jobs.end(), [](const Job &j) { return j.hasKey; })) {
		t = "Link where you stream";
		d = "Sign in with Twitch, Kick or YouTube in TangiStream.";
		action = "Open TangiStream";
	} else if (!streaming) {
		if (!on.isEmpty() && !obsError.isEmpty()) {
			color = "#ef5a5a";
			t = "OBS couldn't reach TangiStream";
			d = obsError +
			    " Check your internet, then press Start Streaming in OBS (your places are still set).";
		} else if (!on.isEmpty()) {
			color = "#f2b544";
			t = "Ready: you go live on " + joinNames(on) + " when OBS starts streaming";
		} else {
			t = "Ready";
			d = "Pick where to go live and press Go live.";
		}
	} else if (!obsSeen) {
		color = nowMs() - streamStartedMs > 8000 ? "#ef5a5a" : "#f2b544";
		t = "OBS is sending, TangiStream doesn't see it yet";
		d = nowMs() - streamStartedMs > 8000 ? "Check your internet or firewall (it uses UDP port 9710). "
						       "OBS keeps retrying."
						     : "Connecting…";
	} else if (droppedPct > 2.0) {
		color = "#f2b544";
		t = QString("Your upload is struggling (%1% frames dropped)").arg(droppedPct, 0, 'f', 1);
		d = "Press Set up OBS again after the stream to re-test and lower the bitrate.";
	} else if (broken) {
		color = broken->state == "error" ? "#ef5a5a" : "#f2b544";
		t = destName(broken->id) + " is having trouble";
		d = broken->lastError.isEmpty() ? "Reconnecting on its own…" : broken->lastError;
	} else if (!live.isEmpty()) {
		color = "#3ecf8e";
		t = "You're live on " + joinNames(live);
		d = QString("Sending %1 Mbps").arg(sendKbps / 1000.0, 0, 'f', 1);
	} else if (!on.isEmpty()) {
		color = "#f2b544";
		t = "Connecting to " + joinNames(on) + "…";
	} else {
		color = "#3ecf8e";
		t = "OBS is connected";
		d = "Pick where to go live and press Go live. Nobody sees anything until then.";
	}
	light->setStyleSheet(QString("background: %1; border-radius: 7px;").arg(color));
	title->setText(t);
	detail->setText(d);
	detail->setVisible(!d.isEmpty());
	actionButton->disconnect();
	actionButton->setVisible(!action.isEmpty());
	actionButton->setText(action);
	if (action == "Set up OBS")
		connect(actionButton, &QPushButton::clicked, this, &TangiStreamDock::runSetup);
	else if (!action.isEmpty())
		connect(actionButton, &QPushButton::clicked, this,
			[this]() { QDesktopServices::openUrl(QUrl(cfg.server + "/")); });

	// the places: before a stream a tick picks; during one it goes on or off right away
	bool session = !on.isEmpty();
	if (!cfg.pickedSet) {
		cfg.picked.clear();
		for (const Job &j : jobs)
			if (j.hasKey)
				cfg.picked << j.id;
	}
	// rebuilt only when something changed (render runs every 2 s while streaming)
	struct Row {
		QString id, text;
		bool enabled, checked;
	};
	QList<Row> rows;
	QString key;
	for (const Job &j : jobs) {
		QString word;
		if (!j.hasKey)
			word = "set up in TangiStream";
		else if (j.onAir)
			word = !obsSeen             ? "ready"
			       : j.state == "live"  ? "LIVE"
			       : j.state == "error" ? "problem"
						    : "connecting…";
		Row row{j.id, destName(j.id) + (word.isEmpty() ? "" : "  ·  " + word), j.hasKey && !busy,
			session ? j.onAir : cfg.picked.contains(j.id)};
		key += QString("%1|%2|%3|%4;").arg(row.id, row.text).arg(row.enabled).arg(row.checked);
		rows << row;
	}
	if (key != destKey) {
		destKey = key;
		while (QLayoutItem *item = destBox->takeAt(0)) {
			// later: this may run inside one of these boxes' own click; hidden now so
			// the old row never shows under the new one
			if (QWidget *w = item->widget()) {
				w->hide();
				w->deleteLater();
			}
			delete item;
		}
		for (const Row &row : rows) {
			auto *box = new QCheckBox(row.text);
			box->setEnabled(row.enabled);
			box->setChecked(row.checked);
			QString id = row.id;
			connect(box, &QCheckBox::clicked, this, [this, id](bool checked) { toggle(id, checked); });
			destBox->addWidget(box);
		}
	}

	QStringList picked;
	for (const Job &j : jobs)
		if (j.hasKey && cfg.picked.contains(j.id))
			picked << j.id;
	if (session || streaming) {
		bigButton->setText(!session ? "Stop OBS stream" : streaming ? "End stream" : "Cancel");
		bigButton->setStyleSheet(
			"QPushButton { background: #ef5a5a; color: white; font-weight: 700; font-size: 15px; }"
			"QPushButton:disabled { background: #3a3f4b; color: #8d95a8; }");
		bigButton->setEnabled(!busy);
	} else {
		bigButton->setText(picked.isEmpty()
					   ? "Pick where to go live"
					   : "Go live on " + (picked.size() == 1
								      ? destName(picked[0])
								      : QString("%1 places").arg(picked.size())));
		bigButton->setStyleSheet(
			"QPushButton { background: #f2b544; color: #1a1405; font-weight: 700; font-size: 15px; }"
			"QPushButton:disabled { background: #3a3f4b; color: #8d95a8; }");
		bigButton->setEnabled(!busy && setUp && !picked.isEmpty());
	}

	// the light already offers the first set up; after that it's a re-test
	setupButton->setVisible(action != "Set up OBS");
	setupButton->setText(setUp ? "Set up again (re-test my upload)" : "Set up OBS for TangiStream");
	if (setupNote->text().isEmpty() && cfg.bitrateKbps)
		setupNote->setText(QString("Last set up at %1 kbps (upload %2 Mbps).")
					   .arg(cfg.bitrateKbps)
					   .arg(cfg.uploadMbps, 0, 'f', 1));
	account->setText(
		QString("Signed in%1 · <a href=\"%2/\">Open TangiStream</a> · <a href=\"signout\">Sign out</a>")
			.arg(cfg.username.isEmpty() ? "" : " as " + cfg.username.toHtmlEscaped())
			.arg(cfg.server));
}

void TangiStreamDock::toggle(const QString &id, bool on)
{
	const QList<Job> jobs = destJobs(outputs);
	bool session = std::any_of(jobs.begin(), jobs.end(), [](const Job &j) { return j.onAir; });
	if (session) {
		auto q = on ? QString("Go live on %1 now?").arg(destName(id))
			    : QString("Stop going out to %1?").arg(destName(id));
		if (QMessageBox::question(this, "TangiStream", q) != QMessageBox::Yes) {
			render();
			return;
		}
		setOnAir({id}, on, [this]() { refresh(); });
		return;
	}
	cfg.pickedSet = true;
	if (on && !cfg.picked.contains(id))
		cfg.picked << id;
	if (!on)
		cfg.picked.removeAll(id);
	tsSaveConfig(cfg);
	render();
}

/** One place after another (the panel does the same), then `then` */
void TangiStreamDock::setOnAir(const QStringList &ids, bool on, std::function<void()> then)
{
	if (ids.isEmpty()) {
		busy = false;
		then();
		render();
		return;
	}
	busy = true;
	QString id = ids.first();
	QStringList rest = ids.mid(1);
	api.post("/api/v1/outputs/" + id + "/onair", QJsonObject{{"on", on}},
		 [this, id, rest, on, then](int status, const QJsonObject &, const QString &err) {
			 if (status != 200)
				 setupNote->setText(destName(id) + ": " + err);
			 setOnAir(rest, on, then);
		 });
}

void TangiStreamDock::pressBig()
{
	QList<Job> jobs = destJobs(outputs);
	QStringList on;
	for (const Job &j : jobs)
		if (j.onAir)
			on << j.id;
	if (!on.isEmpty() || streaming) {
		if (QMessageBox::question(this, "TangiStream", "End the stream everywhere?") != QMessageBox::Yes)
			return;
		setOnAir(on, false, [this]() {
			if (obs_frontend_streaming_active())
				obs_frontend_streaming_stop();
			refresh();
		});
		return;
	}
	QStringList picked;
	for (const Job &j : jobs)
		if (j.hasKey && cfg.picked.contains(j.id))
			picked << j.id;
	// the places first, so they go out the moment OBS connects; then OBS
	setOnAir(picked, true, [this]() {
		if (!obs_frontend_streaming_active())
			obs_frontend_streaming_start();
		refresh();
	});
}

// ---------- set up: speed test, then OBS settings ----------

void TangiStreamDock::runSetup()
{
	if (obs_frontend_streaming_active() || obs_frontend_recording_active()) {
		setupNote->setText("Stop streaming and recording first, then set up.");
		return;
	}
	if (profile.isEmpty()) {
		setupNote->setText("Still loading your settings from TangiStream… try again in a moment.");
		loadProfile();
		return;
	}
	setupNote->setText("Testing your upload (about 6 seconds)…");
	// random bytes so nothing on the way can compress them
	auto data = std::make_shared<QByteArray>(24 << 20, Qt::Uninitialized);
	auto *words = reinterpret_cast<quint32 *>(data->data());
	QRandomGenerator::global()->fillRange(words, data->size() / 4);
	auto timer = std::make_shared<QElapsedTimer>();
	auto stoppedAt = std::make_shared<qint64>(0);
	auto call = std::make_shared<std::shared_ptr<TsCall>>();
	timer->start();
	*call = api.upload("/api/v1/obs/speedtest", *data,
			   [this, timer, stoppedAt, call](int status, const QJsonObject &body, const QString &err) {
				   qint64 ms = *stoppedAt ? *stoppedAt : timer->elapsed();
				   // done: the server counted it; stopped at 6 s: what had gone out by then
				   qint64 bytes = status == 200 ? body["bytes"].toInteger() : (*call)->sent.load();
				   if ((status != 200 && !*stoppedAt) || bytes <= 0) {
					   setupNote->setText("Upload test failed: " +
							      (err.isEmpty() ? QString("nothing went out") : err));
					   return;
				   }
				   finishSetup(bytes * 8.0 / qMax<qint64>(ms, 1) / 1000.0);
			   });
	// stop after 6 s: enough to read a home connection without a long wait
	QTimer::singleShot(6000, this, [timer, stoppedAt, call]() {
		if (!*stoppedAt) {
			*stoppedAt = timer->elapsed();
			(*call)->abort();
		}
	});
}

/** The bitrate the connection allows, then the OBS settings */
void TangiStreamDock::finishSetup(double mbps)
{
	int maxKbps = profile["encoder"].toObject()["bitrateKbps"].toInt(12000);
	int tracks = profile["audio"].toObject()["tracks"].toArray().size();
	int audio = tracks * profile["audio"].toObject()["bitrateKbps"].toInt(160);
	// leave room: a connection that's full drops frames
	int kbps = qBound(2500, int(mbps * 1000 * 0.6) - audio, maxKbps);
	TsSetupResult res = tsApplySetup(profile, kbps);
	if (res.ok) {
		cfg.bitrateKbps = kbps;
		cfg.uploadMbps = mbps;
		tsSaveConfig(cfg);
	}
	QString note = res.message;
	if (res.ok)
		note += QString(" Your upload: %1 Mbps.").arg(mbps, 0, 'f', 1);
	if (res.ok && mbps < 8)
		note += " That's tight for high quality; a wired connection helps.";
	setupNote->setText(note);
	render();
}
