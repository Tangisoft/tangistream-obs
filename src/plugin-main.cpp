/*
TangiStream for OBS
Copyright (C) 2026 TangiSoft <support@tangistream.com>

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

// One dock, "TangiStream": sign in with a code, set OBS up for TangiStream in one
// click, see one health light, pick where to go live and press one button.
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <plugin-support.h>

#include <QDockWidget>
#include <QMainWindow>
#include <QTimer>

#include "ts-config.hpp"
#include "ts-dock.hpp"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

MODULE_EXPORT const char *obs_module_description(void)
{
	return "TangiStream: stream once from OBS, go live everywhere.";
}

static TangiStreamDock *dock = nullptr;

bool obs_module_load(void)
{
	obs_log(LOG_INFO, "loaded (version %s)", PLUGIN_VERSION);
	return true;
}

// the main window exists by now; docks must be added after it does
void obs_module_post_load(void)
{
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	dock = new TangiStreamDock(main);
	if (!obs_frontend_add_dock_by_id("tangistream", "TangiStream", dock)) {
		obs_log(LOG_WARNING, "could not add the TangiStream dock");
		return;
	}
	// OBS adds new docks hidden (under Docks); a new user would never find it. Show it
	// once, after OBS has restored the saved dock layout, then it's theirs to place.
	QTimer::singleShot(1500, main, [main]() {
		TsConfig c = tsLoadConfig();
		auto *qd = dock ? qobject_cast<QDockWidget *>(dock->parentWidget()) : nullptr;
		if (c.dockShown || !qd)
			return;
		qd->setFloating(false);
		main->addDockWidget(Qt::RightDockWidgetArea, qd);
		qd->show();
		qd->raise();
		c.dockShown = true;
		tsSaveConfig(c);
	});
}

void obs_module_unload(void)
{
	// OBS owns the dock widget once added and deletes it with the main window
	dock = nullptr;
	obs_log(LOG_INFO, "unloaded");
}
