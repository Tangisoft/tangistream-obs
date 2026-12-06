#pragma once
// The audio step: SRT carries up to 6 audio tracks and the TangiStream panel mixes
// them per platform, so each kind of sound (mic, game, music, Discord, alerts) gets
// a track of its own. This file finds the audio sources, suggests a role for each,
// ticks their track checkboxes, names the tracks, and puts everything back.
//
// The catch: a source's track checkboxes (obs_source_set_audio_mixers) live in the
// scene collection, which every profile shares, so they reach the streamer's old
// profile too. The rules that keep that safe:
// - track 1 (bit 0) is never changed: it stays OBS's normal full mix, the one their
//   old profile streams and records with, and the panel sends only track 1 until
//   they route the others;
// - before the first change every audio source's mask is saved in the plugin config
//   (per scene collection, by source UUID), and a second apply never replaces that
//   first backup; "Undo audio setup" puts every mask back exactly;
// - tracks 2-6 are only added to, unless sources already use them (OBS ticks all 6
//   on every new source) and the streamer chose "Use them anyway": then tracks 2-6
//   are set to the layout, still undoable from the backup.
// Track names (AdvOut/Track{n}Name) are profile settings: written only while OBS is
// on the TangiStream profile.
//
// Call on OBS's UI thread.
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

namespace ts {

/** Each role has a fixed track; Alerts and Other share track 6 (six tracks, seven kinds of sound) */
enum class Role { Mic, Game, Music, Discord, Alerts, Other, Off };

struct AudioSource {
	QString uuid;
	QString name;
	/** OBS's source type, unversioned (wasapi_input_capture, browser_source…) */
	QString kind;
	uint32_t mixers = 0;
	Role suggested = Role::Off;
};

enum class AudioMode {
	Add,       // tracks 2-6 were free: only add the role's track
	Claim,     // "Use them anyway": tracks 2-6 set to the layout
	NamesOnly, // "Only name the tracks": no checkbox changes
};

/** In the dropdown's order (Off last: "Leave out") */
QList<Role> allRoles();
QString roleLabel(Role r);
/** 2-6, or 0 for Off */
int roleTrack(Role r);
Role roleFromKey(const QString &key);
QString roleKey(Role r);

/** Audio sources in use: the global ones (Desktop Audio, Mic/Aux) and those in a scene */
QList<AudioSource> audioSources();
Role suggestRole(const QString &kind, const QString &name);

/** The scene collection's name: the plugin config's audio state is kept per collection */
QString currentCollection();

/** Sources already on tracks 2-6 that we haven't backed up (state = this collection's) */
QStringList sourcesUsingTracks(const QList<AudioSource> &sources, const QJsonObject &state);

/** Track names in our profile + checkboxes. `state` is this collection's entry in the config. */
bool applyAudio(const QMap<QString, Role> &roles, AudioMode mode, QJsonObject &state, QString *message);
/** Puts every backed-up mask back; returns how many sources it restored */
int undoAudio(QJsonObject &state);

/** {tracks:[6 names], roles:[6 roles]} for POST /api/v1/audio ("" = keep the panel's name) */
QJsonObject audioBody(const QMap<QString, Role> &roles);
/** "Track 2 Mic: Blue Yeti · Track 3 Game: Desktop Audio", empty when nothing is set */
QString audioSummary(const QJsonObject &state);

} // namespace ts
