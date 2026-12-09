#include "ts-dock.hpp"

#include <obs-module.h>
#include <obs.hpp>
#include <plugin-support.h>

#include <QDateTime>
#include <QDesktopServices>
#include <QComboBox>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QStackedWidget>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

#include "ts-audio.hpp"
#include "ts-setup.hpp"
#include "ts-sources.hpp"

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

	ml->addSpacing(6);
	bigButton = new QPushButton;
	bigButton->setMinimumHeight(44);
	ml->addWidget(bigButton);

	ml->addSpacing(6);
	setupButton = new QPushButton("Set up OBS for TangiStream");
	setupNote = new QLabel;
	setupNote->setWordWrap(true);
	ml->addWidget(setupButton);
	ml->addWidget(setupNote);

	ml->addSpacing(6);
	alertsButton = new QPushButton("Add alerts to this scene");
	alertsNote = new QLabel;
	alertsNote->setWordWrap(true);
	alertsNote->hide();
	ml->addWidget(alertsButton);
	ml->addWidget(alertsNote);

	ml->addSpacing(6);
	audioButton = new QPushButton("Audio tracks");
	audioButton->setToolTip("Put your mic, game, music and Discord on tracks of their own, so TangiStream "
				"can mix them differently for each platform.");
	audioSummary = new QLabel;
	audioSummary->setWordWrap(true);
	audioMsg = new QLabel;
	audioMsg->setWordWrap(true);
	undoAudioButton = new QPushButton("Undo audio setup");
	undoAudioButton->setToolTip("Puts every source's track checkboxes back the way they were.");
	ml->addWidget(audioButton);
	ml->addWidget(audioSummary);
	ml->addWidget(audioMsg);
	ml->addWidget(undoAudioButton);
	ml->addStretch();
	// their own OBS profile is one click away: nothing we do is a one-way door
	profileButton = new QPushButton;
	ml->addWidget(profileButton);
	account = new QLabel;
	account->setWordWrap(true);
	account->setOpenExternalLinks(false);
	ml->addWidget(account);
	pages->addWidget(main);

	// ---------- audio tracks ----------
	auto *audio = new QWidget;
	auto *al = new QVBoxLayout(audio);
	al->setContentsMargins(0, 0, 0, 0);
	auto *audioTitle = new QLabel("<b>Audio tracks</b>");
	audioIntro = new QLabel;
	audioIntro->setWordWrap(true);
	audioIntro->hide();
	auto *explain = new QLabel(
		"SRT carries up to 6 separate audio tracks. TangiStream mixes them differently for each platform: "
		"music on Twitch but not on YouTube (VOD copyright), Discord only where you want it. "
		"Track 1 stays your normal full mix.");
	explain->setWordWrap(true);
	auto *pick = new QLabel("What is each source?");
	pick->setStyleSheet("font-weight: 700;");
	audioRows = new QWidget;
	audioGrid = new QGridLayout(audioRows);
	audioGrid->setContentsMargins(0, 0, 0, 0);
	audioGrid->setColumnStretch(0, 1);
	auto *scroll = new QScrollArea;
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setWidget(audioRows);
	auto *shared = new QLabel("Alerts and Other share track 6.");
	shared->setWordWrap(true);
	shared->setStyleSheet("color: #8d95a8;");
	audioNote = new QLabel;
	audioNote->setWordWrap(true);
	audioApply = new QPushButton("Apply");
	audioApply->setMinimumHeight(36);
	auto *audioBack = new QPushButton("Not now");
	auto *ab = new QHBoxLayout;
	ab->addWidget(audioApply, 1);
	ab->addWidget(audioBack);
	al->addWidget(audioTitle);
	al->addWidget(audioIntro);
	al->addWidget(explain);
	al->addSpacing(4);
	al->addWidget(pick);
	al->addWidget(scroll, 1);
	al->addWidget(shared);
	al->addWidget(audioNote);
	al->addLayout(ab);
	pages->addWidget(audio);
	connect(audioApply, &QPushButton::clicked, this, &TangiStreamDock::applyAudioPage);
	connect(audioBack, &QPushButton::clicked, this, [this]() {
		pages->setCurrentIndex(1);
		render();
	});

	connect(bigButton, &QPushButton::clicked, this, &TangiStreamDock::pressBig);
	connect(setupButton, &QPushButton::clicked, this, &TangiStreamDock::runSetup);
	connect(alertsButton, &QPushButton::clicked, this, &TangiStreamDock::addAlerts);
	connect(audioButton, &QPushButton::clicked, this, [this]() { showAudio(); });
	connect(undoAudioButton, &QPushButton::clicked, this, &TangiStreamDock::undoAudioSetup);
	connect(profileButton, &QPushButton::clicked, this, &TangiStreamDock::switchProfile);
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
		self->turnedAway = false;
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
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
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
	QString onProfile = tsCurrentProfile();
	bool onOurs = onProfile == TS_PROFILE;
	bool oursExists = onOurs || tsProfileExists(TS_PROFILE);
	QList<Job> jobs = destJobs(outputs);
	bool obsSeen = outputs["live"].toObject()["main"].toBool();
	if (streaming && obsSeen)
		reached = true;
	// OBS turned away for want of room (Free): remembered until OBS is in or tries again, so a
	// refusal the server has stopped showing (after 30 s) still isn't "check your internet"
	bool waitingNow = outputs["waiting"].isObject() && !obsSeen;
	if (waitingNow) {
		turnedAway = true;
		waitMessage = outputs["waiting"].toObject()["message"].toString();
		if (waitMessage.isEmpty())
			waitMessage = "TangiStream is busy right now: Free streams start when there's room.";
	}
	if (obsSeen)
		turnedAway = false;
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
	} else if (waitingNow || (turnedAway && !obsSeen && (streaming || !obsError.isEmpty()))) {
		// Free, and TangiStream is keeping its last room for a paying streamer: OBS was turned away.
		// Not their internet: the server's words, and the way to a plan that never waits
		color = "#f2b544";
		int cut = waitMessage.indexOf(": ");
		t = cut > 0 ? waitMessage.left(cut) : waitMessage;
		d = cut > 0 ? waitMessage.mid(cut + 2) : QString();
		if (!streaming)
			d += " Press Start Streaming in OBS to try again.";
		action = "See plans";
	} else if (!setUp && !onOurs && oursExists) {
		// they switched back to their own profile: say so, and how to come back
		color = "#f2b544";
		t = "OBS is on your own profile '" + onProfile + "'";
		d = "TangiStream's settings are in the TangiStream profile; yours stays as it is.";
		action = "Use the TangiStream profile";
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
			d = "Press Go live: OBS starts streaming and TangiStream opens so you can pick where it goes.";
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
		d = "Pick where it goes in TangiStream. Nobody sees anything until you do.";
		action = "Open TangiStream";
	}
	light->setStyleSheet(QString("background: %1; border-radius: 7px;").arg(color));
	// in OBS's log too: what the streamer was told, when they send it to support
	if (t != title->text())
		obs_log(LOG_INFO, "light: %s", t.toUtf8().constData());
	title->setText(t);
	detail->setText(d);
	detail->setVisible(!d.isEmpty());
	actionButton->disconnect();
	actionButton->setVisible(!action.isEmpty());
	actionButton->setText(action);
	if (action == "Set up OBS")
		connect(actionButton, &QPushButton::clicked, this, &TangiStreamDock::runSetup);
	else if (action == "Use the TangiStream profile")
		connect(actionButton, &QPushButton::clicked, this, &TangiStreamDock::switchProfile);
	else if (action == "See plans")
		connect(actionButton, &QPushButton::clicked, this,
			[this]() { QDesktopServices::openUrl(QUrl(cfg.server + "/?settings=plan")); });
	else if (!action.isEmpty())
		connect(actionButton, &QPushButton::clicked, this,
			[this]() { QDesktopServices::openUrl(QUrl(cfg.server + "/")); });

	// Go live starts OBS and opens TangiStream, where the streamer picks where it goes
	if (streaming || !on.isEmpty()) {
		bigButton->setText(streaming ? "End stream" : "Cancel");
		bigButton->setStyleSheet(
			"QPushButton { background: #ef5a5a; color: white; font-weight: 700; font-size: 15px; }"
			"QPushButton:disabled { background: #3a3f4b; color: #8d95a8; }");
		bigButton->setEnabled(!busy);
	} else {
		bigButton->setText("Go live");
		bigButton->setStyleSheet(
			"QPushButton { background: #f2b544; color: #1a1405; font-weight: 700; font-size: 15px; }"
			"QPushButton:disabled { background: #3a3f4b; color: #8d95a8; }");
		bigButton->setEnabled(!busy && setUp);
	}

	// the light already offers the first set up; after that it's a re-test
	setupButton->setVisible(action != "Set up OBS");
	setupButton->setText(setUp ? "Set up again (re-test my upload)" : "Set up OBS for TangiStream");
	if (setupNote->text().isEmpty() && cfg.bitrateKbps)
		setupNote->setText(QString("Last set up at %1 kbps (upload %2 Mbps).")
					   .arg(cfg.bitrateKbps)
					   .arg(cfg.uploadMbps, 0, 'f', 1));
	// older servers have no alerts page: the button stays, greyed, and says why
	bool alertsOffered = profile.isEmpty() || profile["alerts"].isObject();
	alertsButton->setEnabled(alertsOffered);
	alertsButton->setToolTip(alertsOffered ? "Puts your TangiStream alerts (follows, subs, raids…) in the scene "
						 "you're editing, as a Browser source."
					       : "Your TangiStream server doesn't offer alerts yet.");
	QJsonObject audio = audioState();
	QString summary = ts::audioSummary(audio);
	if (!summary.isEmpty() && audio["mode"].toString() == "names")
		summary = "Tracks named (checkboxes unchanged): " + summary;
	audioSummary->setText(summary);
	audioSummary->setVisible(!summary.isEmpty());
	audioMsg->setVisible(!audioMsg->text().isEmpty());
	undoAudioButton->setVisible(!audio.isEmpty());

	// "Back to my old setup" while on ours; the way back to ours while on theirs
	bool back = onOurs && !cfg.previousProfile.isEmpty() && cfg.previousProfile != TS_PROFILE &&
		    tsProfileExists(cfg.previousProfile);
	bool toOurs = !onOurs && oursExists && action != "Use the TangiStream profile";
	profileButton->setVisible(back || toOurs);
	profileButton->setText(back ? "Back to my old setup ('" + cfg.previousProfile + "')"
				    : "Use the TangiStream profile");
	profileButton->setToolTip(back ? "Switches OBS to the profile you had before TangiStream. Nothing in it "
					 "was changed; come back here any time."
				       : "Switches OBS to the TangiStream profile.");
	account->setText(
		QString("Signed in%1 · <a href=\"%2/\">Open TangiStream</a> · <a href=\"signout\">Sign out</a>")
			.arg(cfg.username.isEmpty() ? "" : " as " + cfg.username.toHtmlEscaped())
			.arg(cfg.server));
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
	// OBS starts sending; the panel opens so the streamer picks where it goes (and sees it)
	if (!obs_frontend_streaming_active())
		obs_frontend_streaming_start();
	QDesktopServices::openUrl(QUrl(cfg.server + "/"));
	refresh();
}

// ---------- set up: speed test, then OBS settings ----------

void TangiStreamDock::runSetup()
{
	if (obs_frontend_streaming_active() || obs_frontend_recording_active()) {
		setupNote->setText("Stop streaming and recording first, then set up.");
		return;
	}
	setupButton->setEnabled(false);
	setupNote->setText("Getting your settings from TangiStream…");
	// fresh: the plan can have changed since OBS started (Free sets OBS's output size, a paid plan doesn't)
	api.get("/api/v1/obs/profile", [this](int status, const QJsonObject &b, const QString &err) {
		setupButton->setEnabled(true);
		if (status == 401) {
			signOut();
			return;
		}
		if (status == 200)
			profile = b;
		if (profile.isEmpty()) {
			setupNote->setText("Couldn't get your settings from TangiStream: " + err);
			return;
		}
		testUpload();
	});
}

void TangiStreamDock::testUpload()
{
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
	// where they came from, even when the rest failed: the way back must always work
	if (!res.previousProfile.isEmpty())
		cfg.previousProfile = res.previousProfile;
	if (res.ok) {
		cfg.bitrateKbps = kbps;
		cfg.uploadMbps = mbps;
	}
	tsSaveConfig(cfg);
	QString note = res.message;
	if (res.ok)
		note += QString(" Your upload: %1 Mbps.").arg(mbps, 0, 'f', 1);
	if (res.ok && mbps < 8)
		note += " That's tight for high quality; a wired connection helps.";
	if (res.ok && !cfg.previousProfile.isEmpty() && cfg.previousProfile != TS_PROFILE)
		note += QString(" %1 Your old profile '%2' is untouched: switch back any time from Profile ▸ or "
				"the button below.")
				.arg(res.created ? "We made a new OBS profile called TangiStream."
						 : "Your settings are in OBS's TangiStream profile.")
				.arg(cfg.previousProfile);
	setupNote->setText(note);
	render();
	// next: the audio tracks, with what just happened on top
	if (res.ok)
		showAudio(note);
}

// ---------- profiles: switch between theirs and ours ----------

void TangiStreamDock::switchProfile()
{
	if (obs_frontend_streaming_active() || obs_frontend_recording_active()) {
		setupNote->setText("Stop streaming and recording first, then switch profiles.");
		return;
	}
	QString cur = tsCurrentProfile();
	if (cur == TS_PROFILE) {
		if (!tsProfileExists(cfg.previousProfile))
			return;
		obs_frontend_set_current_profile(cfg.previousProfile.toUtf8().constData());
		setupNote->setText("OBS is on your profile '" + cfg.previousProfile +
				   "' again, as you had it. Press Use the TangiStream profile to come back.");
	} else {
		if (!tsProfileExists(TS_PROFILE))
			return;
		// the way back leads to the profile they just left
		cfg.previousProfile = cur;
		tsSaveConfig(cfg);
		obs_frontend_set_current_profile(TS_PROFILE);
		setupNote->setText("OBS is on the TangiStream profile.");
	}
	render();
}

// ---------- audio tracks: one kind of sound per track ----------

QJsonObject TangiStreamDock::audioState() const
{
	return cfg.audio[ts::currentCollection()].toObject();
}

void TangiStreamDock::showAudio(const QString &intro)
{
	audioIntro->setText(intro);
	audioIntro->setVisible(!intro.isEmpty());
	audioNote->clear();
	// rows from scratch: sources come and go between visits
	for (auto &row : audioCombos)
		row.second->deleteLater();
	audioCombos.clear();
	while (QLayoutItem *item = audioGrid->takeAt(0)) {
		if (item->widget())
			item->widget()->deleteLater();
		delete item;
	}
	for (int r = 0; r < audioGrid->rowCount(); r++)
		audioGrid->setRowStretch(r, 0);
	QJsonObject saved = audioState()["roles"].toObject();
	QList<ts::AudioSource> sources = ts::audioSources();
	int row = 0;
	for (const ts::AudioSource &a : sources) {
		auto *name = new QLabel(a.name);
		name->setToolTip(a.kind);
		auto *combo = new QComboBox;
		ts::Role chosen = saved.contains(a.uuid) ? ts::roleFromKey(saved[a.uuid].toString()) : a.suggested;
		for (ts::Role r : ts::allRoles()) {
			int track = ts::roleTrack(r);
			combo->addItem(track ? QString("%1 (track %2)").arg(ts::roleLabel(r)).arg(track)
					     : ts::roleLabel(r),
				       (int)r);
			if (r == chosen)
				combo->setCurrentIndex(combo->count() - 1);
		}
		audioGrid->addWidget(name, row, 0);
		audioGrid->addWidget(combo, row, 1);
		audioCombos.append({a.uuid, combo});
		row++;
	}
	// rows stay together at the top
	audioGrid->setRowStretch(row, 1);
	if (sources.isEmpty())
		audioGrid->addWidget(new QLabel("No audio sources in your scenes yet. Add your mic and desktop "
						"audio in OBS, then come back."),
				     0, 0, 1, 2);
	audioApply->setEnabled(!sources.isEmpty());
	pages->setCurrentIndex(2);
}

void TangiStreamDock::applyAudioPage()
{
	if (obs_frontend_streaming_active() || obs_frontend_recording_active()) {
		audioNote->setText("Stop streaming and recording first, then apply.");
		return;
	}
	QMap<QString, ts::Role> roles;
	for (const auto &row : audioCombos)
		roles[row.first] = (ts::Role)row.second->currentData().toInt();

	QString coll = ts::currentCollection();
	QJsonObject state = audioState();
	ts::AudioMode mode = ts::AudioMode::Add;
	// before our first change: are tracks 2-6 someone else's already?
	if (state["backup"].toObject().isEmpty()) {
		QStringList busy = ts::sourcesUsingTracks(ts::audioSources(), state);
		if (!busy.isEmpty()) {
			QMessageBox box(this);
			box.setWindowTitle("TangiStream");
			box.setIcon(QMessageBox::Question);
			box.setText("These sources already use audio tracks 2-6:");
			box.setInformativeText(
				"• " + busy.join("\n• ") +
				"\n\nOBS ticks all six tracks on every new source, so this is usual, but you may "
				"also record those tracks. TangiStream can use tracks 2-6 anyway (your checkboxes "
				"are saved first and Undo audio setup puts them back), or only name the tracks and "
				"leave the checkboxes to you. Track 1 is never changed.");
			QPushButton *use = box.addButton("Use them anyway", QMessageBox::AcceptRole);
			QPushButton *names = box.addButton("Only name the tracks", QMessageBox::ActionRole);
			QPushButton *skip = box.addButton("Skip", QMessageBox::RejectRole);
			box.setDefaultButton(use);
			box.setEscapeButton(skip);
			box.exec();
			if (box.clickedButton() == use)
				mode = ts::AudioMode::Claim;
			else if (box.clickedButton() == names)
				mode = ts::AudioMode::NamesOnly;
			else {
				audioNote->setText("Nothing changed.");
				return;
			}
		}
	}

	QString msg;
	if (!ts::applyAudio(roles, mode, state, &msg)) {
		audioNote->setText(msg);
		return;
	}
	cfg.audio[coll] = state;
	tsSaveConfig(cfg);
	audioMsg->setText(msg);
	pages->setCurrentIndex(1);
	render();

	// the panel's mixer shows the same names, and auto mix knows which track is which
	api.post("/api/v1/audio", ts::audioBody(roles),
		 [this, msg](int status, const QJsonObject &, const QString &err) {
			 if (status == 401) {
				 signOut();
				 return;
			 }
			 audioMsg->setText(msg + (status == 200 ? " TangiStream's mixer has the track names now."
								: " Couldn't send the track names to TangiStream (" +
									  err + "): apply again later."));
			 render();
		 });
}

void TangiStreamDock::undoAudioSetup()
{
	if (obs_frontend_streaming_active() || obs_frontend_recording_active()) {
		audioMsg->setText("Stop streaming and recording first, then undo.");
		render();
		return;
	}
	QJsonObject state = audioState();
	int n = ts::undoAudio(state);
	cfg.audio.remove(ts::currentCollection());
	tsSaveConfig(cfg);
	audioMsg->setText(n ? QString("Put back the track checkboxes of %1 source%2 exactly as they were.")
					  .arg(n)
					  .arg(n == 1 ? "" : "s")
			    : "Audio setup undone (no checkboxes needed changing).");
	render();
}

// ---------- alerts: a Browser source on the server's alerts page ----------

void TangiStreamDock::addAlerts()
{
	alertsButton->setEnabled(false);
	alertsNote->setText("Getting your alerts page…");
	alertsNote->show();
	// fresh: the page's address can change (a new overlay token in the panel)
	api.get("/api/v1/obs/profile", [this](int status, const QJsonObject &b, const QString &err) {
		alertsButton->setEnabled(true);
		if (status == 401) {
			signOut();
			return;
		}
		if (status == 200)
			profile = b;
		else if (profile.isEmpty()) {
			alertsNote->setText("Couldn't reach TangiStream: " + err);
			return;
		}
		if (!profile["alerts"].isObject()) {
			alertsNote->setText("Your TangiStream server doesn't offer alerts yet.");
			render();
			return;
		}
		placeAlerts(profile["alerts"].toObject());
		render();
	});
}

void TangiStreamDock::placeAlerts(const QJsonObject &alerts)
{
	QString err, uuid;
	switch (ts::addAlertsSource(alerts, &err, &uuid)) {
	case ts::AlertsResult::Added:
		alertsNote->setText("Added, with its sound through OBS (you hear it too). Drag it where you want.");
		break;
	case ts::AlertsResult::Updated:
		alertsNote->setText("Updated the alerts source; its sound goes through OBS.");
		break;
	case ts::AlertsResult::Failed:
		alertsNote->setText(err);
		// no Browser source is something only they can fix: say it where they'll see it
		if (!obs_source_get_display_name("browser_source"))
			QMessageBox::information(this, "TangiStream", err);
		return;
	}
	alertsOnTrack(uuid);
}

/** Audio tracks already set up: the alerts join the Alerts track (6) like any other sound, through
 *  the same apply (backed up first, Undo puts it back) and the panel hears about it. Not set up
 *  yet: the Audio tracks page suggests Alerts for it when they get there. */
void TangiStreamDock::alertsOnTrack(const QString &uuid)
{
	QJsonObject state = audioState();
	QJsonObject saved = state["roles"].toObject();
	if (uuid.isEmpty() || saved.isEmpty() || state["mode"].toString() == "names")
		return;
	if (saved.contains(uuid) && ts::roleFromKey(saved[uuid].toString()) != ts::Role::Off)
		return;
	QMap<QString, ts::Role> roles;
	for (auto it = saved.begin(); it != saved.end(); ++it)
		roles[it.key()] = ts::roleFromKey(it.value().toString());
	roles[uuid] = ts::Role::Alerts;
	QString msg;
	if (!ts::applyAudio(roles, ts::AudioMode::Add, state, &msg)) {
		alertsNote->setText(alertsNote->text() + " Put it on the Alerts track from Audio tracks: " + msg);
		return;
	}
	// OBS ticks every track on a new source and Add only adds: the alerts would be in the Mic,
	// Game and Music mixes too (heard twice wherever two of them meet). This one source keeps
	// track 1 as it was and the Alerts track only; its mask before is in the backup for Undo.
	OBSSourceAutoRelease src = obs_get_source_by_uuid(uuid.toUtf8().constData());
	if (src)
		obs_source_set_audio_mixers(src, (obs_source_get_audio_mixers(src) & 1u) |
							 (1u << (ts::roleTrack(ts::Role::Alerts) - 1)));
	cfg.audio[ts::currentCollection()] = state;
	tsSaveConfig(cfg);
	alertsNote->setText(alertsNote->text() + " It's on track 6 (Alerts).");
	api.post("/api/v1/audio", ts::audioBody(roles), [this](int status, const QJsonObject &, const QString &) {
		if (status == 401)
			signOut();
	});
}
