#pragma once
// Sets OBS up for TangiStream from the server's profile (/api/v1/obs/profile):
// the custom SRT server, Advanced output with a hardware encoder when there is
// one, CBR at the bitrate the speed test allows, 2 s keyframes and every audio
// track sent (the panel's mixer picks who hears which). On the Free plan
// (`plan: "free"`) TangiStream sends OBS's video to Twitch as is, so it also sets
// OBS's output to fit the profile's size (1920x1080 at 60 fps, the canvas's shape,
// never above the canvas); a set up on a paid plan later puts the output they had
// before back.
//
// It works on a profile of its own, "TangiStream" (a copy of the streamer's
// current one), so their own profile is never touched. OBS reads bitrate,
// keyframes and audio tracks every time a stream starts, but the output mode,
// the encoder and the video size only when a profile loads: when those change,
// the profile is loaded again (switch away and back).
#include <QJsonObject>
#include <QString>

/** Our profile's name: "TangiStream" */
extern const char *TS_PROFILE;

struct TsSetupResult {
	bool ok = false;
	QString message;
	QString encoderName;
	/** the profile OBS was on before ours (empty when it already was ours) */
	QString previousProfile;
	/** ours didn't exist: made just now as a copy of previousProfile */
	bool created = false;
};

QString tsCurrentProfile();
bool tsProfileExists(const QString &name);

/** OBS streams to this profile's server already */
bool tsIsSetUp(const QJsonObject &profile);
/** Not while streaming or recording (OBS would refuse the profile switch) */
TsSetupResult tsApplySetup(const QJsonObject &profile, int bitrateKbps);
