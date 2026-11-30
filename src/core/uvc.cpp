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

#include "uvc.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace obsbot {

namespace {

int hexValue(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* Table indexed by Control. Sizes follow UVC 1.5 sections 4.2.2.1 and 4.2.2.3 */
const UvcControlDef kControlDefs[kControlCount] = {
	{Control::Pan, UvcEntity::CameraTerminal, uvc::CT_PANTILT_ABSOLUTE, 8, 0, 4, true, false},
	{Control::Tilt, UvcEntity::CameraTerminal, uvc::CT_PANTILT_ABSOLUTE, 8, 4, 4, true, false},
	{Control::Zoom, UvcEntity::CameraTerminal, uvc::CT_ZOOM_ABSOLUTE, 2, 0, 2, false, false},
	{Control::Focus, UvcEntity::CameraTerminal, uvc::CT_FOCUS_ABSOLUTE, 2, 0, 2, false, false},
	{Control::AutoFocus, UvcEntity::CameraTerminal, uvc::CT_FOCUS_AUTO, 1, 0, 1, false, true},
	{Control::WhiteBalance, UvcEntity::ProcessingUnit, uvc::PU_WHITE_BALANCE_TEMPERATURE, 2, 0, 2, false, false},
	{Control::AutoWhiteBalance, UvcEntity::ProcessingUnit, uvc::PU_WHITE_BALANCE_TEMPERATURE_AUTO, 1, 0, 1, false,
	 true},
	{Control::Brightness, UvcEntity::ProcessingUnit, uvc::PU_BRIGHTNESS, 2, 0, 2, true, false},
	{Control::Contrast, UvcEntity::ProcessingUnit, uvc::PU_CONTRAST, 2, 0, 2, false, false},
	{Control::Saturation, UvcEntity::ProcessingUnit, uvc::PU_SATURATION, 2, 0, 2, false, false},
	{Control::Sharpness, UvcEntity::ProcessingUnit, uvc::PU_SHARPNESS, 2, 0, 2, false, false},
	{Control::Hue, UvcEntity::ProcessingUnit, uvc::PU_HUE, 2, 0, 2, true, false},
	{Control::Gain, UvcEntity::ProcessingUnit, uvc::PU_GAIN, 2, 0, 2, false, false},
	{Control::BacklightCompensation, UvcEntity::ProcessingUnit, uvc::PU_BACKLIGHT_COMPENSATION, 2, 0, 2, false,
	 false},
	{Control::PowerLineFrequency, UvcEntity::ProcessingUnit, uvc::PU_POWER_LINE_FREQUENCY, 1, 0, 1, false, false},
};

const char *const kControlKeys[kControlCount] = {
	"pan",
	"tilt",
	"zoom",
	"focus",
	"auto_focus",
	"white_balance",
	"auto_white_balance",
	"brightness",
	"contrast",
	"saturation",
	"sharpness",
	"hue",
	"gain",
	"backlight_compensation",
	"power_line_frequency",
};

} // namespace

std::optional<Guid> Guid::fromString(const std::string &text)
{
	/* Accept "{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}" with or without braces. */
	std::string hex;
	for (char c : text) {
		if (c == '{' || c == '}' || c == '-')
			continue;
		if (hexValue(c) < 0)
			return std::nullopt;
		hex.push_back(c);
	}
	if (hex.size() != 32)
		return std::nullopt;

	uint8_t canonical[16];
	for (size_t i = 0; i < 16; i++)
		canonical[i] = static_cast<uint8_t>(hexValue(hex[2 * i]) << 4 | hexValue(hex[2 * i + 1]));

	/* Canonical text is big-endian for the first three fields; the wire format is little-endian. */
	Guid g;
	const size_t order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
	for (size_t i = 0; i < 16; i++)
		g.bytes[i] = canonical[order[i]];
	return g;
}

Guid Guid::fromBytes(const uint8_t *data)
{
	Guid g;
	std::memcpy(g.bytes.data(), data, 16);
	return g;
}

std::string Guid::toString() const
{
	const auto &b = bytes;
	char buf[40];
	snprintf(buf, sizeof(buf), "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", b[3], b[2],
		 b[1], b[0], b[5], b[4], b[7], b[6], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
	return buf;
}

const UvcControlDef &uvcControlDef(Control control)
{
	return kControlDefs[static_cast<size_t>(control)];
}

const char *controlKey(Control control)
{
	return kControlKeys[static_cast<size_t>(control)];
}

} // namespace obsbot
