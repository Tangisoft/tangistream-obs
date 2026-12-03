#pragma once
// Sets OBS up for TangiStream from the server's profile (/api/v1/obs/profile):
// the custom SRT server, Advanced output with a hardware encoder when there is
// one, CBR at the bitrate the speed test allows, 2 s keyframes and every audio
// track sent (the panel's mixer picks who hears which).
//
// It works on a profile of its own, "TangiStream" (a copy of the streamer's
// current one), so their own profile is never touched. OBS reads bitrate,
// keyframes and audio tracks every time a stream starts, but the output mode
// and the encoder only when a profile loads: when those change, the profile is
// loaded again (switch away and back).
#include <QJsonObject>
#include <QString>

struct TsSetupResult {
	bool ok = false;
	QString message;
	QString encoderName;
};

/** OBS streams to this profile's server already */
bool tsIsSetUp(const QJsonObject &profile);
/** Not while streaming or recording (OBS would refuse the profile switch) */
TsSetupResult tsApplySetup(const QJsonObject &profile, int bitrateKbps);
