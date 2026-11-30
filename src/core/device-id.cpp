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

#include "device-id.hpp"

#include <cstdio>
#include <cstdlib>

namespace obsbot {

namespace {

void replaceAll(std::string &s, const std::string &from, const std::string &to)
{
	size_t pos = 0;
	while ((pos = s.find(from, pos)) != std::string::npos) {
		s.replace(pos, from.size(), to);
		pos += to.size();
	}
}

bool parseHex(const std::string &s, uint32_t &out)
{
	if (s.empty() || s.size() > 8)
		return false;
	uint32_t v = 0;
	for (char c : s) {
		v <<= 4;
		if (c >= '0' && c <= '9')
			v |= static_cast<uint32_t>(c - '0');
		else if (c >= 'a' && c <= 'f')
			v |= static_cast<uint32_t>(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F')
			v |= static_cast<uint32_t>(c - 'A' + 10);
		else
			return false;
	}
	out = v;
	return true;
}

} // namespace

std::string asciiLower(std::string s)
{
	for (char &c : s) {
		if (c >= 'A' && c <= 'Z')
			c = static_cast<char>(c - 'A' + 'a');
	}
	return s;
}

bool decodeDshowDeviceId(const std::string &encoded, std::string &name, std::string &path)
{
	const size_t colon = encoded.find(':');
	if (colon == std::string::npos)
		return false;

	name = encoded.substr(0, colon);
	path = encoded.substr(colon + 1);

	/* Same order as obs-studio's decode_dstr() */
	for (std::string *part : {&name, &path}) {
		replaceAll(*part, "#3A", ":");
		replaceAll(*part, "#22", "#");
	}
	return true;
}

bool parseVidPidFromPath(const std::string &path, uint16_t &vendorId, uint16_t &productId)
{
	const std::string lower = asciiLower(path);
	const size_t vid = lower.find("vid_");
	const size_t pid = lower.find("pid_");
	if (vid == std::string::npos || pid == std::string::npos)
		return false;
	if (vid + 8 > lower.size() || pid + 8 > lower.size())
		return false;

	uint32_t v = 0, p = 0;
	if (!parseHex(lower.substr(vid + 4, 4), v) || !parseHex(lower.substr(pid + 4, 4), p))
		return false;
	vendorId = static_cast<uint16_t>(v);
	productId = static_cast<uint16_t>(p);
	return true;
}

bool parseMacUniqueId(const std::string &uniqueId, uint32_t &locationId, uint16_t &vendorId, uint16_t &productId)
{
	if (uniqueId.size() < 2 + 9 || (uniqueId[0] != '0') || (uniqueId[1] != 'x' && uniqueId[1] != 'X'))
		return false;
	const std::string hex = uniqueId.substr(2);
	if (hex.size() > 16)
		return false;

	uint32_t vidPid = 0, location = 0;
	const std::string locationPart = hex.substr(0, hex.size() - 8);
	if (!parseHex(hex.substr(hex.size() - 8), vidPid) || !parseHex(locationPart, location))
		return false;

	locationId = location;
	vendorId = static_cast<uint16_t>(vidPid >> 16);
	productId = static_cast<uint16_t>(vidPid & 0xFFFF);
	return true;
}

std::string formatMacUniqueId(uint32_t locationId, uint16_t vendorId, uint16_t productId)
{
	char buf[32];
	snprintf(buf, sizeof(buf), "0x%08x%04x%04x", locationId, vendorId, productId);
	return buf;
}

} // namespace obsbot
