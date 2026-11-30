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
 * OBSBOT specific knowledge: USB IDs, model names and the vendor commands
 * sent through the cameras' UVC extension units.
 *
 * OBSBOT does not publish this protocol. Everything here comes from public
 * community reverse engineering (see docs/PROTOCOL.md) and is intentionally
 * limited to a small set of commands that were observed being sent by the
 * official OBSBOT applications. Nothing in this file probes or sweeps
 * unknown commands: doing so has been reported to crash cameras.
 */

#include "uvc.hpp"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace obsbot {

constexpr uint16_t kVendorRemoLegacy = 0x6E30; /* Remo Tech, older firmware */
constexpr uint16_t kVendorRemo = 0x3564;       /* Remo Tech */

/* The two generations of OBSBOT vendor protocol. */
enum class ProtocolFamily : int {
	None = 0,   /* no vendor features, standard UVC controls only */
	Legacy = 1, /* OBSBOT Tiny / Tiny 4K generation */
	Modern = 2, /* OBSBOT Tiny 2 / Tiny SE / Meet 2 generation */
};

/* What the user selected in the camera's advanced settings. */
enum class ProtocolSetting : int {
	Auto = 0,
	Off = 1,
	Legacy = 2,
	Modern = 3,
};

struct ModelInfo {
	uint16_t productId;
	const char *name;
	ProtocolFamily family;
	bool hasGimbal;
};

bool isObsbotVendor(uint16_t vendorId);
bool looksLikeObsbot(uint16_t vendorId, const std::string &deviceName);
const ModelInfo *findModel(uint16_t vendorId, uint16_t productId);

/* Human readable model name, falling back to the OS supplied device name. */
std::string modelDisplayName(uint16_t vendorId, uint16_t productId, const std::string &deviceName);

/*
 * Choose the vendor protocol for a device given the user's setting, the
 * model table and which extension units the device actually exposes.
 */
ProtocolFamily resolveProtocol(ProtocolSetting setting, uint16_t vendorId, uint16_t productId, bool hasLegacyXu,
			       bool hasModernXu);

const char *protocolFamilyName(ProtocolFamily family);

namespace vendor {

extern const Guid kLegacyXu; /* {A29E7641-DE04-47E3-8B2B-F4341AFF003B} */
extern const Guid kModernXu; /* {9A1E7291-6843-4683-6D92-39BC7906EE49} */

/* All OBSBOT extension unit controls observed so far are 60 bytes long. */
constexpr size_t kPayloadSize = 60;

/* ---- Legacy family (OBSBOT Tiny, Tiny 4K) ---------------------------- */

constexpr uint8_t kLegacyCommandSelector = 0x02; /* framed commands (not used) */
constexpr uint8_t kLegacyTrackingSelector = 0x03;
constexpr uint8_t kLegacyStatusSelector = 0x06;

/* SET_CUR on selector 3: byte 0 = 1 starts AI tracking, 0 stops it. */
std::vector<uint8_t> legacyTrackingPayload(bool enable, size_t size = kPayloadSize);

/* Best effort decoding of the selector 6 status block. Returns -1 if unknown. */
int legacyTrackingFromStatus(const std::vector<uint8_t> &status);

/* ---- Modern family (Tiny 2, Tiny 2 Lite, Tiny SE, Meet 2, Meet SE) --- */

constexpr uint8_t kModernCommandSelector = 0x02;  /* framed request/response channel */
constexpr uint8_t kModernSettingsSelector = 0x06; /* short [id, len, value...] settings / status */

constexpr uint8_t kSettingHdr = 0x01;
constexpr uint8_t kSettingFaceAe = 0x03;
constexpr uint8_t kSettingAiMode = 0x16;

/* Short setting written to selector 6: [id, len, value...] zero padded. */
std::vector<uint8_t> modernSettingPayload(uint8_t id, std::initializer_list<uint8_t> value, size_t size = kPayloadSize);

/* AI mode 2 is "human tracking" (normal framing); 0 switches tracking off. */
std::vector<uint8_t> modernTrackingPayload(bool enable, size_t size = kPayloadSize);
std::vector<uint8_t> modernHdrPayload(bool enable, size_t size = kPayloadSize);
std::vector<uint8_t> modernFaceAePayload(bool enable, size_t size = kPayloadSize);

/* CRC-16/USB (poly 0x8005 reflected, init 0xFFFF, xorout 0xFFFF). */
uint16_t crc16Usb(const uint8_t *data, size_t size);

constexpr uint8_t kFrameMagic = 0xAA;
constexpr uint8_t kFrameFlagsCommand = 0x25;
constexpr uint8_t kSenderHost = 0x0A;
constexpr uint8_t kReceiverCamera = 0x02;

/*
 * Framed command for selector 2 of the modern extension unit:
 *   0      magic 0xAA
 *   1      flags (0x25 = command with payload)
 *   2..3   sequence number (LE)
 *   4..5   header length 12 (LE)
 *   6..7   CRC-16/USB of bytes 0..11 with this field zeroed
 *   8      sender (0x0A host)
 *   9      receiver
 *   10..11 command (LE)
 *   12..13 payload length (LE)
 *   14..15 CRC-16/USB of bytes 12..(16+len) with this field zeroed
 *   16..   payload
 */
std::vector<uint8_t> modernFrame(uint16_t sequence, uint8_t receiver, uint16_t command,
				 const std::vector<uint8_t> &payload, uint8_t flags = kFrameFlagsCommand,
				 size_t size = kPayloadSize);

constexpr uint16_t kCommandSleep = 0xA0C2; /* receiver 0x02, u32 1 = sleep, 0 = wake */

std::vector<uint8_t> modernSleepFrame(uint16_t sequence, bool sleep, size_t size = kPayloadSize);

/* Hex dump helper used for diagnostics logging. */
std::string hexDump(const uint8_t *data, size_t size);

} // namespace vendor

} // namespace obsbot
