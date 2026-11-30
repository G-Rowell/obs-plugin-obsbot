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

#include "uvc.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace obsbot {

struct ExtensionUnitDesc {
	uint8_t unitId = 0;
	Guid guid;
	uint8_t numControls = 0;
	uint32_t controlsBitmap = 0;
};

/* The parts of a UVC VideoControl interface the plugin needs. */
struct VideoControlTopology {
	uint8_t interfaceNumber = 0;
	uint8_t cameraTerminalId = 0; /* 0 when the interface has no camera terminal */
	uint8_t processingUnitId = 0; /* 0 when the interface has no processing unit */
	std::vector<ExtensionUnitDesc> extensionUnits;

	const ExtensionUnitDesc *findExtensionUnit(const Guid &guid) const;
};

/*
 * Parse a raw USB descriptor blob (a configuration descriptor with all of its
 * sub-descriptors, optionally preceded by the device descriptor as in the
 * Linux sysfs "descriptors" file) and return every VideoControl interface.
 * Malformed input is handled gracefully: parsing stops at the first broken
 * descriptor and whatever was found so far is returned.
 */
std::vector<VideoControlTopology> parseVideoControlInterfaces(const uint8_t *data, size_t size);

} // namespace obsbot
