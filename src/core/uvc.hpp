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
 * USB Video Class (UVC 1.1/1.5) constants and the control model shared by
 * every platform backend.
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace obsbot {

namespace uvc {

/* Class-specific request codes (UVC 1.5, table A-8) */
constexpr uint8_t SET_CUR = 0x01;
constexpr uint8_t GET_CUR = 0x81;
constexpr uint8_t GET_MIN = 0x82;
constexpr uint8_t GET_MAX = 0x83;
constexpr uint8_t GET_RES = 0x84;
constexpr uint8_t GET_LEN = 0x85;
constexpr uint8_t GET_INFO = 0x86;
constexpr uint8_t GET_DEF = 0x87;

/* Camera terminal control selectors (table A-12) */
constexpr uint8_t CT_AE_MODE = 0x02;
constexpr uint8_t CT_EXPOSURE_TIME_ABSOLUTE = 0x04;
constexpr uint8_t CT_FOCUS_ABSOLUTE = 0x06;
constexpr uint8_t CT_FOCUS_AUTO = 0x08;
constexpr uint8_t CT_ZOOM_ABSOLUTE = 0x0B;
constexpr uint8_t CT_ZOOM_RELATIVE = 0x0C;
constexpr uint8_t CT_PANTILT_ABSOLUTE = 0x0D;
constexpr uint8_t CT_PANTILT_RELATIVE = 0x0E;

/* Processing unit control selectors (table A-13) */
constexpr uint8_t PU_BACKLIGHT_COMPENSATION = 0x01;
constexpr uint8_t PU_BRIGHTNESS = 0x02;
constexpr uint8_t PU_CONTRAST = 0x03;
constexpr uint8_t PU_GAIN = 0x04;
constexpr uint8_t PU_POWER_LINE_FREQUENCY = 0x05;
constexpr uint8_t PU_HUE = 0x06;
constexpr uint8_t PU_SATURATION = 0x07;
constexpr uint8_t PU_SHARPNESS = 0x08;
constexpr uint8_t PU_WHITE_BALANCE_TEMPERATURE = 0x0A;
constexpr uint8_t PU_WHITE_BALANCE_TEMPERATURE_AUTO = 0x0B;

/* Descriptor constants */
constexpr uint8_t DT_DEVICE = 0x01;
constexpr uint8_t DT_CONFIGURATION = 0x02;
constexpr uint8_t DT_INTERFACE = 0x04;
constexpr uint8_t DT_CS_INTERFACE = 0x24;
constexpr uint8_t CC_VIDEO = 0x0E;
constexpr uint8_t SC_VIDEOCONTROL = 0x01;
constexpr uint8_t VC_INPUT_TERMINAL = 0x02;
constexpr uint8_t VC_PROCESSING_UNIT = 0x05;
constexpr uint8_t VC_EXTENSION_UNIT = 0x06;
constexpr uint16_t ITT_CAMERA = 0x0201;

/* Pan/tilt absolute values are expressed in arc seconds by the UVC spec. */
constexpr int32_t ARCSEC_PER_DEGREE = 3600;

} // namespace uvc

/*
 * A GUID stored exactly as it appears on the wire in a UVC extension unit
 * descriptor (the first three fields little-endian). This is also the memory
 * layout of a Windows GUID structure on little-endian machines and the byte
 * order the Linux uvcvideo driver uses.
 */
struct Guid {
	std::array<uint8_t, 16> bytes{};

	static std::optional<Guid> fromString(const std::string &text);
	static Guid fromBytes(const uint8_t *data);
	std::string toString() const;

	bool operator==(const Guid &other) const { return bytes == other.bytes; }
	bool operator!=(const Guid &other) const { return bytes != other.bytes; }
};

/* Standard (non vendor specific) controls the plugin knows how to drive. */
enum class Control : int {
	Pan = 0,
	Tilt,
	Zoom,
	Focus,
	AutoFocus,
	WhiteBalance,
	AutoWhiteBalance,
	Brightness,
	Contrast,
	Saturation,
	Sharpness,
	Hue,
	Gain,
	BacklightCompensation,
	PowerLineFrequency,
	Count
};

constexpr size_t kControlCount = static_cast<size_t>(Control::Count);

enum class UvcEntity : uint8_t { CameraTerminal, ProcessingUnit };

/* How a control maps onto raw UVC requests (used by the macOS backend). */
struct UvcControlDef {
	Control control;
	UvcEntity entity;
	uint8_t selector;
	uint8_t size;   /* total size of the UVC control payload */
	uint8_t offset; /* byte offset of this value inside the payload */
	uint8_t width;  /* width of this value in bytes */
	bool isSigned;
	bool isBoolean;
};

const UvcControlDef &uvcControlDef(Control control);
const char *controlKey(Control control);

struct ControlRange {
	bool supported = false;
	int32_t min = 0;
	int32_t max = 0;
	int32_t step = 1;
	int32_t def = 0;

	int32_t clamp(int32_t value) const
	{
		if (value < min)
			return min;
		if (value > max)
			return max;
		return value;
	}
};

/* Relative (speed based) pan/tilt support reported by a backend. */
struct RelativeCaps {
	bool panTilt = false;
	int32_t panMaxSpeed = 0;
	int32_t tiltMaxSpeed = 0;
};

/* Little-endian helpers for raw control payloads. */
inline uint32_t readLE(const uint8_t *p, size_t width)
{
	uint32_t v = 0;
	for (size_t i = 0; i < width; i++)
		v |= static_cast<uint32_t>(p[i]) << (8 * i);
	return v;
}

inline void writeLE(uint8_t *p, size_t width, uint32_t v)
{
	for (size_t i = 0; i < width; i++)
		p[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
}

/* Sign-extend a little-endian value of the given width. */
inline int32_t readSignedLE(const uint8_t *p, size_t width)
{
	uint32_t v = readLE(p, width);
	if (width < 4) {
		uint32_t signBit = 1u << (8 * width - 1);
		if (v & signBit)
			v |= ~((signBit << 1) - 1);
	}
	return static_cast<int32_t>(v);
}

} // namespace obsbot
