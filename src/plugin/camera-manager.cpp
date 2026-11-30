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

#include "camera-manager.hpp"
#include "../core/log.hpp"
#include "../core/simulated-device.hpp"

#include <obs-module.h>
#include <util/platform.h>

#include <algorithm>
#include <chrono>

namespace obsbot {

namespace {

constexpr auto kRefreshInterval = std::chrono::seconds(3);
constexpr int kConfigVersion = 1;

void writeSettings(obs_data_t *obj, const std::string &key, const CameraSettings &s)
{
	obs_data_set_string(obj, "key", key.c_str());
	obs_data_set_string(obj, "nickname", s.nickname.c_str());
	obs_data_set_int(obj, "speed", s.speed);
	obs_data_set_int(obj, "move_mode", static_cast<int>(s.moveMode));
	obs_data_set_int(obj, "protocol", static_cast<int>(s.protocol));
	obs_data_set_bool(obj, "pause_tracking_on_move", s.pauseTrackingOnMove);
	obs_data_set_bool(obj, "invert_pan", s.invertPan);
	obs_data_set_bool(obj, "invert_tilt", s.invertTilt);

	obs_data_array_t *presets = obs_data_array_create();
	for (int slot = 0; slot < kPresetCount; slot++) {
		const Preset &p = s.presets[static_cast<size_t>(slot)];
		if (!p.valid)
			continue;
		obs_data_t *item = obs_data_create();
		obs_data_set_int(item, "slot", slot);
		obs_data_set_string(item, "name", p.name.c_str());
		obs_data_set_int(item, "pan", p.pan);
		obs_data_set_int(item, "tilt", p.tilt);
		obs_data_set_int(item, "zoom", p.zoom);
		obs_data_set_bool(item, "has_zoom", p.hasZoom);
		obs_data_array_push_back(presets, item);
		obs_data_release(item);
	}
	obs_data_set_array(obj, "presets", presets);
	obs_data_array_release(presets);
}

CameraSettings readSettings(obs_data_t *obj)
{
	obs_data_set_default_int(obj, "speed", 50);
	obs_data_set_default_bool(obj, "pause_tracking_on_move", true);

	CameraSettings s;
	s.nickname = obs_data_get_string(obj, "nickname");
	s.speed = std::clamp(static_cast<int>(obs_data_get_int(obj, "speed")), kSpeedMin, kSpeedMax);
	const long long mode = obs_data_get_int(obj, "move_mode");
	s.moveMode = mode == static_cast<int>(MoveMode::Smooth) ? MoveMode::Smooth : MoveMode::Step;
	const long long protocol = obs_data_get_int(obj, "protocol");
	s.protocol = (protocol >= 0 && protocol <= static_cast<int>(ProtocolSetting::Modern))
			     ? static_cast<ProtocolSetting>(protocol)
			     : ProtocolSetting::Auto;
	s.pauseTrackingOnMove = obs_data_get_bool(obj, "pause_tracking_on_move");
	s.invertPan = obs_data_get_bool(obj, "invert_pan");
	s.invertTilt = obs_data_get_bool(obj, "invert_tilt");

	obs_data_array_t *presets = obs_data_get_array(obj, "presets");
	const size_t count = presets ? obs_data_array_count(presets) : 0;
	for (size_t i = 0; i < count; i++) {
		obs_data_t *item = obs_data_array_item(presets, i);
		const long long slot = obs_data_get_int(item, "slot");
		if (slot >= 0 && slot < kPresetCount) {
			Preset &p = s.presets[static_cast<size_t>(slot)];
			p.valid = true;
			p.name = obs_data_get_string(item, "name");
			p.pan = static_cast<int32_t>(obs_data_get_int(item, "pan"));
			p.tilt = static_cast<int32_t>(obs_data_get_int(item, "tilt"));
			p.zoom = static_cast<int32_t>(obs_data_get_int(item, "zoom"));
			p.hasZoom = obs_data_get_bool(item, "has_zoom");
		}
		obs_data_release(item);
	}
	obs_data_array_release(presets);
	return s;
}

} // namespace

CameraManager &CameraManager::instance()
{
	static CameraManager manager;
	return manager;
}

CameraManager::~CameraManager()
{
	stop();
}

void CameraManager::start(const std::string &configFile)
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (running_)
			return;
		configFile_ = configFile;
		running_ = true;
	}
	load();
	thread_ = std::thread(&CameraManager::threadMain, this);
}

void CameraManager::stop()
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (!running_)
			return;
		running_ = false;
	}
	cv_.notify_all();
	if (thread_.joinable())
		thread_.join();

	stopAllMotion();
	saveNow();

	std::vector<std::shared_ptr<CameraController>> cameras;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		cameras.swap(cameras_);
	}
	for (auto &camera : cameras)
		camera->shutdown();
	listVersion_++;
}

std::vector<std::shared_ptr<CameraController>> CameraManager::cameras() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return cameras_;
}

std::shared_ptr<CameraController> CameraManager::find(const std::string &key) const
{
	std::lock_guard<std::mutex> lock(mutex_);
	for (const auto &camera : cameras_) {
		if (camera->key() == key)
			return camera;
	}
	return nullptr;
}

void CameraManager::requestRefresh()
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		refreshRequested_ = true;
	}
	cv_.notify_all();
}

void CameraManager::stopAllMotion()
{
	for (const auto &camera : cameras()) {
		camera->stopMove();
		camera->stopZoom();
	}
}

bool CameraManager::showAllCameras() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return showAll_;
}

void CameraManager::setShowAllCameras(bool show)
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (showAll_ == show)
			return;
		showAll_ = show;
	}
	markDirty();
	requestRefresh();
}

std::string CameraManager::selectedCamera() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return selected_;
}

void CameraManager::setSelectedCamera(const std::string &key)
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (selected_ == key)
			return;
		selected_ = key;
	}
	markDirty();
}

CameraSettings CameraManager::savedSettingsFor(const std::string &key) const
{
	auto it = savedSettings_.find(key);
	return it != savedSettings_.end() ? it->second : CameraSettings{};
}

void CameraManager::threadMain()
{
	PlatformThreadScope platformScope;

	for (;;) {
		refreshNow();
		if (dirty_.exchange(false))
			saveNow();

		std::unique_lock<std::mutex> lock(mutex_);
		cv_.wait_for(lock, kRefreshInterval, [this] { return !running_ || refreshRequested_; });
		refreshRequested_ = false;
		if (!running_)
			break;
	}
}

void CameraManager::refreshNow()
{
	std::vector<DeviceInfo> devices = enumerateDevices();
	for (DeviceInfo &simulated : simulatedDevices(simulatedCameraCount()))
		devices.push_back(std::move(simulated));
	std::vector<std::shared_ptr<CameraController>> removed;
	std::vector<std::shared_ptr<CameraController>> added;

	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (!running_)
			return;

		std::vector<const DeviceInfo *> wanted;
		for (const auto &device : devices) {
			if (showAll_ || looksLikeObsbot(device.vendorId, device.name))
				wanted.push_back(&device);
		}

		/* Update existing cameras, drop non OBSBOT ones when "show all" was switched off. */
		for (auto it = cameras_.begin(); it != cameras_.end();) {
			const std::shared_ptr<CameraController> &camera = *it;
			const DeviceInfo info = camera->info();
			if (!showAll_ && !looksLikeObsbot(info.vendorId, info.name)) {
				savedSettings_[info.key] = camera->settings();
				removed.push_back(camera);
				it = cameras_.erase(it);
				continue;
			}
			const DeviceInfo *match = nullptr;
			for (const DeviceInfo *device : wanted) {
				if (device->key == info.key)
					match = device;
			}
			camera->updatePresence(match ? *match : info, match != nullptr);
			++it;
		}

		for (const DeviceInfo *device : wanted) {
			const bool known = std::any_of(cameras_.begin(), cameras_.end(), [&](const auto &camera) {
				return camera->key() == device->key;
			});
			if (known)
				continue;
			auto camera = std::make_shared<CameraController>(*device, savedSettingsFor(device->key),
									 openAnyDevice);
			camera->setSettingsChangedCallback([this] { markDirty(); });
			cameras_.push_back(camera);
			added.push_back(camera);
		}
	}

	for (auto &camera : added) {
		const DeviceInfo info = camera->info();
		obs_log(kLogInfo, "Found camera: %s (%04x:%04x) at %s", camera->displayName().c_str(), info.vendorId,
			info.productId, info.location.c_str());
		camera->start();
	}
	for (auto &camera : removed)
		camera->shutdown();
	if (!added.empty() || !removed.empty()) {
		listVersion_++;
		markDirty();
	}
}

void CameraManager::load()
{
	std::lock_guard<std::mutex> lock(mutex_);
	obs_data_t *root = obs_data_create_from_json_file_safe(configFile_.c_str(), "bak");
	if (!root)
		return;

	showAll_ = obs_data_get_bool(root, "show_all_cameras");
	selected_ = obs_data_get_string(root, "selected");

	obs_data_array_t *cameras = obs_data_get_array(root, "cameras");
	const size_t count = cameras ? obs_data_array_count(cameras) : 0;
	for (size_t i = 0; i < count; i++) {
		obs_data_t *item = obs_data_array_item(cameras, i);
		const std::string key = obs_data_get_string(item, "key");
		if (!key.empty())
			savedSettings_[key] = readSettings(item);
		obs_data_release(item);
	}
	obs_data_array_release(cameras);
	obs_data_release(root);
}

void CameraManager::saveNow()
{
	std::map<std::string, CameraSettings> settings;
	bool showAll;
	std::string selected, file;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		for (const auto &camera : cameras_)
			savedSettings_[camera->key()] = camera->settings();
		settings = savedSettings_;
		showAll = showAll_;
		selected = selected_;
		file = configFile_;
	}
	if (file.empty())
		return;

	obs_data_t *root = obs_data_create();
	obs_data_set_int(root, "version", kConfigVersion);
	obs_data_set_bool(root, "show_all_cameras", showAll);
	obs_data_set_string(root, "selected", selected.c_str());

	obs_data_array_t *cameras = obs_data_array_create();
	for (const auto &kv : settings) {
		obs_data_t *item = obs_data_create();
		writeSettings(item, kv.first, kv.second);
		obs_data_array_push_back(cameras, item);
		obs_data_release(item);
	}
	obs_data_set_array(root, "cameras", cameras);
	obs_data_array_release(cameras);

	const size_t slash = file.find_last_of("/\\");
	if (slash != std::string::npos)
		os_mkdirs(file.substr(0, slash).c_str());
	if (!obs_data_save_json_safe(root, file.c_str(), "tmp", "bak"))
		obs_log(kLogWarning, "failed to save camera settings to %s", file.c_str());
	obs_data_release(root);
}

} // namespace obsbot
