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
 * Platform abstraction for one physical camera.
 *
 * A CameraDevice is only ever used from the worker thread of the
 * CameraController that owns it, so implementations do not need to be
 * thread safe (the Windows backend relies on this for COM).
 */

#include "uvc.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace obsbot {

struct DeviceInfo {
	/* Stable identity used to remember settings and presets (USB port based
	 * when the camera has no serial number, like OBS itself does). */
	std::string key;
	/* Friendly name reported by the operating system. */
	std::string name;
	/* Platform path used to open the device and to match OBS sources:
	 * Windows: DirectShow device path, Linux: /dev/videoN,
	 * macOS: AVFoundation style unique ID. */
	std::string path;
	/* Human readable physical location (USB port / bus info). */
	std::string location;
	std::string serial;
	uint16_t vendorId = 0;
	uint16_t productId = 0;
};

struct ExtensionUnitInfo {
	Guid guid;
	/* UVC unit ID on Linux/macOS, KS topology node ID on Windows. */
	uint32_t id = 0;
	/* Number of controls if known from the descriptor, 0 otherwise. */
	uint32_t numControls = 0;
};

class CameraDevice {
public:
	virtual ~CameraDevice() = default;

	virtual std::string backendName() const = 0;

	/* True once an I/O error indicated that the camera went away. */
	virtual bool disconnected() const = 0;

	virtual ControlRange queryRange(Control control) = 0;
	virtual bool getControl(Control control, int32_t &value) = 0;
	virtual bool setControl(Control control, int32_t value) = 0;

	/* Absolute pan and tilt in one request where the platform allows it. */
	virtual bool setPanTilt(int32_t pan, int32_t tilt) = 0;

	/* Speed based ("relative") pan/tilt. Positive pan = right, positive tilt = up,
	 * 0 stops. Only valid when relativeCaps().panTilt is true. */
	virtual RelativeCaps relativeCaps() = 0;
	virtual bool setPanTiltSpeed(int32_t panSpeed, int32_t tiltSpeed) = 0;

	/* UVC extension units exposed by the camera. */
	virtual std::vector<ExtensionUnitInfo> extensionUnits() = 0;

	/*
	 * Raw extension unit request. `request` is one of uvc::SET_CUR,
	 * uvc::GET_CUR or uvc::GET_LEN (GET_LEN writes a little-endian u16 into
	 * data). Other requests may be unsupported on some platforms.
	 */
	virtual bool xuQuery(const Guid &unit, uint8_t selector, uint8_t request, uint8_t *data, uint16_t size) = 0;
};

/* Enumerate the video capture devices currently connected. */
std::vector<DeviceInfo> enumerateDevices();

/* Open a device for control. Returns nullptr and sets `error` on failure. */
std::unique_ptr<CameraDevice> openDevice(const DeviceInfo &info, std::string &error);

/* Per-thread platform setup for threads that talk to devices (COM on Windows). */
class PlatformThreadScope {
public:
	PlatformThreadScope();
	~PlatformThreadScope();
	PlatformThreadScope(const PlatformThreadScope &) = delete;
	PlatformThreadScope &operator=(const PlatformThreadScope &) = delete;

private:
	[[maybe_unused]] bool initialized_ = false;
};

} // namespace obsbot
