#include "ts-config.hpp"

#include <obs-module.h>
#include <util/platform.h>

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
	c.pickedSet = obs_data_has_user_value(d, "picked");
	obs_data_array_t *a = obs_data_get_array(d, "picked");
	for (size_t i = 0; a && i < obs_data_array_count(a); i++) {
		obs_data_t *item = obs_data_array_item(a, i);
		c.picked << QString::fromUtf8(obs_data_get_string(item, "id"));
		obs_data_release(item);
	}
	obs_data_array_release(a);
	c.bitrateKbps = (int)obs_data_get_int(d, "bitrateKbps");
	c.uploadMbps = obs_data_get_double(d, "uploadMbps");
	c.dockShown = obs_data_get_bool(d, "dockShown");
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
	if (c.pickedSet) {
		obs_data_array_t *a = obs_data_array_create();
		for (const QString &id : c.picked) {
			obs_data_t *item = obs_data_create();
			obs_data_set_string(item, "id", id.toUtf8().constData());
			obs_data_array_push_back(a, item);
			obs_data_release(item);
		}
		obs_data_set_array(d, "picked", a);
		obs_data_array_release(a);
	}
	obs_data_set_int(d, "bitrateKbps", c.bitrateKbps);
	obs_data_set_double(d, "uploadMbps", c.uploadMbps);
	obs_data_set_bool(d, "dockShown", shown);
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
