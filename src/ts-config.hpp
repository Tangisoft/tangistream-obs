#pragma once
// What the plugin remembers between OBS runs, in its own config folder
// (obs_module_config_path): the server, the API token (like OBS keeps stream keys,
// in the user's OBS settings folder) and where the streamer last chose to go live.
// Also what it needs to put things back: the profile they were on before ours, and
// the audio track checkboxes it changed (ts-audio).
#include <QJsonObject>
#include <QString>
#include <QStringList>

struct TsConfig {
	QString server = "https://app.tangistream.com";
	QString token;
	QString username;
	int bitrateKbps = 0;
	double uploadMbps = 0;
	/** shown once on first run, after that where the streamer put it */
	bool dockShown = false;
	/** the OBS profile they were on before we switched to "TangiStream" ("Back to my old setup") */
	QString previousProfile;
	/** per scene collection: the audio step's backup and roles (see ts-audio.hpp) */
	QJsonObject audio;
};

TsConfig tsLoadConfig();
void tsSaveConfig(const TsConfig &c);
