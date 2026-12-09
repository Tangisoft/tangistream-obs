#pragma once
// The TangiStream dock: sign in with a code, then one health light, set up OBS
// (speed test + settings), where to go live, and one Go live / End stream
// button. Same words as the TangiStream panel's simple home.
#include <functional>

#include <obs-frontend-api.h>

#include <QJsonObject>
#include <QStringList>
#include <QWidget>

#include "ts-api.hpp"
#include "ts-config.hpp"

class QComboBox;
class QGridLayout;
class QLabel;
class QPushButton;
class QStackedWidget;
class QTimer;
class QVBoxLayout;

class TangiStreamDock : public QWidget {
	Q_OBJECT

public:
	explicit TangiStreamDock(QWidget *parent = nullptr);
	~TangiStreamDock() override;

private:
	// sign-in page
	void startSignIn();
	void pollSignIn();
	void signedIn(const QString &token);
	void signOut();
	// main page
	void refresh();
	void loadProfile();
	void runSetup();
	void testUpload();
	void finishSetup(double mbps);
	void addAlerts();
	void placeAlerts(const QJsonObject &alerts);
	void alertsOnTrack(const QString &uuid);
	void sample();
	void render();
	// profiles: theirs and ours
	void switchProfile();
	// audio tracks page
	void showAudio(const QString &intro = {});
	void applyAudioPage();
	void undoAudioSetup();
	QJsonObject audioState() const;
	void pressBig();
	void setOnAir(const QStringList &ids, bool on, std::function<void()> then);
	static void onFrontendEvent(enum obs_frontend_event event, void *data);

	TsConfig cfg;
	TsApi api;

	QStackedWidget *pages;
	// sign-in
	QLabel *signText;
	QLabel *codeLabel;
	QPushButton *signButton;
	QPushButton *openButton;
	QString deviceCode;
	QString verifyUrl;
	int pollSeconds = 5;
	QTimer *signTimer;
	// main
	QLabel *light;
	QLabel *title;
	QLabel *detail;
	QPushButton *actionButton;
	QPushButton *bigButton;
	QPushButton *setupButton;
	QLabel *setupNote;
	QPushButton *alertsButton;
	QLabel *alertsNote;
	QPushButton *audioButton;
	QLabel *audioSummary;
	QLabel *audioMsg;
	QPushButton *undoAudioButton;
	QPushButton *profileButton;
	QLabel *account;
	// audio tracks
	QLabel *audioIntro;
	QGridLayout *audioGrid;
	QWidget *audioRows;
	QLabel *audioNote;
	QPushButton *audioApply;
	QList<QPair<QString, QComboBox *>> audioCombos;
	QTimer *pollTimer;
	QTimer *sampleTimer;

	QJsonObject outputs;
	QJsonObject profile;
	bool serverReachable = true;
	bool busy = false;
	// what OBS itself is sending (from its stream output)
	bool streaming = false;
	double sendKbps = 0;
	double droppedPct = 0;
	qint64 lastBytes = 0;
	int lastDropped = 0;
	int lastTotal = 0;
	qint64 lastSampleMs = 0;
	qint64 streamStartedMs = 0;
	/** why OBS's last stream stopped (failed to connect, disconnected), until the next start */
	QString obsError;
	/** TangiStream saw this OBS stream at least once */
	bool reached = false;
	/** Free: TangiStream turned this OBS away for want of room (outputs.waiting), and its words */
	bool turnedAway = false;
	QString waitMessage;
};
