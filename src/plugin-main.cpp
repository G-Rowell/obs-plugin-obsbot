/*
OBSBOT Camera Control for OBS
Copyright (C) 2026 G-Rowell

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

#include <obs-module.h>
#include <plugin-support.h>

#include "plugin/camera-manager.hpp"
#include "plugin/obsbot-filter.hpp"

#ifdef OBSBOT_WITH_FRONTEND
#include <obs-frontend-api.h>
#endif

#ifdef OBSBOT_WITH_QT
#include "ui/obsbot-dock.hpp"
#endif

#include <string>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

MODULE_EXPORT const char *obs_module_name(void)
{
	return "OBSBOT Camera Control";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return obs_module_text("OBSBOT.Description");
}

#ifdef OBSBOT_WITH_FRONTEND
static void onFrontendEvent(enum obs_frontend_event event, void *)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_EXIT:
		/* Never leave a camera moving when OBS closes. */
		obsbot::CameraManager::instance().stopAllMotion();
		obsbot::CameraManager::instance().saveNow();
		break;
	default:
		break;
	}
}
#endif

bool obs_module_load(void)
{
	char *configPath = obs_module_config_path("cameras.json");
	const std::string configFile = configPath ? configPath : "";
	bfree(configPath);

	obsbot::CameraManager::instance().start(configFile);
	obsbot::registerObsbotFilter();

#ifdef OBSBOT_WITH_FRONTEND
	obs_frontend_add_event_callback(onFrontendEvent, nullptr);
#endif
#ifdef OBSBOT_WITH_QT
	obsbot::registerObsbotDock();
#endif

	obs_log(LOG_INFO, "plugin loaded successfully (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
#ifdef OBSBOT_WITH_FRONTEND
	obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
#endif
	obsbot::CameraManager::instance().stop();
	obs_log(LOG_INFO, "plugin unloaded");
}
