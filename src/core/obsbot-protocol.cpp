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

#include "obsbot-protocol.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace obsbot {

namespace {

/*
 * Product IDs as reported by the community (the vendor ID is 0x3564 on
 * current firmware, 0x6E30 on some older units). Treat as best known data:
 * the protocol family is double checked against the extension units the
 * camera actually exposes before anything is sent.
 */
const ModelInfo kModels[] = {
	{0xFEF0, "OBSBOT Tiny", ProtocolFamily::Legacy, true},
	{0xFEF2, "OBSBOT Meet", ProtocolFamily::None, false},
	{0xFEF3, "OBSBOT Meet 4K", ProtocolFamily::None, false},
	{0xFEF4, "OBSBOT Tiny 4K", ProtocolFamily::Legacy, true},
	{0xFEF8, "OBSBOT Tiny 2", ProtocolFamily::Modern, true},
	{0xFEF9, "OBSBOT Tiny 2 Lite", ProtocolFamily::Modern, true},
	{0xFEFB, "OBSBOT Meet 2", ProtocolFamily::Modern, false},
	{0xFEFE, "OBSBOT Meet SE", ProtocolFamily::Modern, false},
	{0xFEFF, "OBSBOT Tiny SE", ProtocolFamily::Modern, true},
	{0xFF02, "OBSBOT Tiny 3", ProtocolFamily::Modern, true},
	{0xFF04, "OBSBOT Tiny 3 Lite", ProtocolFamily::Modern, true},
};

std::string toLower(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
	return s;
}

} // namespace

bool isObsbotVendor(uint16_t vendorId)
{
	return vendorId == kVendorRemo || vendorId == kVendorRemoLegacy;
}

bool looksLikeObsbot(uint16_t vendorId, const std::string &deviceName)
{
	return isObsbotVendor(vendorId) || toLower(deviceName).find("obsbot") != std::string::npos;
}

const ModelInfo *findModel(uint16_t vendorId, uint16_t productId)
{
	if (!isObsbotVendor(vendorId))
		return nullptr;
	for (const auto &model : kModels) {
		if (model.productId == productId)
			return &model;
	}
	return nullptr;
}

std::string modelDisplayName(uint16_t vendorId, uint16_t productId, const std::string &deviceName)
{
	if (const ModelInfo *model = findModel(vendorId, productId))
		return model->name;
	if (!deviceName.empty())
		return deviceName;
	char buf[32];
	snprintf(buf, sizeof(buf), "USB camera %04x:%04x", vendorId, productId);
	return buf;
}

ProtocolFamily resolveProtocol(ProtocolSetting setting, uint16_t vendorId, uint16_t productId, bool hasLegacyXu,
			       bool hasModernXu)
{
	switch (setting) {
	case ProtocolSetting::Off:
		return ProtocolFamily::None;
	case ProtocolSetting::Legacy:
		return hasLegacyXu ? ProtocolFamily::Legacy : ProtocolFamily::None;
	case ProtocolSetting::Modern:
		return hasModernXu ? ProtocolFamily::Modern : ProtocolFamily::None;
	case ProtocolSetting::Auto:
		break;
	}

	if (!isObsbotVendor(vendorId))
		return ProtocolFamily::None;

	const ModelInfo *model = findModel(vendorId, productId);
	if (model) {
		switch (model->family) {
		case ProtocolFamily::Legacy:
			if (hasLegacyXu)
				return ProtocolFamily::Legacy;
			/* Newer firmware for an older model may only expose the modern unit. */
			return hasModernXu ? ProtocolFamily::Modern : ProtocolFamily::None;
		case ProtocolFamily::Modern:
			return hasModernXu ? ProtocolFamily::Modern : ProtocolFamily::None;
		case ProtocolFamily::None:
			return ProtocolFamily::None;
		}
	}

	/*
	 * Unknown OBSBOT product: the legacy extension unit only appears on the
	 * Tiny generation, so it is a good indicator. Anything else stays on
	 * standard UVC controls unless the user opts in.
	 */
	return hasLegacyXu ? ProtocolFamily::Legacy : ProtocolFamily::None;
}

const char *protocolFamilyName(ProtocolFamily family)
{
	switch (family) {
	case ProtocolFamily::Legacy:
		return "legacy (Tiny / Tiny 4K)";
	case ProtocolFamily::Modern:
		return "modern (Tiny 2 / Tiny SE)";
	case ProtocolFamily::None:
		break;
	}
	return "none (standard UVC only)";
}

namespace vendor {

const Guid kLegacyXu = *Guid::fromString("A29E7641-DE04-47E3-8B2B-F4341AFF003B");
const Guid kModernXu = *Guid::fromString("9A1E7291-6843-4683-6D92-39BC7906EE49");

std::vector<uint8_t> legacyTrackingPayload(bool enable, size_t size)
{
	std::vector<uint8_t> payload(std::max<size_t>(size, 1), 0);
	payload[0] = enable ? 0x01 : 0x00;
	return payload;
}

int legacyTrackingFromStatus(const std::vector<uint8_t> &status)
{
	if (status.empty())
		return -1;
	if (status[0] == 0x00)
		return 0;
	if (status[0] == 0x01)
		return 1;
	return -1;
}

std::vector<uint8_t> modernSettingPayload(uint8_t id, std::initializer_list<uint8_t> value, size_t size)
{
	std::vector<uint8_t> payload(std::max<size_t>(size, 2 + value.size()), 0);
	payload[0] = id;
	payload[1] = static_cast<uint8_t>(value.size());
	std::copy(value.begin(), value.end(), payload.begin() + 2);
	return payload;
}

std::vector<uint8_t> modernTrackingPayload(bool enable, size_t size)
{
	return modernSettingPayload(kSettingAiMode, {static_cast<uint8_t>(enable ? 0x02 : 0x00), 0x00}, size);
}

std::vector<uint8_t> modernHdrPayload(bool enable, size_t size)
{
	return modernSettingPayload(kSettingHdr, {static_cast<uint8_t>(enable ? 1 : 0)}, size);
}

std::vector<uint8_t> modernFaceAePayload(bool enable, size_t size)
{
	return modernSettingPayload(kSettingFaceAe, {static_cast<uint8_t>(enable ? 1 : 0)}, size);
}

uint16_t crc16Usb(const uint8_t *data, size_t size)
{
	uint16_t crc = 0xFFFF;
	for (size_t i = 0; i < size; i++) {
		crc ^= data[i];
		for (int bit = 0; bit < 8; bit++)
			crc = (crc & 1) ? static_cast<uint16_t>((crc >> 1) ^ 0xA001) : static_cast<uint16_t>(crc >> 1);
	}
	return static_cast<uint16_t>(crc ^ 0xFFFF);
}

std::vector<uint8_t> modernFrame(uint16_t sequence, uint8_t receiver, uint16_t command,
				 const std::vector<uint8_t> &payload, uint8_t flags, size_t size)
{
	const size_t needed = 16 + payload.size();
	std::vector<uint8_t> frame(std::max(size, needed), 0);

	frame[0] = kFrameMagic;
	frame[1] = flags;
	writeLE(&frame[2], 2, sequence);
	writeLE(&frame[4], 2, 12);
	frame[8] = kSenderHost;
	frame[9] = receiver;
	writeLE(&frame[10], 2, command);
	writeLE(&frame[12], 2, static_cast<uint32_t>(payload.size()));
	std::copy(payload.begin(), payload.end(), frame.begin() + 16);

	/* Payload CRC covers the nested segment (length, crc, payload) with the crc zeroed. */
	writeLE(&frame[14], 2, crc16Usb(&frame[12], 4 + payload.size()));
	/* Header CRC covers the first 12 bytes with the crc zeroed. */
	writeLE(&frame[6], 2, crc16Usb(&frame[0], 12));
	return frame;
}

std::vector<uint8_t> modernSleepFrame(uint16_t sequence, bool sleep, size_t size)
{
	std::vector<uint8_t> payload(4, 0);
	writeLE(payload.data(), 4, sleep ? 1u : 0u);
	return modernFrame(sequence, kReceiverCamera, kCommandSleep, payload, kFrameFlagsCommand, size);
}

std::string hexDump(const uint8_t *data, size_t size)
{
	std::string out;
	out.reserve(size * 3);
	char buf[4];
	for (size_t i = 0; i < size; i++) {
		snprintf(buf, sizeof(buf), i + 1 < size ? "%02x " : "%02x", data[i]);
		out += buf;
	}
	return out;
}

} // namespace vendor

} // namespace obsbot
