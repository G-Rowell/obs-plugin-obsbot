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
 * Helpers that interpret the device identifiers stored in the settings of
 * OBS' own camera sources, so a camera can be matched to the OBS source that
 * shows it. Pure string handling, no platform APIs.
 */

#include <cstdint>
#include <string>

namespace obsbot {

/*
 * win-dshow stores "video_device_id" as "<name>:<path>" where both parts have
 * '#' encoded as "#22" and ':' encoded as "#3A".
 */
bool decodeDshowDeviceId(const std::string &encoded, std::string &name, std::string &path);

/* Parse "vid_XXXX" / "pid_XXXX" from a Windows device path (case insensitive). */
bool parseVidPidFromPath(const std::string &path, uint16_t &vendorId, uint16_t &productId);

/*
 * macOS AVFoundation unique IDs of USB cameras look like
 * "0x14200000046d0825": location ID (8 hex digits) + VID (4) + PID (4).
 */
bool parseMacUniqueId(const std::string &uniqueId, uint32_t &locationId, uint16_t &vendorId, uint16_t &productId);
std::string formatMacUniqueId(uint32_t locationId, uint16_t vendorId, uint16_t productId);

std::string asciiLower(std::string s);

} // namespace obsbot
