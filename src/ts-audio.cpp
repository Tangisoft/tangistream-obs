#include "ts-audio.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.hpp>
#include <plugin-support.h>
#include <util/config-file.h>

#include <QJsonArray>
#include <QSet>

#include "ts-setup.hpp"

namespace ts {

// tracks 2-6; bit 0 (track 1) is never in a mask we change
static const uint32_t TRACKS_2_TO_6 = 0x3E;

QList<Role> allRoles()
{
	return {Role::Mic, Role::Game, Role::Music, Role::Discord, Role::Alerts, Role::Other, Role::Off};
}

QString roleLabel(Role r)
{
	switch (r) {
	case Role::Mic:
		return "Mic / Voice";
	case Role::Game:
		return "Game";
	case Role::Music:
		return "Music";
	case Role::Discord:
		return "Discord / Chat";
	case Role::Alerts:
		return "Alerts";
	case Role::Other:
		return "Other";
	case Role::Off:
		break;
	}
	return "Leave out";
}

/** The track's name in OBS and in the panel's mixer */
static QString trackName(Role r)
{
	switch (r) {
	case Role::Mic:
		return "Mic";
	case Role::Discord:
		return "Discord";
	default:
		return roleLabel(r);
	}
}

int roleTrack(Role r)
{
	switch (r) {
	case Role::Mic:
		return 2;
	case Role::Game:
		return 3;
	case Role::Music:
		return 4;
	case Role::Discord:
		return 5;
	case Role::Alerts:
	case Role::Other:
		return 6;
	case Role::Off:
		break;
	}
	return 0;
}

static uint32_t roleBit(Role r)
{
	int t = roleTrack(r);
	return t ? 1u << (t - 1) : 0;
}

QString roleKey(Role r)
{
	static const char *keys[] = {"mic", "game", "music", "discord", "alerts", "other", "off"};
	return keys[(int)r];
}

Role roleFromKey(const QString &key)
{
	for (Role r : allRoles())
		if (roleKey(r) == key)
			return r;
	return Role::Off;
}

/** The panel's role for the track (auto mix): only voice, game and music mean something there */
static QString serverRole(Role r)
{
	switch (r) {
	case Role::Mic:
		return "voice";
	case Role::Game:
		return "game";
	case Role::Music:
		return "music";
	default:
		return "off";
	}
}

Role suggestRole(const QString &kind, const QString &name)
{
	QString n = name.toLower();
	bool musicName = n.contains("music") || n.contains("spotify");
	if (kind == "wasapi_input_capture" || kind == "pulse_input_capture" || kind == "coreaudio_input_capture" ||
	    kind == "alsa_input_capture")
		return Role::Mic;
	if (kind == "wasapi_output_capture" || kind == "pulse_output_capture" || kind == "coreaudio_output_capture" ||
	    kind == "sck_audio_capture")
		return Role::Game;
	// Application Audio Capture: the app it captures is usually in the name
	if (kind == "wasapi_process_output_capture")
		return n.contains("discord") ? Role::Discord : musicName ? Role::Music : Role::Game;
	if (kind == "browser_source" && n.contains("alert"))
		return Role::Alerts;
	if ((kind == "ffmpeg_source" || kind == "vlc_source") && musicName)
		return Role::Music;
	return Role::Off;
}

QString currentCollection()
{
	char *c = obs_frontend_get_current_scene_collection();
	QString s = QString::fromUtf8(c ? c : "");
	bfree(c);
	return s;
}

namespace {
struct Collect {
	QList<AudioSource> list;
	QSet<QString> seen;
};
} // namespace

static void collect(Collect &c, obs_source_t *s)
{
	if (!s || !(obs_source_get_output_flags(s) & OBS_SOURCE_AUDIO))
		return;
	// hidden and private sources are OBS's or other plugins' own, not the streamer's
	if (obs_source_is_hidden(s) || obs_obj_is_private(s) || obs_source_removed(s))
		return;
	QString uuid = QString::fromUtf8(obs_source_get_uuid(s));
	if (uuid.isEmpty() || c.seen.contains(uuid))
		return;
	c.seen.insert(uuid);
	AudioSource a;
	a.uuid = uuid;
	a.name = QString::fromUtf8(obs_source_get_name(s));
	a.kind = QString::fromUtf8(obs_source_get_unversioned_id(s));
	a.mixers = obs_source_get_audio_mixers(s);
	a.suggested = suggestRole(a.kind, a.name);
	c.list << a;
}

static bool collectItem(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	auto *c = static_cast<Collect *>(param);
	if (obs_sceneitem_is_group(item))
		obs_sceneitem_group_enum_items(item, collectItem, param);
	else
		collect(*c, obs_sceneitem_get_source(item));
	return true;
}

QList<AudioSource> audioSources()
{
	Collect c;
	// Desktop Audio, Mic/Aux and the other global channels (1-6) first, like OBS's mixer
	for (uint32_t ch = 1; ch <= 6; ch++) {
		OBSSourceAutoRelease s = obs_get_output_source(ch);
		collect(c, s);
	}
	// then what's in a scene: a source in no scene makes no sound
	obs_frontend_source_list scenes = {};
	obs_frontend_get_scenes(&scenes);
	for (size_t i = 0; i < scenes.sources.num; i++)
		obs_scene_enum_items(obs_scene_from_source(scenes.sources.array[i]), collectItem, &c);
	obs_frontend_source_list_free(&scenes);
	return c.list;
}

QStringList sourcesUsingTracks(const QList<AudioSource> &sources, const QJsonObject &state)
{
	QJsonObject backup = state["backup"].toObject();
	QStringList names;
	for (const AudioSource &a : sources) {
		// ours from an earlier apply: not "already in use"
		uint32_t before = backup.contains(a.uuid) ? (uint32_t)backup.value(a.uuid).toInteger() : a.mixers;
		if (before & TRACKS_2_TO_6)
			names << a.name;
	}
	return names;
}

static bool backupSource(void *param, obs_source_t *s)
{
	auto *backup = static_cast<QJsonObject *>(param);
	if (!(obs_source_get_output_flags(s) & OBS_SOURCE_AUDIO))
		return true;
	QString uuid = QString::fromUtf8(obs_source_get_uuid(s));
	// a second apply keeps the first backup: that one is what they had before us
	if (!uuid.isEmpty() && !backup->contains(uuid))
		(*backup)[uuid] = (qint64)obs_source_get_audio_mixers(s);
	return true;
}

static void writeTrackNames(const QMap<QString, Role> &roles)
{
	QMap<int, QString> names = {{1, "Full mix"}};
	QJsonArray tracks = audioBody(roles)["tracks"].toArray();
	for (int t = 2; t <= 6; t++)
		if (!tracks[t - 1].toString().isEmpty())
			names[t] = tracks[t - 1].toString();
	config_t *cfg = obs_frontend_get_profile_config();
	for (auto it = names.begin(); it != names.end(); ++it)
		config_set_string(cfg, "AdvOut", QString("Track%1Name").arg(it.key()).toUtf8().constData(),
				  it.value().toUtf8().constData());
	// every track goes out over SRT (as set up); the panel's mixer picks who hears which
	config_set_int(cfg, "AdvOut", "StreamMultiTrackAudioMixes", 0x3F);
	config_save_safe(cfg, "tmp", nullptr);
}

bool applyAudio(const QMap<QString, Role> &roles, AudioMode mode, QJsonObject &state, QString *message)
{
	auto say = [message](const QString &m) {
		if (message)
			*message = m;
	};
	if (obs_frontend_streaming_active() || obs_frontend_recording_active()) {
		say("Stop streaming and recording first, then apply.");
		return false;
	}
	// names are profile settings: never write them into the streamer's own profile
	if (tsCurrentProfile() != TS_PROFILE) {
		say("Set up OBS for TangiStream first (it makes the TangiStream profile the track names go in).");
		return false;
	}

	if (mode != AudioMode::NamesOnly) {
		QJsonObject backup = state["backup"].toObject();
		obs_enum_sources(backupSource, &backup);
		// the global channels (Desktop Audio, Mic/Aux) too, whether or not OBS lists them as public
		for (const AudioSource &a : audioSources())
			if (!backup.contains(a.uuid))
				backup[a.uuid] = (qint64)a.mixers;
		state["backup"] = backup;
		QJsonObject before = state["roles"].toObject();
		// an earlier "Use them anyway" stays in force: the layout owns tracks 2-6 now
		if (state["mode"].toString() == "claim")
			mode = AudioMode::Claim;
		int changed = 0;
		for (auto it = roles.begin(); it != roles.end(); ++it) {
			OBSSourceAutoRelease s = obs_get_source_by_uuid(it.key().toUtf8().constData());
			// nothing changes on a source that isn't in the backup: undo couldn't put it back
			if (!s || !backup.contains(it.key()))
				continue;
			uint32_t cur = obs_source_get_audio_mixers(s);
			uint32_t orig = (uint32_t)backup.value(it.key()).toInteger();
			uint32_t want;
			if (mode == AudioMode::Claim) {
				want = (cur & ~TRACKS_2_TO_6) | roleBit(it.value());
			} else {
				// take back only the track we added last time (a changed role), never theirs
				uint32_t ours = roleBit(roleFromKey(before.value(it.key()).toString())) & ~orig;
				want = (cur & ~ours) | roleBit(it.value());
			}
			// track 1 stays exactly as it was
			want = (want & ~1u) | (cur & 1u);
			if (want != cur) {
				obs_source_set_audio_mixers(s, want);
				changed++;
			}
		}
		obs_log(LOG_INFO, "audio setup: %d source(s) changed (%s)", changed,
			mode == AudioMode::Claim ? "tracks 2-6 set" : "tracks added");
	}
	writeTrackNames(roles);

	QJsonObject saved;
	for (auto it = roles.begin(); it != roles.end(); ++it)
		saved[it.key()] = roleKey(it.value());
	state["roles"] = saved;
	state["mode"] = mode == AudioMode::Claim ? "claim" : mode == AudioMode::NamesOnly ? "names" : "add";
	say(mode == AudioMode::NamesOnly ? "Tracks named. Your sources' track checkboxes weren't changed."
					 : "Done. Track 1 is still your full mix; the others carry one kind of sound "
					   "each. Undo audio setup puts every checkbox back.");
	return true;
}

int undoAudio(QJsonObject &state)
{
	QJsonObject backup = state["backup"].toObject();
	int restored = 0;
	for (auto it = backup.begin(); it != backup.end(); ++it) {
		OBSSourceAutoRelease s = obs_get_source_by_uuid(it.key().toUtf8().constData());
		if (!s)
			continue;
		uint32_t orig = (uint32_t)it.value().toInteger();
		if (obs_source_get_audio_mixers(s) != orig) {
			obs_source_set_audio_mixers(s, orig);
			restored++;
		}
	}
	state = QJsonObject();
	obs_log(LOG_INFO, "audio setup undone: %d source(s) restored", restored);
	return restored;
}

QJsonObject audioBody(const QMap<QString, Role> &roles)
{
	QSet<int> used;
	for (Role r : roles)
		if (r != Role::Off)
			used.insert((int)r);
	QJsonArray tracks{"Full mix"}, kinds{"off"};
	for (int t = 2; t <= 6; t++) {
		QStringList names;
		QString kind = "off";
		for (Role r : allRoles())
			if (roleTrack(r) == t && used.contains((int)r)) {
				names << trackName(r);
				kind = serverRole(r);
			}
		// "" keeps the name the panel has (normalize_audio): an unused track isn't renamed
		tracks.append(names.join(" + "));
		kinds.append(kind);
	}
	return {{"tracks", tracks}, {"roles", kinds}};
}

QString audioSummary(const QJsonObject &state)
{
	QJsonObject roles = state["roles"].toObject();
	QMap<int, QStringList> byTrack;
	for (auto it = roles.begin(); it != roles.end(); ++it) {
		Role r = roleFromKey(it.value().toString());
		if (r == Role::Off)
			continue;
		OBSSourceAutoRelease s = obs_get_source_by_uuid(it.key().toUtf8().constData());
		if (s)
			byTrack[roleTrack(r)] << QString::fromUtf8(obs_source_get_name(s));
	}
	QMap<QString, Role> live;
	for (auto it = roles.begin(); it != roles.end(); ++it)
		live[it.key()] = roleFromKey(it.value().toString());
	QJsonArray names = audioBody(live)["tracks"].toArray();
	QStringList parts;
	for (auto it = byTrack.begin(); it != byTrack.end(); ++it) {
		it.value().sort(Qt::CaseInsensitive);
		parts << QString("Track %1 %2: %3")
				 .arg(it.key())
				 .arg(names[it.key() - 1].toString(), it.value().join(", "));
	}
	return parts.join(" · ");
}

} // namespace ts
