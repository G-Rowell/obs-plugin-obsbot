/*
OBSBOT Camera Control for OBS - unit tests
Copyright (C) 2026 G-Rowell

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/* Platform functions the core links against; tests inject mock devices instead. */

#include "../src/core/camera-device.hpp"

namespace obsbot {

std::vector<DeviceInfo> enumerateDevices()
{
	return {};
}

std::unique_ptr<CameraDevice> openDevice(const DeviceInfo &, std::string &error)
{
	error = "no devices in unit tests";
	return nullptr;
}

PlatformThreadScope::PlatformThreadScope() {}
PlatformThreadScope::~PlatformThreadScope() {}

} // namespace obsbot
