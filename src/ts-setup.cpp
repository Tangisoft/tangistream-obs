#include "ts-setup.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <plugin-support.h>
#include <util/config-file.h>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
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

// The Free plan: TangiStream sends OBS's own video to Twitch untouched, so OBS has to send what Twitch takes
// (at most 1080p60). The streamer's output settings before that are kept in our profile's [TangiStream]
// section (a key that wasn't set is kept as null), and a set up on a paid plan puts them back.
static const char *FREE_SECTION = "TangiStream";
static const char *FREE_BACKUP = "OutputBeforeFree";
static const char *FREE_KEYS[][2] = {
	{"Video", "OutputCX"}, {"Video", "OutputCY"}, {"Video", "FPSType"}, {"Video", "FPSCommon"},
	{"Video", "FPSInt"},   {"Video", "FPSNum"},   {"Video", "FPSDen"},  {"AdvOut", "Rescale"},
};

/** The output settings Free changes, as one string (to tell whether a set up changed them) */
static QString videoState(config_t *cfg)
{
	QStringList v;
	for (auto &k : FREE_KEYS)
		v << QString::fromUtf8(config_get_string(cfg, k[0], k[1]));
	return v.join(' ');
}

/** Free: the output inside the profile's size (never above the canvas), its fps */
static void applyFreeVideo(config_t *cfg, const QJsonObject &video, QString *size)
{
	if (!config_has_user_value(cfg, FREE_SECTION, FREE_BACKUP)) {
		QJsonObject backup;
		for (auto &k : FREE_KEYS)
			backup[QString("%1/%2").arg(k[0], k[1])] =
				config_has_user_value(cfg, k[0], k[1])
					? QJsonValue(QString::fromUtf8(config_get_string(cfg, k[0], k[1])))
					: QJsonValue();
		config_set_string(cfg, FREE_SECTION, FREE_BACKUP,
				  QJsonDocument(backup).toJson(QJsonDocument::Compact).constData());
	}
	// the canvas stays: their scenes are laid out on it; OBS scales its output down
	// inside the profile's box (1920x1080), the canvas's shape, never bigger than the canvas: an
	// ultrawide 3440x1440 is 1920x804, not 2580x1080 (Twitch takes at most 1920 wide)
	uint64_t baseW = config_get_uint(cfg, "Video", "BaseCX"), baseH = config_get_uint(cfg, "Video", "BaseCY");
	uint64_t maxW = (uint64_t)video["outputWidth"].toInt(1920) & ~1ull;
	uint64_t maxH = (uint64_t)video["outputHeight"].toInt(1080) & ~1ull;
	uint64_t w = baseW, h = baseH;
	// even numbers (encoders want them), rounded to the nearest
	auto even = [](uint64_t num, uint64_t den) {
		return (((num + den / 2) / den) + 1) & ~1ull;
	};
	if (baseW && baseH && (baseW > maxW || baseH > maxH)) {
		if (baseW * maxH > maxW * baseH) {
			w = maxW; // wider than the box: its width decides
			h = even(baseH * maxW, baseW);
		} else {
			h = maxH;
			w = even(baseW * maxH, baseH);
		}
	}
	int fps = video["fps"].toInt(60);
	config_set_uint(cfg, "Video", "OutputCX", w);
	config_set_uint(cfg, "Video", "OutputCY", h);
	if (fps == 30 || fps == 60) {
		config_set_uint(cfg, "Video", "FPSType", 0); // OBS's common values
		config_set_string(cfg, "Video", "FPSCommon", QByteArray::number(fps).constData());
	} else {
		config_set_uint(cfg, "Video", "FPSType", 1);
		config_set_uint(cfg, "Video", "FPSInt", (uint64_t)fps);
	}
	// the stream encoder's own rescale would undo the output size
	config_set_bool(cfg, "AdvOut", "Rescale", false);
	*size = QString("%1x%2 at %3 fps").arg(w).arg(h).arg(fps);
}

/** A paid plan after Free: the output as it was before */
static void restorePaidVideo(config_t *cfg)
{
	if (!config_has_user_value(cfg, FREE_SECTION, FREE_BACKUP))
		return;
	QJsonObject backup =
		QJsonDocument::fromJson(QByteArray(config_get_string(cfg, FREE_SECTION, FREE_BACKUP))).object();
	for (auto &k : FREE_KEYS) {
		QJsonValue v = backup[QString("%1/%2").arg(k[0], k[1])];
		if (v.isString())
			config_set_string(cfg, k[0], k[1], v.toString().toUtf8().constData());
		else
			config_remove_value(cfg, k[0], k[1]);
	}
	config_remove_value(cfg, FREE_SECTION, FREE_BACKUP);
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
	// Free: OBS's output is what Twitch gets. A paid plan after Free: the output they had before
	bool onFree = profile["plan"].toString() == "free";
	QString oldVideo = videoState(cfg), freeSize;
	if (onFree)
		applyFreeVideo(cfg, profile["video"].toObject(), &freeSize);
	else
		restorePaidVideo(cfg);
	bool videoChanged = videoState(cfg) != oldVideo;
	config_save_safe(cfg, "tmp", nullptr);

	int keyframe = profile["encoder"].toObject()["keyframeIntervalSeconds"].toInt(2);
	writeEncoderSettings(encoder, bitrateKbps, keyframe);
	setService(server);

	if (oldMode != "Advanced" || oldEncoder != encoder || videoChanged) {
		// OBS builds its outputs (and its video) when a profile loads: load ours again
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
			bool newEncoder = oldMode != "Advanced" || oldEncoder != encoder;
			r.message = QString("Set up. Restart OBS once so the new %1 loads.")
					    .arg(newEncoder ? "encoder" : "output size");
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
	if (onFree)
		r.message += QString(" Free plan: OBS sends %1, the most Twitch takes (Twitch gets your video as is).")
				     .arg(freeSize);
	obs_log(LOG_INFO, "set up for TangiStream: %s at %d kbps, %d audio tracks%s%s", encoder.toUtf8().constData(),
		bitrateKbps, tracks, onFree ? ", Free: " : "", freeSize.toUtf8().constData());
	return r;
}
