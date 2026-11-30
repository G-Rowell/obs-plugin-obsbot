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

#include "simulated-device.hpp"
#include "obsbot-protocol.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace obsbot {

namespace {

class SimulatedDevice final : public CameraDevice {
public:
	SimulatedDevice()
	{
		for (size_t i = 0; i < kControlCount; i++)
			values_[i] = range(static_cast<Control>(i)).def;
	}

	std::string backendName() const override { return "Simulated"; }
	bool disconnected() const override { return false; }

	ControlRange queryRange(Control control) override { return range(control); }

	bool getControl(Control control, int32_t &value) override
	{
		if (!range(control).supported)
			return false;
		value = values_[static_cast<size_t>(control)];
		return true;
	}

	bool setControl(Control control, int32_t value) override
	{
		const ControlRange r = range(control);
		if (!r.supported)
			return false;
		values_[static_cast<size_t>(control)] = r.clamp(value);
		return true;
	}

	bool setPanTilt(int32_t pan, int32_t tilt) override
	{
		return setControl(Control::Pan, pan) && setControl(Control::Tilt, tilt);
	}

	RelativeCaps relativeCaps() override
	{
		RelativeCaps caps;
		caps.panTilt = true;
		caps.panMaxSpeed = 160;
		caps.tiltMaxSpeed = 120;
		return caps;
	}

	bool setPanTiltSpeed(int32_t, int32_t) override { return true; }

	std::vector<ExtensionUnitInfo> extensionUnits() override
	{
		return {{vendor::kLegacyXu, 10, 7}, {vendor::kModernXu, 17, 7}};
	}

	bool xuQuery(const Guid &, uint8_t, uint8_t request, uint8_t *data, uint16_t size) override
	{
		if (request == uvc::GET_LEN && size >= 2) {
			writeLE(data, 2, static_cast<uint32_t>(vendor::kPayloadSize));
			return true;
		}
		if (request == uvc::GET_CUR) {
			std::memset(data, 0, size);
			return true;
		}
		return request == uvc::SET_CUR;
	}

private:
	static ControlRange range(Control control)
	{
		/* Ranges reported by a real OBSBOT Tiny 4K. */
		switch (control) {
		case Control::Pan:
			return {true, -468000, 468000, 3600, 0};
		case Control::Tilt:
			return {true, -324000, 324000, 3600, 0};
		case Control::Zoom:
			return {true, 0, 100, 1, 0};
		case Control::Focus:
			return {true, 0, 100, 1, 0};
		case Control::AutoFocus:
			return {true, 0, 1, 1, 1};
		case Control::WhiteBalance:
			return {true, 2800, 6500, 100, 5000};
		case Control::AutoWhiteBalance:
			return {true, 0, 1, 1, 1};
		case Control::Brightness:
		case Control::Contrast:
		case Control::Saturation:
		case Control::Sharpness:
		case Control::Hue:
			return {true, 0, 100, 1, 50};
		case Control::BacklightCompensation:
			return {true, 0, 18, 1, 9};
		case Control::PowerLineFrequency:
			return {true, 0, 2, 1, 1};
		case Control::Gain:
		case Control::Count:
			break;
		}
		return {};
	}

	std::array<int32_t, kControlCount> values_{};
};

} // namespace

int simulatedCameraCount()
{
	const char *env = getenv("OBSBOT_SIMULATE");
	if (!env || !*env)
		return 0;
	const int count = atoi(env);
	return count < 0 ? 0 : (count > 8 ? 8 : count);
}

std::vector<DeviceInfo> simulatedDevices(int count)
{
	std::vector<DeviceInfo> devices;
	for (int i = 0; i < count; i++) {
		DeviceInfo info;
		char buf[64];
		snprintf(buf, sizeof(buf), "%scamera-%d", kSimulatedKeyPrefix, i + 1);
		info.key = buf;
		info.path = buf;
		snprintf(buf, sizeof(buf), "simulated USB port %d", i + 1);
		info.location = buf;
		info.name = "OBSBOT Tiny 4K";
		info.vendorId = kVendorRemo;
		info.productId = 0xFEF4;
		devices.push_back(info);
	}
	return devices;
}

bool isSimulatedDevice(const DeviceInfo &info)
{
	return info.key.rfind(kSimulatedKeyPrefix, 0) == 0;
}

std::unique_ptr<CameraDevice> openSimulatedDevice(const DeviceInfo &)
{
	return std::make_unique<SimulatedDevice>();
}

std::unique_ptr<CameraDevice> openAnyDevice(const DeviceInfo &info, std::string &error)
{
	if (isSimulatedDevice(info))
		return openSimulatedDevice(info);
	return openDevice(info, error);
}

} // namespace obsbot
