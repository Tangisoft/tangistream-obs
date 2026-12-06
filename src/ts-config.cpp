#include "ts-config.hpp"

#include <obs-module.h>
#include <util/platform.h>

#include <QJsonDocument>

static QString configFile()
{
	char *dir = obs_module_config_path("");
	if (dir) {
		os_mkdirs(dir);
		bfree(dir);
	}
	char *p = obs_module_config_path("config.json");
	QString s = QString::fromUtf8(p ? p : "");
	bfree(p);
	return s;
}

static bool tsLoadConfigShown();

TsConfig tsLoadConfig()
{
	TsConfig c;
	QByteArray path = configFile().toUtf8();
	obs_data_t *d = obs_data_create_from_json_file_safe(path.constData(), "bak");
	if (!d)
		return c;
	// TANGISTREAM_SERVER lets a developer point the plugin at a test server
	const char *env = getenv("TANGISTREAM_SERVER");
	const char *server = obs_data_get_string(d, "server");
	if (env && *env)
		c.server = QString::fromUtf8(env);
	else if (server && *server)
		c.server = QString::fromUtf8(server);
	c.token = QString::fromUtf8(obs_data_get_string(d, "token"));
	c.username = QString::fromUtf8(obs_data_get_string(d, "username"));
	c.bitrateKbps = (int)obs_data_get_int(d, "bitrateKbps");
	c.uploadMbps = obs_data_get_double(d, "uploadMbps");
	c.dockShown = obs_data_get_bool(d, "dockShown");
	c.previousProfile = QString::fromUtf8(obs_data_get_string(d, "previousProfile"));
	obs_data_t *audio = obs_data_get_obj(d, "audio");
	if (audio)
		c.audio = QJsonDocument::fromJson(obs_data_get_json(audio)).object();
	obs_data_release(audio);
	obs_data_release(d);
	return c;
}

void tsSaveConfig(const TsConfig &c)
{
	obs_data_t *d = obs_data_create();
	// the dock's copy may predate the first-run flag: never un-set it
	bool shown = c.dockShown || tsLoadConfigShown();
	obs_data_set_string(d, "server", c.server.toUtf8().constData());
	obs_data_set_string(d, "token", c.token.toUtf8().constData());
	obs_data_set_string(d, "username", c.username.toUtf8().constData());
	obs_data_set_int(d, "bitrateKbps", c.bitrateKbps);
	obs_data_set_double(d, "uploadMbps", c.uploadMbps);
	obs_data_set_bool(d, "dockShown", shown);
	obs_data_set_string(d, "previousProfile", c.previousProfile.toUtf8().constData());
	obs_data_t *audio =
		obs_data_create_from_json(QJsonDocument(c.audio).toJson(QJsonDocument::Compact).constData());
	obs_data_set_obj(d, "audio", audio);
	obs_data_release(audio);
	QByteArray path = configFile().toUtf8();
	obs_data_save_json_safe(d, path.constData(), "tmp", "bak");
	obs_data_release(d);
}

static bool tsLoadConfigShown()
{
	QByteArray path = configFile().toUtf8();
	obs_data_t *d = obs_data_create_from_json_file_safe(path.constData(), "bak");
	bool shown = d && obs_data_get_bool(d, "dockShown");
	obs_data_release(d);
	return shown;
}
