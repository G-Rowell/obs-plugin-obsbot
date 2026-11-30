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

#pragma once

/*
 * Links OBS "Video Capture Device" sources to physical cameras by reading the
 * device each source is configured to use. This is what lets the plugin tell
 * two identical cameras apart: each one is identified by the OBS source that
 * shows it.
 */

#include "../core/camera-device.hpp"

#include <obs.h>

#include <memory>
#include <string>
#include <vector>

namespace obsbot {

class CameraController;

/* Platform device reference stored in a camera source's settings, or "". */
std::string sourceDeviceReference(obs_source_t *source);

bool deviceMatchesReference(const DeviceInfo &info, const std::string &reference);

/* The controller of the camera an OBS source captures from, if known. */
std::shared_ptr<CameraController> controllerForSource(obs_source_t *source);

/* Names of all OBS sources that capture from the given camera. */
std::vector<std::string> sourcesUsingCamera(const DeviceInfo &info);

} // namespace obsbot
