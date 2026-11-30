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

#include "uvc-descriptors.hpp"

namespace obsbot {

const ExtensionUnitDesc *VideoControlTopology::findExtensionUnit(const Guid &guid) const
{
	for (const auto &xu : extensionUnits) {
		if (xu.guid == guid)
			return &xu;
	}
	return nullptr;
}

std::vector<VideoControlTopology> parseVideoControlInterfaces(const uint8_t *data, size_t size)
{
	std::vector<VideoControlTopology> result;
	if (!data)
		return result;

	VideoControlTopology *current = nullptr;
	size_t pos = 0;

	while (pos + 2 <= size) {
		const uint8_t length = data[pos];
		const uint8_t type = data[pos + 1];
		if (length < 2 || pos + length > size)
			break;

		const uint8_t *d = data + pos;

		if (type == uvc::DT_INTERFACE && length >= 9) {
			const uint8_t number = d[2];
			const uint8_t alternate = d[3];
			const uint8_t cls = d[5];
			const uint8_t subclass = d[6];

			if (cls == uvc::CC_VIDEO && subclass == uvc::SC_VIDEOCONTROL) {
				current = nullptr;
				for (auto &existing : result) {
					if (existing.interfaceNumber == number)
						current = &existing;
				}
				if (!current) {
					result.emplace_back();
					current = &result.back();
					current->interfaceNumber = number;
				}
				/* Only alternate setting 0 carries the class specific descriptors. */
				if (alternate != 0)
					current = nullptr;
			} else {
				current = nullptr;
			}
		} else if (type == uvc::DT_CONFIGURATION) {
			current = nullptr;
		} else if (type == uvc::DT_CS_INTERFACE && current && length >= 3) {
			const uint8_t subtype = d[2];

			if (subtype == uvc::VC_INPUT_TERMINAL && length >= 8) {
				const uint16_t terminalType = static_cast<uint16_t>(d[4] | (d[5] << 8));
				if (terminalType == uvc::ITT_CAMERA && current->cameraTerminalId == 0)
					current->cameraTerminalId = d[3];
			} else if (subtype == uvc::VC_PROCESSING_UNIT && length >= 8) {
				if (current->processingUnitId == 0)
					current->processingUnitId = d[3];
			} else if (subtype == uvc::VC_EXTENSION_UNIT && length >= 24) {
				ExtensionUnitDesc xu;
				xu.unitId = d[3];
				xu.guid = Guid::fromBytes(d + 4);
				xu.numControls = d[20];

				const size_t numInputPins = d[21];
				const size_t controlSizeOffset = 22 + numInputPins;
				if (controlSizeOffset < length) {
					const size_t controlSize = d[controlSizeOffset];
					const size_t bitmapOffset = controlSizeOffset + 1;
					for (size_t i = 0; i < controlSize && i < 4 && bitmapOffset + i < length; i++)
						xu.controlsBitmap |= static_cast<uint32_t>(d[bitmapOffset + i])
								     << (8 * i);
				}
				current->extensionUnits.push_back(xu);
			}
		}

		pos += length;
	}

	return result;
}

} // namespace obsbot
