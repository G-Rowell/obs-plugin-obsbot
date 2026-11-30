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
 * Owns one CameraController per connected camera, notices cameras being
 * plugged in and out, and persists per-camera settings and presets in the
 * plugin's config directory (keyed by the camera's USB port / serial, so two
 * identical cameras keep separate settings).
 */

#include "../core/camera-controller.hpp"

#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace obsbot {

class CameraManager {
public:
	static CameraManager &instance();

	void start(const std::string &configFile);
	void stop();

	/* Cameras seen during this session, in the order they were first found. */
	std::vector<std::shared_ptr<CameraController>> cameras() const;
	std::shared_ptr<CameraController> find(const std::string &key) const;

	/* Increases whenever cameras are added or removed. */
	uint64_t listVersion() const { return listVersion_.load(); }

	void requestRefresh();
	void stopAllMotion();

	bool showAllCameras() const;
	void setShowAllCameras(bool show);

	std::string selectedCamera() const;
	void setSelectedCamera(const std::string &key);

	void markDirty() { dirty_ = true; }
	void saveNow();

	~CameraManager();
	CameraManager(const CameraManager &) = delete;
	CameraManager &operator=(const CameraManager &) = delete;

private:
	CameraManager() = default;
	void threadMain();
	void refreshNow();
	void load();
	CameraSettings savedSettingsFor(const std::string &key) const;

	mutable std::mutex mutex_;
	std::condition_variable cv_;
	std::thread thread_;
	bool running_ = false;
	bool refreshRequested_ = false;

	std::string configFile_;
	std::vector<std::shared_ptr<CameraController>> cameras_;
	std::map<std::string, CameraSettings> savedSettings_;
	bool showAll_ = false;
	std::string selected_;

	std::atomic<bool> dirty_{false};
	std::atomic<uint64_t> listVersion_{1};
};

} // namespace obsbot
