#include "ts-sources.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.hpp>
#include <plugin-support.h>

#include <cstring>

namespace ts {

static const char *BROWSER = "browser_source";

static bool deselect(obs_scene_t *, obs_sceneitem_t *item, void *)
{
	obs_sceneitem_select(item, false);
	return true;
}

/** Fill the canvas (a 1920x1080 page on a 1080p or 1440p canvas fills it exactly), selected so they can drag it */
static void placeNew(obs_scene_t *scene, obs_sceneitem_t *item)
{
	obs_video_info ovi = {};
	if (obs_get_video_info(&ovi) && ovi.base_width && ovi.base_height) {
		vec2 pos = {0.0f, 0.0f};
		vec2 bounds = {(float)ovi.base_width, (float)ovi.base_height};
		obs_sceneitem_set_alignment(item, OBS_ALIGN_LEFT | OBS_ALIGN_TOP);
		obs_sceneitem_set_pos(item, &pos);
		obs_sceneitem_set_bounds_type(item, OBS_BOUNDS_SCALE_INNER);
		obs_sceneitem_set_bounds_alignment(item, OBS_ALIGN_CENTER);
		obs_sceneitem_set_bounds(item, &bounds);
	}
	obs_sceneitem_set_order(item, OBS_ORDER_MOVE_TOP);
	obs_scene_enum_items(scene, deselect, nullptr);
	obs_sceneitem_select(item, true);
}

/** The alerts' sound through OBS's mixer, and in the streamer's headphones. Without
 *  "Control audio via OBS" a Browser source plays straight to the speakers: OBS never has it,
 *  so it's on no track and never reaches the stream (John, 2026-12-06). */
static void routeSound(obs_source_t *source)
{
	OBSDataAutoRelease now = obs_source_get_settings(source);
	if (!obs_data_get_bool(now, "reroute_audio")) {
		OBSDataAutoRelease on = obs_data_create();
		obs_data_set_bool(on, "reroute_audio", true);
		obs_source_update(source, on);
	}
	// monitor-only would keep it off the stream, so only "off" is changed; OBS 30+ drops the
	// copy Desktop Audio would catch when it captures the monitoring device
	if (obs_source_get_monitoring_type(source) == OBS_MONITORING_TYPE_NONE)
		obs_source_set_monitoring_type(source, OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT);
}

AlertsResult addAlertsSource(const QJsonObject &alerts, QString *err, QString *uuid)
{
	auto fail = [err](const QString &why) {
		if (err)
			*err = why;
		return AlertsResult::Failed;
	};
	QString url = alerts["url"].toString();
	QString name = alerts["sourceName"].toString("TangiStream Alerts");
	int width = alerts["width"].toInt(1920);
	int height = alerts["height"].toInt(1080);
	if (url.isEmpty())
		return fail("TangiStream didn't send an alerts page. Try again in a moment.");
	if (name.isEmpty())
		name = "TangiStream Alerts";
	// obs-browser is optional (some Linux packages leave it out)
	if (!obs_source_get_display_name(BROWSER))
		return fail("This OBS has no Browser source, which the alerts need. "
			    "Install OBS from obsproject.com (it includes it), then try again.");

	// studio mode: the scene being edited is the preview, not what's on air
	OBSSourceAutoRelease sceneSource = obs_frontend_preview_program_mode_active()
						   ? obs_frontend_get_current_preview_scene()
						   : obs_frontend_get_current_scene();
	obs_scene_t *scene = obs_scene_from_source(sceneSource);
	if (!scene)
		return fail("Pick a scene in OBS first.");

	QByteArray nameUtf8 = name.toUtf8();
	OBSDataAutoRelease settings = obs_data_create();
	obs_data_set_bool(settings, "is_local_file", false);
	obs_data_set_string(settings, "url", url.toUtf8().constData());
	obs_data_set_int(settings, "width", width);
	obs_data_set_int(settings, "height", height);

	OBSSourceAutoRelease source = obs_get_source_by_name(nameUtf8.constData());
	bool created = false;
	if (source) {
		if (strcmp(obs_source_get_unversioned_id(source), BROWSER) != 0)
			return fail(QString("You already have a source named \"%1\" that isn't a Browser source. "
					    "Rename it, then try again.")
					    .arg(name));
		// the page and its size, and its sound through OBS: their other tweaks (CSS, FPS, volume) stay
		obs_source_update(source, settings);
		routeSound(source);
	} else {
		// keep the page running when it's hidden or in another scene: an alert that
		// arrives while it's off screen shouldn't need the page to load first
		obs_data_set_bool(settings, "shutdown", false);
		obs_data_set_bool(settings, "restart_when_active", false);
		obs_data_set_bool(settings, "reroute_audio", true);
		source = obs_source_create(BROWSER, nameUtf8.constData(), settings, nullptr);
		if (!source)
			return fail("OBS couldn't make the Browser source.");
		routeSound(source);
		created = true;
	}
	if (uuid)
		*uuid = QString::fromUtf8(obs_source_get_uuid(source));

	// already here (a group counts): leave it where they put it
	if (!created && obs_scene_find_source_recursive(scene, nameUtf8.constData()))
		return AlertsResult::Updated;
	obs_sceneitem_t *item = obs_scene_add(scene, source);
	if (!item)
		return fail("OBS couldn't add the alerts to this scene.");
	placeNew(scene, item);
	obs_log(LOG_INFO, "alerts source %s in scene %s", created ? "created" : "added",
		obs_source_get_name(sceneSource));
	return AlertsResult::Added;
}

} // namespace ts
