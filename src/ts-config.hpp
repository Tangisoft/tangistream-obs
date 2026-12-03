#pragma once
// What the plugin remembers between OBS runs, in its own config folder
// (obs_module_config_path): the server, the API token (like OBS keeps stream keys,
// in the user's OBS settings folder) and where the streamer last chose to go live.
#include <QString>
#include <QStringList>

struct TsConfig {
	QString server = "https://app.tangistream.com";
	QString token;
	QString username;
	QStringList picked;
	bool pickedSet = false;
	int bitrateKbps = 0;
	double uploadMbps = 0;
	/** shown once on first run, after that where the streamer put it */
	bool dockShown = false;
};

TsConfig tsLoadConfig();
void tsSaveConfig(const TsConfig &c);
