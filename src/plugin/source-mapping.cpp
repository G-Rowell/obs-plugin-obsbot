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

#include "source-mapping.hpp"
#include "camera-manager.hpp"
#include "../core/device-id.hpp"

#include <cstring>

#if !defined(_WIN32) && !defined(__APPLE__)
#include <climits>
#include <cstdlib>
#endif

namespace obsbot {

namespace {

#if !defined(_WIN32) && !defined(__APPLE__)
/* sysfs directory of the USB device behind a /dev/videoN node. */
std::string usbDeviceDirForNode(const std::string &devicePath)
{
	char resolved[PATH_MAX];
	if (!realpath(devicePath.c_str(), resolved))
		return {};
	std::string node = resolved;
	const size_t slash = node.find_last_of('/');
	if (slash != std::string::npos)
		node = node.substr(slash + 1);

	const std::string link = "/sys/class/video4linux/" + node + "/device";
	if (!realpath(link.c_str(), resolved))
		return {};
	std::string interfaceDir = resolved;
	const size_t parent = interfaceDir.find_last_of('/');
	return parent == std::string::npos ? std::string() : interfaceDir.substr(0, parent);
}
#endif

} // namespace

std::string sourceDeviceReference(obs_source_t *source)
{
	if (!source)
		return {};
	const char *id = obs_source_get_unversioned_id(source);
	if (!id)
		return {};

	obs_data_t *settings = obs_source_get_settings(source);
	if (!settings)
		return {};

	std::string reference;
	if (strcmp(id, "dshow_input") == 0) {
		std::string name, path;
		if (decodeDshowDeviceId(obs_data_get_string(settings, "video_device_id"), name, path))
			reference = path;
	} else if (strcmp(id, "v4l2_input") == 0) {
		reference = obs_data_get_string(settings, "device_id");
	} else if (strcmp(id, "av_capture_input") == 0 || strcmp(id, "macos-avcapture") == 0 ||
		   strcmp(id, "macos-avcapture-fast") == 0) {
		reference = obs_data_get_string(settings, "device");
	}
	obs_data_release(settings);
	return reference;
}

bool deviceMatchesReference(const DeviceInfo &info, const std::string &reference)
{
	if (reference.empty() || info.path.empty())
		return false;
#if defined(_WIN32)
	return asciiLower(reference) == asciiLower(info.path);
#elif defined(__APPLE__)
	uint32_t locA = 0, locB = 0;
	uint16_t vidA = 0, vidB = 0, pidA = 0, pidB = 0;
	if (parseMacUniqueId(reference, locA, vidA, pidA) && parseMacUniqueId(info.path, locB, vidB, pidB))
		return locA == locB && vidA == vidB && pidA == pidB;
	return asciiLower(reference) == asciiLower(info.path);
#else
	if (reference == info.path)
		return true;
	const std::string a = usbDeviceDirForNode(reference);
	return !a.empty() && a == usbDeviceDirForNode(info.path);
#endif
}

std::shared_ptr<CameraController> controllerForSource(obs_source_t *source)
{
	const std::string reference = sourceDeviceReference(source);
	if (reference.empty())
		return nullptr;
	for (const auto &camera : CameraManager::instance().cameras()) {
		if (deviceMatchesReference(camera->info(), reference))
			return camera;
	}
	return nullptr;
}

std::vector<std::string> sourcesUsingCamera(const DeviceInfo &info)
{
	struct Context {
		const DeviceInfo *info;
		std::vector<std::string> names;
	} context{&info, {}};

	obs_enum_sources(
		[](void *param, obs_source_t *source) {
			auto *ctx = static_cast<Context *>(param);
			if (deviceMatchesReference(*ctx->info, sourceDeviceReference(source))) {
				const char *name = obs_source_get_name(source);
				if (name && *name)
					ctx->names.emplace_back(name);
			}
			return true;
		},
		&context);
	return context.names;
}

} // namespace obsbot
