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
 * Development aid: in-memory cameras that behave like an OBSBOT Tiny 4K.
 * Enabled by setting the environment variable OBSBOT_SIMULATE=<count>
 * before starting OBS, so the UI can be exercised without hardware.
 */

#include "camera-device.hpp"

#include <memory>
#include <string>
#include <vector>

namespace obsbot {

constexpr const char *kSimulatedKeyPrefix = "sim:";

/* Number of simulated cameras requested through OBSBOT_SIMULATE (0 if unset). */
int simulatedCameraCount();

std::vector<DeviceInfo> simulatedDevices(int count);
bool isSimulatedDevice(const DeviceInfo &info);
std::unique_ptr<CameraDevice> openSimulatedDevice(const DeviceInfo &info);

/* openDevice() that also understands simulated devices. */
std::unique_ptr<CameraDevice> openAnyDevice(const DeviceInfo &info, std::string &error);

} // namespace obsbot
