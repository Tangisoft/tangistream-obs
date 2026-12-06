#include "ts-setup.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <plugin-support.h>
#include <util/config-file.h>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QStringList>

#include <memory>
#include <vector>

const char *TS_PROFILE = "TangiStream";
static const char *PROFILE = TS_PROFILE;

// Best first. jim_nvenc is the pre-31 NVENC id; deprecated ids are skipped below.
static const char *FALLBACK_ENCODERS[] = {
	"obs_nvenc_h264_tex",
	"jim_nvenc",
	"h264_texture_amf",
	"obs_qsv11_v2",
	"com.apple.videotoolbox.videoencoder.ave.avc",
	"obs_x264",
};

static bool encoderUsable(const QString &id)
{
	const char *type;
	for (size_t i = 0; obs_enum_encoder_types(i, &type); i++) {
		if (id != QString::fromUtf8(type))
			continue;
		if (obs_get_encoder_type(type) != OBS_ENCODER_VIDEO)
			return false;
		return !(obs_get_encoder_caps(type) & OBS_ENCODER_CAP_DEPRECATED);
	}
	return false;
}

static QString pickEncoder(const QJsonObject &profile)
{
	// every hardware encoder before the CPU one, whichever list names it: the server's list
	// ended in obs_x264 and its NVENC id was the retired jim_nvenc, so x264 won on NVIDIA cards
	QStringList order;
	for (const QJsonValue v : profile["encoder"].toObject()["preferred"].toArray())
		if (v.toString() != "obs_x264")
			order << v.toString();
	for (const char *id : FALLBACK_ENCODERS)
		order << QString::fromUtf8(id);
	for (const QString &id : order)
		if (encoderUsable(id))
			return id;
	return "obs_x264";
}

static bool profileExists(const char *name)
{
	char **list = obs_frontend_get_profiles();
	bool found = false;
	for (char **p = list; p && *p; p++)
		if (strcmp(*p, name) == 0)
			found = true;
	bfree(list);
	return found;
}

static QString currentProfile()
{
	char *p = obs_frontend_get_current_profile();
	QString s = QString::fromUtf8(p ? p : "");
	bfree(p);
	return s;
}

/** A profile's basic.ini, found by the name OBS keeps in it (its folder name can differ) */
static QString profileIni(const QString &name)
{
	char *cur = obs_frontend_get_current_profile_path();
	QDir profiles(QString::fromUtf8(cur ? cur : ""));
	bfree(cur);
	profiles.cdUp();
	for (const QString &d : profiles.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
		QString ini = profiles.filePath(d + "/basic.ini");
		config_t *c = nullptr;
		if (config_open(&c, ini.toUtf8().constData(), CONFIG_OPEN_EXISTING) != CONFIG_SUCCESS)
			continue;
		bool match = name == QString::fromUtf8(config_get_string(c, "General", "Name"));
		config_close(c);
		if (match)
			return ini;
	}
	return {};
}

/** Holds a file's bytes and writes them back when the last copy of the result goes */
static std::shared_ptr<void> keepBytes(const QString &path)
{
	QFile f(path);
	if (path.isEmpty() || !f.open(QIODevice::ReadOnly))
		return nullptr;
	QByteArray bytes = f.readAll();
	return std::shared_ptr<void>(nullptr, [path, bytes](void *) {
		QFile out(path);
		if (out.open(QIODevice::ReadOnly) && out.readAll() == bytes)
			return;
		out.close();
		if (out.open(QIODevice::WriteOnly | QIODevice::Truncate) && out.write(bytes) == bytes.size())
			obs_log(LOG_INFO, "put back %s as it was", path.toUtf8().constData());
		else
			obs_log(LOG_WARNING, "couldn't put back %s", path.toUtf8().constData());
	});
}

bool tsProfileExists(const QString &name)
{
	QByteArray n = name.toUtf8();
	return !n.isEmpty() && profileExists(n.constData());
}

QString tsCurrentProfile()
{
	return currentProfile();
}

/** Encoder settings OBS reads from streamEncoder.json at every stream start */
static void writeEncoderSettings(const QString &encoder, int bitrateKbps, int keyframeSec)
{
	char *dir = obs_frontend_get_current_profile_path();
	QByteArray path = (QString::fromUtf8(dir) + "/streamEncoder.json").toUtf8();
	bfree(dir);

	obs_data_t *s = obs_data_create_from_json_file_safe(path.constData(), "bak");
	if (!s)
		s = obs_data_create();
	obs_data_set_string(s, "rate_control", "CBR");
	obs_data_set_int(s, "bitrate", bitrateKbps);
	obs_data_set_int(s, "keyint_sec", keyframeSec);
	obs_data_set_string(s, "profile", "high");
	if (encoder.contains("nvenc")) {
		obs_data_set_string(s, "preset", "p5");
		obs_data_set_string(s, "tune", "hq");
		obs_data_set_string(s, "multipass", "qres");
		obs_data_set_int(s, "bf", 2);
	} else if (encoder == "obs_x264") {
		// a CPU encode: fast enough to keep up while gaming on most machines
		obs_data_set_string(s, "preset", "veryfast");
	}
	obs_data_save_json_safe(s, path.constData(), "tmp", "bak");
	obs_data_release(s);
}

static void setService(const QString &server)
{
	obs_data_t *settings = obs_data_create();
	obs_data_set_string(settings, "server", server.toUtf8().constData());
	obs_data_set_string(settings, "key", "");
	obs_service_t *svc = obs_service_create("rtmp_custom", "default_service", settings, nullptr);
	obs_data_release(settings);
	obs_frontend_set_streaming_service(svc);
	obs_frontend_save_streaming_service();
	obs_service_release(svc);
}

bool tsIsSetUp(const QJsonObject &profile)
{
	QString want = profile["service"].toObject()["server"].toString();
	obs_service_t *svc = obs_frontend_get_streaming_service();
	if (!svc || want.isEmpty())
		return false;
	obs_data_t *s = obs_service_get_settings(svc);
	bool same = want == QString::fromUtf8(obs_data_get_string(s, "server"));
	obs_data_release(s);
	return same;
}

TsSetupResult tsApplySetup(const QJsonObject &profile, int bitrateKbps)
{
	TsSetupResult r;
	if (obs_frontend_streaming_active() || obs_frontend_recording_active()) {
		r.message = "Stop streaming and recording first, then set up again.";
		return r;
	}
	QString server = profile["service"].toObject()["server"].toString();
	if (server.isEmpty()) {
		r.message = "TangiStream didn't send a server address. Try again in a minute.";
		return r;
	}

	// a copy of their profile, so their own settings stay as they were. Nothing below
	// writes a setting until OBS is on ours: the check after the switch guards that.
	QString before = currentProfile();
	// OBS saves every profile it switches away from, filling in each default it holds in
	// memory: their settings keep their values, but the file grows. Their basic.ini goes
	// back byte for byte once we're done switching (any return below).
	std::vector<std::shared_ptr<void>> putBack;
	if (before != PROFILE)
		putBack.push_back(keepBytes(profileIni(before)));
	if (before != PROFILE) {
		// remembered even if the rest fails: "Back to my old setup" takes them there
		r.previousProfile = before;
		r.created = !profileExists(PROFILE);
		if (r.created)
			obs_frontend_duplicate_profile(PROFILE);
		else
			obs_frontend_set_current_profile(PROFILE);
	}
	if (currentProfile() != PROFILE) {
		r.message = "Couldn't switch to the TangiStream profile.";
		return r;
	}

	QString encoder = pickEncoder(profile);
	config_t *cfg = obs_frontend_get_profile_config();
	QString oldMode = QString::fromUtf8(config_get_string(cfg, "Output", "Mode"));
	QString oldEncoder = QString::fromUtf8(config_get_string(cfg, "AdvOut", "Encoder"));

	int tracks = qBound(1, (int)profile["audio"].toObject()["tracks"].toArray().size(), 6);
	int audioKbps = profile["audio"].toObject()["bitrateKbps"].toInt(160);
	config_set_string(cfg, "Output", "Mode", "Advanced");
	config_set_string(cfg, "AdvOut", "Encoder", encoder.toUtf8().constData());
	config_set_bool(cfg, "AdvOut", "ApplyServiceSettings", false);
	config_set_int(cfg, "AdvOut", "TrackIndex", 1);
	// every track goes out over SRT; the panel's mixer decides who hears which
	config_set_int(cfg, "AdvOut", "StreamMultiTrackAudioMixes", (1 << tracks) - 1);
	for (int i = 1; i <= tracks; i++)
		config_set_int(cfg, "AdvOut", QString("Track%1Bitrate").arg(i).toUtf8().constData(), audioKbps);
	// OBS's multitrack video (Enhanced Broadcasting) can't go to a custom SRT server
	config_set_bool(cfg, "Stream1", "EnableMultitrackVideo", false);
	config_save_safe(cfg, "tmp", nullptr);

	int keyframe = profile["encoder"].toObject()["keyframeIntervalSeconds"].toInt(2);
	writeEncoderSettings(encoder, bitrateKbps, keyframe);
	setService(server);

	if (oldMode != "Advanced" || oldEncoder != encoder) {
		// OBS builds its outputs when a profile loads: load ours again
		QString other = before != PROFILE ? before : QString();
		if (other.isEmpty()) {
			char **list = obs_frontend_get_profiles();
			for (char **p = list; p && *p && other.isEmpty(); p++)
				if (strcmp(*p, PROFILE) != 0)
					other = QString::fromUtf8(*p);
			bfree(list);
		}
		if (other.isEmpty()) {
			r.ok = true;
			r.encoderName = QString::fromUtf8(obs_encoder_get_display_name(encoder.toUtf8().constData()));
			r.message = "Set up. Restart OBS once so the new encoder loads.";
			return r;
		}
		// switching through it rewrites that one too
		if (other != before)
			putBack.push_back(keepBytes(profileIni(other)));
		obs_frontend_set_current_profile(other.toUtf8().constData());
		obs_frontend_set_current_profile(PROFILE);
	}

	r.ok = true;
	r.encoderName = QString::fromUtf8(obs_encoder_get_display_name(encoder.toUtf8().constData()));
	r.message = QString("Set up: %1 at %2 kbps, %3 audio track%4.")
			    .arg(r.encoderName)
			    .arg(bitrateKbps)
			    .arg(tracks)
			    .arg(tracks == 1 ? "" : "s");
	obs_log(LOG_INFO, "set up for TangiStream: %s at %d kbps, %d audio tracks", encoder.toUtf8().constData(),
		bitrateKbps, tracks);
	return r;
}
