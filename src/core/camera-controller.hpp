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
 * One CameraController per physical camera. All device I/O happens on the
 * controller's own worker thread; every public method is thread safe and
 * non-blocking, so it can be called from the UI thread, the OBS hotkey
 * thread or anywhere else.
 */

#include "camera-device.hpp"
#include "obsbot-protocol.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace obsbot {

constexpr int kPresetCount = 10;
constexpr int kSpeedMin = 1;
constexpr int kSpeedMax = 100;

enum class MoveMode : int {
	Step = 0,   /* absolute position steps: works on every PTZ camera */
	Smooth = 1, /* UVC relative (speed) pan/tilt when the camera supports it */
};

struct Preset {
	bool valid = false;
	std::string name;
	int32_t pan = 0;
	int32_t tilt = 0;
	int32_t zoom = 0;
	bool hasZoom = false;
};

struct CameraSettings {
	std::string nickname;
	int speed = 50;
	MoveMode moveMode = MoveMode::Step;
	ProtocolSetting protocol = ProtocolSetting::Auto;
	bool pauseTrackingOnMove = true;
	bool invertPan = false;
	bool invertTilt = false;
	std::array<Preset, kPresetCount> presets{};
};

struct CameraState {
	bool present = false;   /* currently connected to the computer */
	bool connected = false; /* opened for control */
	std::string error;
	std::string backend;

	std::array<ControlRange, kControlCount> ranges{};
	std::array<int32_t, kControlCount> values{};
	std::array<bool, kControlCount> known{};

	RelativeCaps relative;
	MoveMode activeMoveMode = MoveMode::Step;
	int32_t unitsPerDegree = uvc::ARCSEC_PER_DEGREE;

	bool hasLegacyXu = false;
	bool hasModernXu = false;
	ProtocolFamily protocol = ProtocolFamily::None;
	bool trackingAvailable = false;
	bool hdrAvailable = false;
	bool faceAeAvailable = false;
	bool sleepAvailable = false;

	int tracking = -1; /* -1 unknown, 0 off, 1 on */
	int hdr = -1;
	int faceAe = -1;
	int asleep = -1;
	bool privacy = false;
	bool moving = false;

	bool supports(Control c) const { return ranges[static_cast<size_t>(c)].supported; }
	const ControlRange &range(Control c) const { return ranges[static_cast<size_t>(c)]; }
	int32_t value(Control c) const { return values[static_cast<size_t>(c)]; }
	bool hasPanTilt() const { return supports(Control::Pan) && supports(Control::Tilt); }
};

/* Maps a 1..100 speed setting onto a 0..1 factor with finer control at low speeds. */
double speedFactor(int speed);

class CameraController {
public:
	using DeviceFactory = std::function<std::unique_ptr<CameraDevice>(const DeviceInfo &, std::string &)>;

	CameraController(DeviceInfo info, CameraSettings settings, DeviceFactory factory = openDevice);
	~CameraController();

	CameraController(const CameraController &) = delete;
	CameraController &operator=(const CameraController &) = delete;

	void start();
	void shutdown();

	/* Identity */
	std::string key() const;
	DeviceInfo info() const;
	std::string modelName() const;
	/* "Nickname" if set, otherwise the model name. */
	std::string displayName() const;
	void updatePresence(const DeviceInfo &info, bool present);

	/* Pan / tilt / zoom. Directions are -1..1 (positive = right / up). */
	void startMove(float pan, float tilt);
	void stopMove();
	void nudge(float pan, float tilt, double degrees);
	void startZoom(int direction);
	void stopZoom();
	void nudgeZoom(int direction, double fraction = 0.1);
	void setZoom(int32_t value);
	void setPanTilt(int32_t pan, int32_t tilt);
	void home();

	/* Standard image controls */
	void setControl(Control control, int32_t value);

	/* OBSBOT vendor features */
	void setTracking(bool enable);
	void toggleTracking();
	void setHdr(bool enable);
	void setFaceAe(bool enable);
	void setSleep(bool sleep);
	void setPrivacy(bool enable);
	void togglePrivacy();

	/* Presets (stored by the plugin, recalled with absolute positioning) */
	void recallPreset(int slot);
	void savePreset(int slot, const std::string &name = {});
	void clearPreset(int slot);
	void renamePreset(int slot, const std::string &name);

	void refresh();
	void logDiagnostics();

	CameraSettings settings() const;
	void setSpeed(int speed);
	void setNickname(const std::string &nickname);
	void setMoveMode(MoveMode mode);
	void setProtocolSetting(ProtocolSetting setting);
	void setPauseTrackingOnMove(bool enable);
	void setInvert(bool pan, bool tilt);

	CameraState state() const;
	/* Increases whenever state() or settings() changes. */
	uint64_t version() const { return version_.load(); }

	/* Called (from any thread) when settings or presets changed and should be saved. */
	void setSettingsChangedCallback(std::function<void()> callback);

private:
	using Clock = std::chrono::steady_clock;
	using Task = std::function<void()>;

	struct MoveRequest {
		bool active = false;
		float pan = 0.0f;
		float tilt = 0.0f;
		int zoom = 0;
	};

	void post(Task task);
	void wake();
	void threadMain();
	void openDeviceNow();
	void closeDeviceNow(const std::string &reason);
	void checkDisconnected();
	bool stopping();
	void reresolveProtocol();
	void applyPendingControls();
	void runMotion(const MoveRequest &request);
	void endPanTiltMotion();
	bool readPanTilt(int32_t &pan, int32_t &tilt);
	void writePanTilt(int32_t pan, int32_t tilt);
	void writeZoom(int32_t zoom);
	void writeControl(Control control, int32_t value);
	void pauseTrackingIfNeeded();
	bool sendTracking(bool enable);
	bool xuSet(const Guid &unit, uint8_t selector, const std::vector<uint8_t> &payload);
	bool xuGetCur(const Guid &unit, uint8_t selector, std::vector<uint8_t> &out);
	uint16_t xuLength(const Guid &unit, uint8_t selector);
	void bump();
	void notifySettingsChanged();

	template<typename F> void updateState(F &&fn)
	{
		{
			std::lock_guard<std::mutex> lock(stateMutex_);
			fn(state_);
		}
		bump();
	}

	template<typename F> void updateSettings(F &&fn)
	{
		{
			std::lock_guard<std::mutex> lock(stateMutex_);
			fn(settings_);
		}
		bump();
		notifySettingsChanged();
	}

	DeviceFactory factory_;

	/* Guarded by stateMutex_ */
	mutable std::mutex stateMutex_;
	DeviceInfo info_;
	CameraSettings settings_;
	CameraState state_;
	std::function<void()> settingsChanged_;

	/* Guarded by queueMutex_ */
	std::mutex queueMutex_;
	std::condition_variable queueCv_;
	std::deque<Task> tasks_;
	std::map<Control, int32_t> pendingControls_;
	MoveRequest moveRequest_;
	bool stopping_ = false;
	bool wakeFlag_ = false;
	bool presenceChanged_ = false;

	std::atomic<uint64_t> version_{1};
	std::thread thread_;

	/* Worker thread only */
	std::unique_ptr<CameraDevice> device_;
	std::string openedPath_;
	bool trackingPauseFailed_ = false;
	Clock::time_point nextOpenAttempt_{};
	std::map<std::pair<int, uint8_t>, uint16_t> xuLengths_;
	uint16_t frameSequence_ = 1;

	struct Motion {
		bool panTiltActive = false;
		bool zoomActive = false;
		double panPos = 0.0;
		double tiltPos = 0.0;
		double zoomPos = 0.0;
		int32_t sentPan = 0;
		int32_t sentTilt = 0;
		int32_t sentZoom = 0;
		int32_t panSpeed = 0;
		int32_t tiltSpeed = 0;
		bool relative = false;
		Clock::time_point lastTick{};
		Clock::time_point zoomLastTick{};
		Clock::time_point started{};
		Clock::time_point readBackAt{};
		bool readBackPending = false;
	} motion_;

	struct PrivacySaved {
		int32_t pan = 0;
		int32_t tilt = 0;
		int32_t zoom = 0;
		bool hasZoom = false;
	} privacySaved_;
};

} // namespace obsbot
