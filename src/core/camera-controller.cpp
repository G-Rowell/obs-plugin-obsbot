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

#include "camera-controller.hpp"
#include "log.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace obsbot {

namespace {

using namespace std::chrono_literals;

constexpr auto kTickInterval = 50ms;
constexpr auto kReopenInterval = 3s;
constexpr auto kIdleInterval = 2s;
constexpr auto kMoveWatchdog = 30s;
constexpr auto kReadBackDelay = 600ms;
constexpr double kMaxDegreesPerSecond = 90.0;
constexpr double kZoomRangePerSecond = 1.2;

int32_t roundToStep(double value, const ControlRange &range)
{
	const double step = range.step > 0 ? range.step : 1;
	const double snapped = range.min + std::round((value - range.min) / step) * step;
	const double clamped = std::clamp(snapped, static_cast<double>(range.min), static_cast<double>(range.max));
	return static_cast<int32_t>(std::lround(clamped));
}

int32_t speedFor(float direction, double factor, int32_t maxSpeed)
{
	if (direction == 0.0f || maxSpeed <= 0)
		return 0;
	int32_t speed = static_cast<int32_t>(std::lround(direction * factor * maxSpeed));
	if (speed == 0)
		speed = direction > 0 ? 1 : -1;
	return std::clamp(speed, -maxSpeed, maxSpeed);
}

float clampDirection(float v)
{
	if (!std::isfinite(v))
		return 0.0f;
	return std::clamp(v, -1.0f, 1.0f);
}

std::string describeRange(const ControlRange &r)
{
	char buf[96];
	snprintf(buf, sizeof(buf), "[%d..%d step %d def %d]", r.min, r.max, r.step, r.def);
	return buf;
}

} // namespace

double speedFactor(int speed)
{
	const double s = std::clamp(speed, kSpeedMin, kSpeedMax) / 100.0;
	return 0.05 + 0.95 * s * s;
}

CameraController::CameraController(DeviceInfo info, CameraSettings settings, DeviceFactory factory)
	: factory_(std::move(factory)),
	  info_(std::move(info)),
	  settings_(std::move(settings))
{
	settings_.speed = std::clamp(settings_.speed, kSpeedMin, kSpeedMax);
	state_.present = true;
}

CameraController::~CameraController()
{
	shutdown();
}

void CameraController::start()
{
	std::lock_guard<std::mutex> lock(queueMutex_);
	if (!thread_.joinable() && !stopping_)
		thread_ = std::thread(&CameraController::threadMain, this);
}

void CameraController::shutdown()
{
	{
		std::lock_guard<std::mutex> lock(queueMutex_);
		stopping_ = true;
	}
	queueCv_.notify_all();
	if (thread_.joinable() && thread_.get_id() != std::this_thread::get_id())
		thread_.join();
}

/* ---- identity ----------------------------------------------------------- */

std::string CameraController::key() const
{
	std::lock_guard<std::mutex> lock(stateMutex_);
	return info_.key;
}

DeviceInfo CameraController::info() const
{
	std::lock_guard<std::mutex> lock(stateMutex_);
	return info_;
}

std::string CameraController::modelName() const
{
	std::lock_guard<std::mutex> lock(stateMutex_);
	return modelDisplayName(info_.vendorId, info_.productId, info_.name);
}

std::string CameraController::displayName() const
{
	std::lock_guard<std::mutex> lock(stateMutex_);
	if (!settings_.nickname.empty())
		return settings_.nickname;
	return modelDisplayName(info_.vendorId, info_.productId, info_.name);
}

void CameraController::updatePresence(const DeviceInfo &info, bool present)
{
	bool changed = false;
	{
		std::lock_guard<std::mutex> lock(stateMutex_);
		if (present && info.path != info_.path) {
			info_ = info;
			changed = true;
		}
		if (state_.present != present) {
			state_.present = present;
			changed = true;
		}
	}
	if (!changed)
		return;
	bump();
	{
		std::lock_guard<std::mutex> lock(queueMutex_);
		presenceChanged_ = true;
	}
	queueCv_.notify_one();
}

/* ---- command plumbing --------------------------------------------------- */

void CameraController::post(Task task)
{
	{
		std::lock_guard<std::mutex> lock(queueMutex_);
		tasks_.push_back(std::move(task));
	}
	queueCv_.notify_one();
}

void CameraController::wake()
{
	{
		std::lock_guard<std::mutex> lock(queueMutex_);
		wakeFlag_ = true;
	}
	queueCv_.notify_one();
}

void CameraController::bump()
{
	version_.fetch_add(1);
}

void CameraController::notifySettingsChanged()
{
	std::function<void()> callback;
	{
		std::lock_guard<std::mutex> lock(stateMutex_);
		callback = settingsChanged_;
	}
	if (callback)
		callback();
}

void CameraController::setSettingsChangedCallback(std::function<void()> callback)
{
	std::lock_guard<std::mutex> lock(stateMutex_);
	settingsChanged_ = std::move(callback);
}

CameraSettings CameraController::settings() const
{
	std::lock_guard<std::mutex> lock(stateMutex_);
	return settings_;
}

CameraState CameraController::state() const
{
	std::lock_guard<std::mutex> lock(stateMutex_);
	return state_;
}

/* ---- motion ------------------------------------------------------------- */

void CameraController::startMove(float pan, float tilt)
{
	{
		std::lock_guard<std::mutex> lock(queueMutex_);
		moveRequest_.pan = clampDirection(pan);
		moveRequest_.tilt = clampDirection(tilt);
		moveRequest_.active = moveRequest_.pan != 0.0f || moveRequest_.tilt != 0.0f;
	}
	queueCv_.notify_one();
}

void CameraController::stopMove()
{
	startMove(0.0f, 0.0f);
}

void CameraController::startZoom(int direction)
{
	{
		std::lock_guard<std::mutex> lock(queueMutex_);
		moveRequest_.zoom = direction > 0 ? 1 : (direction < 0 ? -1 : 0);
	}
	queueCv_.notify_one();
}

void CameraController::stopZoom()
{
	startZoom(0);
}

void CameraController::nudge(float pan, float tilt, double degrees)
{
	pan = clampDirection(pan);
	tilt = clampDirection(tilt);
	post([this, pan, tilt, degrees] {
		const CameraState st = state();
		const CameraSettings set = settings();
		if (!device_ || !st.hasPanTilt())
			return;
		pauseTrackingIfNeeded();
		int32_t p = st.value(Control::Pan), t = st.value(Control::Tilt);
		readPanTilt(p, t);
		const double units = degrees * st.unitsPerDegree;
		const double dp = (set.invertPan ? -pan : pan) * units;
		const double dt = (set.invertTilt ? -tilt : tilt) * units;
		writePanTilt(roundToStep(p + dp, st.range(Control::Pan)), roundToStep(t + dt, st.range(Control::Tilt)));
	});
}

void CameraController::nudgeZoom(int direction, double fraction)
{
	post([this, direction, fraction] {
		const CameraState st = state();
		if (!device_ || !st.supports(Control::Zoom))
			return;
		const ControlRange &r = st.range(Control::Zoom);
		int32_t current = st.value(Control::Zoom);
		if (device_->getControl(Control::Zoom, current))
			updateState([&](CameraState &s) { s.values[static_cast<size_t>(Control::Zoom)] = current; });
		const double delta = (direction > 0 ? 1.0 : -1.0) * fraction * (r.max - r.min);
		writeZoom(roundToStep(current + delta, r));
	});
}

void CameraController::setZoom(int32_t value)
{
	setControl(Control::Zoom, value);
}

void CameraController::setPanTilt(int32_t pan, int32_t tilt)
{
	post([this, pan, tilt] {
		if (!device_)
			return;
		pauseTrackingIfNeeded();
		writePanTilt(pan, tilt);
	});
}

void CameraController::home()
{
	post([this] {
		const CameraState st = state();
		if (!device_ || !st.hasPanTilt())
			return;
		pauseTrackingIfNeeded();
		const ControlRange &pr = st.range(Control::Pan);
		const ControlRange &tr = st.range(Control::Tilt);
		const int32_t pan = (pr.min <= 0 && pr.max >= 0) ? 0 : pr.def;
		const int32_t tilt = (tr.min <= 0 && tr.max >= 0) ? 0 : tr.def;
		writePanTilt(pan, tilt);
		updateState([](CameraState &s) { s.privacy = false; });
	});
}

void CameraController::setControl(Control control, int32_t value)
{
	if (control == Control::Pan || control == Control::Tilt) {
		post([this, control, value] {
			const CameraState st = state();
			if (!device_)
				return;
			pauseTrackingIfNeeded();
			int32_t p = st.value(Control::Pan), t = st.value(Control::Tilt);
			readPanTilt(p, t);
			if (control == Control::Pan)
				p = value;
			else
				t = value;
			writePanTilt(p, t);
		});
		return;
	}
	{
		std::lock_guard<std::mutex> lock(queueMutex_);
		pendingControls_[control] = value;
	}
	queueCv_.notify_one();
}

/* ---- vendor features ---------------------------------------------------- */

void CameraController::setTracking(bool enable)
{
	post([this, enable] { sendTracking(enable); });
}

void CameraController::toggleTracking()
{
	post([this] { sendTracking(state().tracking != 1); });
}

void CameraController::setHdr(bool enable)
{
	post([this, enable] {
		if (!device_ || !state().hdrAvailable)
			return;
		const uint16_t len = xuLength(vendor::kModernXu, vendor::kModernSettingsSelector);
		if (xuSet(vendor::kModernXu, vendor::kModernSettingsSelector, vendor::modernHdrPayload(enable, len))) {
			updateState([enable](CameraState &s) { s.hdr = enable ? 1 : 0; });
			obs_log(kLogInfo, "%s: HDR %s", displayName().c_str(), enable ? "on" : "off");
		}
	});
}

void CameraController::setFaceAe(bool enable)
{
	post([this, enable] {
		if (!device_ || !state().faceAeAvailable)
			return;
		const uint16_t len = xuLength(vendor::kModernXu, vendor::kModernSettingsSelector);
		if (xuSet(vendor::kModernXu, vendor::kModernSettingsSelector,
			  vendor::modernFaceAePayload(enable, len))) {
			updateState([enable](CameraState &s) { s.faceAe = enable ? 1 : 0; });
			obs_log(kLogInfo, "%s: face auto exposure %s", displayName().c_str(), enable ? "on" : "off");
		}
	});
}

void CameraController::setSleep(bool sleep)
{
	post([this, sleep] {
		if (!device_ || !state().sleepAvailable)
			return;
		const uint16_t len = xuLength(vendor::kModernXu, vendor::kModernCommandSelector);
		const auto frame = vendor::modernSleepFrame(frameSequence_++, sleep, len);
		if (xuSet(vendor::kModernXu, vendor::kModernCommandSelector, frame)) {
			updateState([sleep](CameraState &s) { s.asleep = sleep ? 1 : 0; });
			obs_log(kLogInfo, "%s: %s", displayName().c_str(), sleep ? "sleep" : "wake up");
		}
	});
}

void CameraController::setPrivacy(bool enable)
{
	post([this, enable] {
		const CameraState st = state();
		if (!device_ || !st.hasPanTilt() || st.privacy == enable)
			return;

		if (enable) {
			int32_t p = st.value(Control::Pan), t = st.value(Control::Tilt);
			readPanTilt(p, t);
			privacySaved_.pan = p;
			privacySaved_.tilt = t;
			privacySaved_.hasZoom = st.supports(Control::Zoom) &&
						st.known[static_cast<size_t>(Control::Zoom)];
			privacySaved_.zoom = st.value(Control::Zoom);
			pauseTrackingIfNeeded();
			writePanTilt(p, st.range(Control::Tilt).min);
		} else {
			writePanTilt(privacySaved_.pan, privacySaved_.tilt);
			if (privacySaved_.hasZoom)
				writeZoom(privacySaved_.zoom);
		}
		updateState([enable](CameraState &s) { s.privacy = enable; });
	});
}

void CameraController::togglePrivacy()
{
	post([this] {
		const bool enable = !state().privacy;
		setPrivacy(enable);
	});
}

bool CameraController::sendTracking(bool enable)
{
	const CameraState st = state();
	if (!device_ || !st.trackingAvailable) {
		obs_log(kLogInfo, "%s: AI tracking is not available on this camera", displayName().c_str());
		return false;
	}

	bool ok = false;
	if (st.protocol == ProtocolFamily::Legacy) {
		const uint16_t len = xuLength(vendor::kLegacyXu, vendor::kLegacyTrackingSelector);
		ok = xuSet(vendor::kLegacyXu, vendor::kLegacyTrackingSelector,
			   vendor::legacyTrackingPayload(enable, len));
	} else if (st.protocol == ProtocolFamily::Modern) {
		const uint16_t len = xuLength(vendor::kModernXu, vendor::kModernSettingsSelector);
		ok = xuSet(vendor::kModernXu, vendor::kModernSettingsSelector,
			   vendor::modernTrackingPayload(enable, len));
	}

	if (ok) {
		trackingPauseFailed_ = false;
		updateState([enable](CameraState &s) { s.tracking = enable ? 1 : 0; });
		obs_log(kLogInfo, "%s: AI tracking %s", displayName().c_str(), enable ? "on" : "off");
	} else {
		obs_log(kLogWarning, "%s: failed to switch AI tracking %s", displayName().c_str(),
			enable ? "on" : "off");
	}
	return ok;
}

void CameraController::pauseTrackingIfNeeded()
{
	const CameraState st = state();
	if (!st.trackingAvailable || st.tracking == 0)
		return;
	if (!settings().pauseTrackingOnMove || trackingPauseFailed_)
		return;
	/* Don't retry on every move if the camera rejects the command. */
	trackingPauseFailed_ = !sendTracking(false);
}

uint16_t CameraController::xuLength(const Guid &unit, uint8_t selector)
{
	const int unitIndex = unit == vendor::kLegacyXu ? 0 : (unit == vendor::kModernXu ? 1 : 2);
	const auto cacheKey = std::make_pair(unitIndex, selector);
	auto it = xuLengths_.find(cacheKey);
	if (it != xuLengths_.end())
		return it->second;

	uint16_t len = static_cast<uint16_t>(vendor::kPayloadSize);
	uint8_t buf[2] = {};
	if (device_ && device_->xuQuery(unit, selector, uvc::GET_LEN, buf, sizeof(buf))) {
		const uint16_t reported = static_cast<uint16_t>(readLE(buf, 2));
		if (reported > 0 && reported <= 1024)
			len = reported;
	}
	xuLengths_[cacheKey] = len;
	return len;
}

bool CameraController::xuSet(const Guid &unit, uint8_t selector, const std::vector<uint8_t> &payload)
{
	if (!device_)
		return false;
	std::vector<uint8_t> data = payload;
	const bool ok = device_->xuQuery(unit, selector, uvc::SET_CUR, data.data(), static_cast<uint16_t>(data.size()));
	if (!ok)
		checkDisconnected();
	return ok;
}

bool CameraController::xuGetCur(const Guid &unit, uint8_t selector, std::vector<uint8_t> &out)
{
	if (!device_)
		return false;
	out.assign(xuLength(unit, selector), 0);
	const bool ok = device_->xuQuery(unit, selector, uvc::GET_CUR, out.data(), static_cast<uint16_t>(out.size()));
	if (!ok) {
		out.clear();
		checkDisconnected();
	}
	return ok;
}

/* ---- presets ------------------------------------------------------------ */

void CameraController::recallPreset(int slot)
{
	if (slot < 0 || slot >= kPresetCount)
		return;
	post([this, slot] {
		const Preset preset = settings().presets[static_cast<size_t>(slot)];
		if (!preset.valid) {
			obs_log(kLogInfo, "%s: preset %d is empty", displayName().c_str(), slot + 1);
			return;
		}
		if (!device_)
			return;
		pauseTrackingIfNeeded();
		writePanTilt(preset.pan, preset.tilt);
		if (preset.hasZoom)
			writeZoom(preset.zoom);
		updateState([](CameraState &s) { s.privacy = false; });
		obs_log(kLogInfo, "%s: recalled preset %d", displayName().c_str(), slot + 1);
	});
}

void CameraController::savePreset(int slot, const std::string &name)
{
	if (slot < 0 || slot >= kPresetCount)
		return;
	post([this, slot, name] {
		const CameraState st = state();
		if (!st.connected || !st.hasPanTilt()) {
			obs_log(kLogWarning, "%s: cannot save preset %d, camera not connected", displayName().c_str(),
				slot + 1);
			return;
		}
		int32_t p = st.value(Control::Pan), t = st.value(Control::Tilt);
		readPanTilt(p, t);
		int32_t z = st.value(Control::Zoom);
		bool hasZoom = st.supports(Control::Zoom);
		if (hasZoom && device_ && device_->getControl(Control::Zoom, z))
			updateState([z](CameraState &s) { s.values[static_cast<size_t>(Control::Zoom)] = z; });

		updateSettings([&](CameraSettings &s) {
			Preset &preset = s.presets[static_cast<size_t>(slot)];
			preset.valid = true;
			preset.pan = p;
			preset.tilt = t;
			preset.zoom = z;
			preset.hasZoom = hasZoom;
			if (!name.empty())
				preset.name = name;
		});
		obs_log(kLogInfo, "%s: saved preset %d (pan %d, tilt %d, zoom %d)", displayName().c_str(), slot + 1, p,
			t, z);
	});
}

void CameraController::clearPreset(int slot)
{
	if (slot < 0 || slot >= kPresetCount)
		return;
	post([this, slot] {
		updateSettings([slot](CameraSettings &s) { s.presets[static_cast<size_t>(slot)] = {}; });
	});
}

void CameraController::renamePreset(int slot, const std::string &name)
{
	if (slot < 0 || slot >= kPresetCount)
		return;
	post([this, slot, name] {
		updateSettings([slot, &name](CameraSettings &s) { s.presets[static_cast<size_t>(slot)].name = name; });
	});
}

/* ---- settings ----------------------------------------------------------- */

void CameraController::setSpeed(int speed)
{
	speed = std::clamp(speed, kSpeedMin, kSpeedMax);
	updateSettings([speed](CameraSettings &s) { s.speed = speed; });
}

void CameraController::setNickname(const std::string &nickname)
{
	updateSettings([&nickname](CameraSettings &s) { s.nickname = nickname; });
}

void CameraController::setMoveMode(MoveMode mode)
{
	updateSettings([mode](CameraSettings &s) { s.moveMode = mode; });
	post([this] { reresolveProtocol(); });
}

void CameraController::setProtocolSetting(ProtocolSetting setting)
{
	updateSettings([setting](CameraSettings &s) { s.protocol = setting; });
	post([this] { reresolveProtocol(); });
}

void CameraController::setPauseTrackingOnMove(bool enable)
{
	updateSettings([enable](CameraSettings &s) { s.pauseTrackingOnMove = enable; });
}

void CameraController::setInvert(bool pan, bool tilt)
{
	updateSettings([pan, tilt](CameraSettings &s) {
		s.invertPan = pan;
		s.invertTilt = tilt;
	});
}

/* ---- worker thread ------------------------------------------------------ */

void CameraController::threadMain()
{
	PlatformThreadScope platformScope;

	for (;;) {
		std::deque<Task> tasks;
		bool presenceChanged = false;
		{
			std::unique_lock<std::mutex> lock(queueMutex_);
			if (stopping_)
				break;
			tasks.swap(tasks_);
			presenceChanged = presenceChanged_;
			presenceChanged_ = false;
			wakeFlag_ = false;
		}

		const CameraState st = state();
		const auto now = Clock::now();

		if (presenceChanged && device_) {
			if (!st.present)
				closeDeviceNow("camera disconnected");
			else if (info().path != openedPath_)
				closeDeviceNow("camera was reconnected");
		}

		if (!device_ && st.present && (presenceChanged || now >= nextOpenAttempt_))
			openDeviceNow();

		for (auto &task : tasks)
			task();

		if (device_) {
			applyPendingControls();
			MoveRequest request;
			{
				std::lock_guard<std::mutex> lock(queueMutex_);
				request = moveRequest_;
			}
			runMotion(request);
			checkDisconnected();
		} else {
			/* Not connected: control changes cannot be applied, drop them. */
			std::lock_guard<std::mutex> lock(queueMutex_);
			pendingControls_.clear();
		}

		std::unique_lock<std::mutex> lock(queueMutex_);
		if (stopping_)
			break;

		const bool motionActive = motion_.panTiltActive || motion_.zoomActive || motion_.readBackPending;
		Clock::time_point deadline = Clock::now() + kIdleInterval;
		if (device_ && (motionActive || moveRequest_.active || moveRequest_.zoom != 0))
			deadline = Clock::now() + kTickInterval;
		else if (!device_ && state().present)
			deadline = std::min(deadline, std::max(nextOpenAttempt_, Clock::now() + 10ms));

		queueCv_.wait_until(lock, deadline, [this] {
			const bool panTiltChanged = moveRequest_.active != motion_.panTiltActive;
			const bool zoomChanged = (moveRequest_.zoom != 0) != motion_.zoomActive;
			return stopping_ || wakeFlag_ || presenceChanged_ || !tasks_.empty() ||
			       !pendingControls_.empty() || (device_ && (panTiltChanged || zoomChanged));
		});
	}

	if (device_)
		closeDeviceNow("shutting down");
}

void CameraController::openDeviceNow()
{
	const DeviceInfo devInfo = info();
	std::string error;
	std::unique_ptr<CameraDevice> dev = factory_ ? factory_(devInfo, error) : nullptr;
	if (!dev) {
		nextOpenAttempt_ = Clock::now() + kReopenInterval;
		bool changed = false;
		updateState([&](CameraState &s) {
			changed = s.error != error;
			s.connected = false;
			s.error = error.empty() ? "cannot open camera" : error;
		});
		if (changed)
			obs_log(kLogWarning, "%s: %s", displayName().c_str(), error.c_str());
		return;
	}

	device_ = std::move(dev);
	openedPath_ = devInfo.path;
	trackingPauseFailed_ = false;
	xuLengths_.clear();
	motion_ = Motion{};

	CameraState fresh;
	fresh.present = true;
	fresh.connected = true;
	fresh.backend = device_->backendName();
	for (size_t i = 0; i < kControlCount; i++) {
		const Control c = static_cast<Control>(i);
		fresh.ranges[i] = device_->queryRange(c);
		if (fresh.ranges[i].supported) {
			int32_t v = 0;
			fresh.known[i] = device_->getControl(c, v);
			fresh.values[i] = fresh.known[i] ? v : fresh.ranges[i].def;
		}
	}
	fresh.relative = device_->relativeCaps();

	const ControlRange &pan = fresh.ranges[static_cast<size_t>(Control::Pan)];
	const int32_t panExtent = std::max(std::abs(pan.min), std::abs(pan.max));
	/* UVC uses arc seconds; the Windows driver converts pan/tilt to degrees. */
	fresh.unitsPerDegree = (pan.supported && panExtent > 1000) ? uvc::ARCSEC_PER_DEGREE : 1;

	for (const auto &xu : device_->extensionUnits()) {
		fresh.hasLegacyXu = fresh.hasLegacyXu || xu.guid == vendor::kLegacyXu;
		fresh.hasModernXu = fresh.hasModernXu || xu.guid == vendor::kModernXu;
	}

	{
		std::lock_guard<std::mutex> lock(stateMutex_);
		fresh.privacy = state_.privacy;
		state_ = fresh;
	}
	bump();
	reresolveProtocol();

	const CameraState st = state();
	if (st.protocol == ProtocolFamily::Legacy) {
		std::vector<uint8_t> status;
		if (xuGetCur(vendor::kLegacyXu, vendor::kLegacyStatusSelector, status)) {
			const int tracking = vendor::legacyTrackingFromStatus(status);
			if (tracking >= 0)
				updateState([tracking](CameraState &s) { s.tracking = tracking; });
		}
	}

	const DeviceInfo i = info();
	obs_log(kLogInfo,
		"Connected to %s (%04x:%04x) via %s: pan/tilt %s, zoom %s, speed control %s, vendor protocol: %s",
		displayName().c_str(), i.vendorId, i.productId, st.backend.c_str(), st.hasPanTilt() ? "yes" : "no",
		st.supports(Control::Zoom) ? describeRange(st.range(Control::Zoom)).c_str() : "no",
		st.relative.panTilt ? "yes" : "no", protocolFamilyName(st.protocol));
}

void CameraController::closeDeviceNow(const std::string &reason)
{
	if (device_ && motion_.relative && (motion_.panSpeed != 0 || motion_.tiltSpeed != 0))
		device_->setPanTiltSpeed(0, 0);
	const bool wasOpen = device_ != nullptr;
	device_.reset();
	motion_ = Motion{};
	xuLengths_.clear();
	nextOpenAttempt_ = Clock::now() + kReopenInterval;
	updateState([&reason](CameraState &s) {
		s.connected = false;
		s.moving = false;
		s.error = reason;
	});
	if (wasOpen)
		obs_log(stopping() ? kLogDebug : kLogInfo, "%s: %s", displayName().c_str(), reason.c_str());
}

bool CameraController::stopping()
{
	std::lock_guard<std::mutex> lock(queueMutex_);
	return stopping_;
}

void CameraController::checkDisconnected()
{
	if (device_ && device_->disconnected())
		closeDeviceNow("camera disconnected");
}

void CameraController::reresolveProtocol()
{
	const DeviceInfo i = info();
	const CameraSettings set = settings();
	updateState([&](CameraState &s) {
		s.protocol = resolveProtocol(set.protocol, i.vendorId, i.productId, s.hasLegacyXu, s.hasModernXu);
		const bool vendorAllowed = set.protocol != ProtocolSetting::Off &&
					   (isObsbotVendor(i.vendorId) || set.protocol != ProtocolSetting::Auto);
		s.trackingAvailable = s.protocol != ProtocolFamily::None;
		s.hdrAvailable = vendorAllowed && s.hasModernXu;
		s.faceAeAvailable = vendorAllowed && s.hasModernXu;
		s.sleepAvailable = s.protocol == ProtocolFamily::Modern;
		s.activeMoveMode = (set.moveMode == MoveMode::Smooth && s.relative.panTilt) ? MoveMode::Smooth
											    : MoveMode::Step;
		if (!s.trackingAvailable)
			s.tracking = -1;
	});
}

void CameraController::applyPendingControls()
{
	std::map<Control, int32_t> controls;
	{
		std::lock_guard<std::mutex> lock(queueMutex_);
		controls.swap(pendingControls_);
	}
	for (const auto &kv : controls) {
		if (kv.first == Control::Zoom)
			writeZoom(kv.second);
		else
			writeControl(kv.first, kv.second);
	}
}

bool CameraController::readPanTilt(int32_t &pan, int32_t &tilt)
{
	if (!device_)
		return false;
	int32_t p = 0, t = 0;
	if (!device_->getControl(Control::Pan, p) || !device_->getControl(Control::Tilt, t))
		return false;
	pan = p;
	tilt = t;
	updateState([p, t](CameraState &s) {
		s.values[static_cast<size_t>(Control::Pan)] = p;
		s.values[static_cast<size_t>(Control::Tilt)] = t;
		s.known[static_cast<size_t>(Control::Pan)] = true;
		s.known[static_cast<size_t>(Control::Tilt)] = true;
	});
	return true;
}

void CameraController::writePanTilt(int32_t pan, int32_t tilt)
{
	if (!device_)
		return;
	const CameraState st = state();
	pan = st.range(Control::Pan).clamp(pan);
	tilt = st.range(Control::Tilt).clamp(tilt);
	if (!device_->setPanTilt(pan, tilt)) {
		obs_log(kLogDebug, "%s: pan/tilt request failed", displayName().c_str());
		checkDisconnected();
		return;
	}
	motion_.sentPan = pan;
	motion_.sentTilt = tilt;
	motion_.panPos = pan;
	motion_.tiltPos = tilt;
	updateState([pan, tilt](CameraState &s) {
		s.values[static_cast<size_t>(Control::Pan)] = pan;
		s.values[static_cast<size_t>(Control::Tilt)] = tilt;
		s.known[static_cast<size_t>(Control::Pan)] = true;
		s.known[static_cast<size_t>(Control::Tilt)] = true;
	});
}

void CameraController::writeZoom(int32_t zoom)
{
	writeControl(Control::Zoom, zoom);
	motion_.sentZoom = state().value(Control::Zoom);
	motion_.zoomPos = motion_.sentZoom;
}

void CameraController::writeControl(Control control, int32_t value)
{
	if (!device_)
		return;
	const CameraState st = state();
	if (!st.supports(control))
		return;
	value = st.range(control).clamp(value);
	if (!device_->setControl(control, value)) {
		obs_log(kLogDebug, "%s: setting %s failed", displayName().c_str(), controlKey(control));
		checkDisconnected();
		return;
	}

	/* Switching auto modes can change the manual value and vice versa: read back. */
	std::vector<std::pair<Control, int32_t>> updates{{control, value}};
	auto readBack = [&](Control c) {
		int32_t v = 0;
		if (st.supports(c) && device_->getControl(c, v))
			updates.emplace_back(c, v);
	};
	if (control == Control::AutoFocus || control == Control::Focus) {
		readBack(Control::AutoFocus);
		readBack(Control::Focus);
	} else if (control == Control::AutoWhiteBalance || control == Control::WhiteBalance) {
		readBack(Control::AutoWhiteBalance);
		readBack(Control::WhiteBalance);
	}
	updateState([&updates](CameraState &s) {
		for (const auto &u : updates) {
			s.values[static_cast<size_t>(u.first)] = u.second;
			s.known[static_cast<size_t>(u.first)] = true;
		}
	});
}

void CameraController::runMotion(const MoveRequest &request)
{
	const auto now = Clock::now();
	const CameraState st = state();
	const CameraSettings set = settings();
	const double factor = speedFactor(set.speed);

	/* Pan / tilt */
	if (request.active && st.hasPanTilt()) {
		const float panDir = set.invertPan ? -request.pan : request.pan;
		const float tiltDir = set.invertTilt ? -request.tilt : request.tilt;

		if (!motion_.panTiltActive) {
			pauseTrackingIfNeeded();
			int32_t p = st.value(Control::Pan), t = st.value(Control::Tilt);
			readPanTilt(p, t);
			motion_.panPos = motion_.sentPan = p;
			motion_.tiltPos = motion_.sentTilt = t;
			motion_.panTiltActive = true;
			motion_.started = now;
			/* Pretend one tick already elapsed so even a short tap moves the camera. */
			motion_.lastTick = now - kTickInterval;
			motion_.relative = st.activeMoveMode == MoveMode::Smooth && st.relative.panTilt;
			motion_.panSpeed = motion_.tiltSpeed = 0;
			motion_.readBackPending = false;
			updateState([](CameraState &s) {
				s.moving = true;
				s.privacy = false;
			});
		}

		if (now - motion_.started > kMoveWatchdog) {
			obs_log(kLogInfo, "%s: stopping a move that lasted too long", displayName().c_str());
			{
				std::lock_guard<std::mutex> lock(queueMutex_);
				moveRequest_.active = false;
				moveRequest_.pan = moveRequest_.tilt = 0.0f;
			}
			endPanTiltMotion();
		} else if (motion_.relative) {
			const int32_t ps = speedFor(panDir, factor, st.relative.panMaxSpeed);
			const int32_t ts = speedFor(tiltDir, factor, st.relative.tiltMaxSpeed);
			if (ps != motion_.panSpeed || ts != motion_.tiltSpeed) {
				if (device_->setPanTiltSpeed(ps, ts)) {
					motion_.panSpeed = ps;
					motion_.tiltSpeed = ts;
				} else {
					obs_log(kLogWarning, "%s: speed control failed, using position steps instead",
						displayName().c_str());
					motion_.relative = false;
					checkDisconnected();
				}
			}
		} else {
			const double dt = std::min(std::chrono::duration<double>(now - motion_.lastTick).count(), 0.25);
			motion_.lastTick = now;
			const double unitsPerSecond = kMaxDegreesPerSecond * factor * st.unitsPerDegree;
			const ControlRange &pr = st.range(Control::Pan);
			const ControlRange &tr = st.range(Control::Tilt);
			motion_.panPos = std::clamp(motion_.panPos + panDir * unitsPerSecond * dt,
						    static_cast<double>(pr.min), static_cast<double>(pr.max));
			motion_.tiltPos = std::clamp(motion_.tiltPos + tiltDir * unitsPerSecond * dt,
						     static_cast<double>(tr.min), static_cast<double>(tr.max));
			const int32_t targetPan = roundToStep(motion_.panPos, pr);
			const int32_t targetTilt = roundToStep(motion_.tiltPos, tr);
			if (targetPan != motion_.sentPan || targetTilt != motion_.sentTilt) {
				const double panPos = motion_.panPos, tiltPos = motion_.tiltPos;
				writePanTilt(targetPan, targetTilt);
				/* Keep the sub-step remainder so slow speeds still progress. */
				motion_.panPos = panPos;
				motion_.tiltPos = tiltPos;
			}
		}
	} else if (motion_.panTiltActive) {
		endPanTiltMotion();
	}

	/* Zoom (always absolute steps) */
	if (request.zoom != 0 && st.supports(Control::Zoom)) {
		const ControlRange &zr = st.range(Control::Zoom);
		if (!motion_.zoomActive) {
			int32_t z = st.value(Control::Zoom);
			if (device_->getControl(Control::Zoom, z))
				updateState([z](CameraState &s) { s.values[static_cast<size_t>(Control::Zoom)] = z; });
			motion_.zoomPos = motion_.sentZoom = z;
			motion_.zoomActive = true;
			motion_.zoomLastTick = now - kTickInterval;
		}
		const double dt = std::min(std::chrono::duration<double>(now - motion_.zoomLastTick).count(), 0.25);
		motion_.zoomLastTick = now;
		const double perSecond = kZoomRangePerSecond * factor * (zr.max - zr.min);
		motion_.zoomPos = std::clamp(motion_.zoomPos + request.zoom * perSecond * dt,
					     static_cast<double>(zr.min), static_cast<double>(zr.max));
		const int32_t target = roundToStep(motion_.zoomPos, zr);
		if (target != motion_.sentZoom) {
			const double zoomPos = motion_.zoomPos;
			writeZoom(target);
			motion_.zoomPos = zoomPos;
		}
	} else if (motion_.zoomActive) {
		motion_.zoomActive = false;
	}

	/* After speed based moves, find out where the camera ended up. */
	if (motion_.readBackPending && now >= motion_.readBackAt) {
		motion_.readBackPending = false;
		int32_t p = 0, t = 0;
		readPanTilt(p, t);
	}
}

void CameraController::endPanTiltMotion()
{
	if (motion_.relative && device_) {
		if (!device_->setPanTiltSpeed(0, 0)) {
			/* Never leave the camera spinning: try once more. */
			device_->setPanTiltSpeed(0, 0);
		}
		motion_.readBackPending = true;
		motion_.readBackAt = Clock::now() + kReadBackDelay;
	}
	motion_.panTiltActive = false;
	motion_.relative = false;
	motion_.panSpeed = motion_.tiltSpeed = 0;
	updateState([](CameraState &s) { s.moving = false; });
}

/* ---- maintenance -------------------------------------------------------- */

void CameraController::refresh()
{
	post([this] {
		if (!device_)
			return;
		const CameraState st = state();
		std::array<int32_t, kControlCount> values = st.values;
		std::array<bool, kControlCount> known = st.known;
		for (size_t i = 0; i < kControlCount; i++) {
			if (!st.ranges[i].supported)
				continue;
			int32_t v = 0;
			if (device_->getControl(static_cast<Control>(i), v)) {
				values[i] = v;
				known[i] = true;
			}
		}
		updateState([&](CameraState &s) {
			s.values = values;
			s.known = known;
		});
		checkDisconnected();
	});
}

void CameraController::logDiagnostics()
{
	post([this] {
		const DeviceInfo i = info();
		const CameraState st = state();
		obs_log(kLogInfo, "==== Diagnostics: %s ====", displayName().c_str());
		obs_log(kLogInfo, "model: %s, USB id %04x:%04x, name \"%s\"", modelName().c_str(), i.vendorId,
			i.productId, i.name.c_str());
		obs_log(kLogInfo, "path: %s", i.path.c_str());
		obs_log(kLogInfo, "location: %s, key: %s", i.location.c_str(), i.key.c_str());
		if (!device_) {
			obs_log(kLogInfo, "not connected: %s", st.error.c_str());
			return;
		}
		obs_log(kLogInfo, "backend: %s, pan/tilt units per degree: %d", st.backend.c_str(), st.unitsPerDegree);
		for (size_t c = 0; c < kControlCount; c++) {
			const ControlRange &r = st.ranges[c];
			if (r.supported)
				obs_log(kLogInfo, "  %-24s %s value %d%s", controlKey(static_cast<Control>(c)),
					describeRange(r).c_str(), st.values[c], st.known[c] ? "" : " (unknown)");
			else
				obs_log(kLogInfo, "  %-24s not supported", controlKey(static_cast<Control>(c)));
		}
		obs_log(kLogInfo, "speed control (relative pan/tilt): %s (max pan %d, tilt %d)",
			st.relative.panTilt ? "yes" : "no", st.relative.panMaxSpeed, st.relative.tiltMaxSpeed);

		const auto units = device_->extensionUnits();
		obs_log(kLogInfo, "extension units: %d", static_cast<int>(units.size()));
		for (const auto &xu : units) {
			const char *known = xu.guid == vendor::kLegacyXu   ? " (OBSBOT legacy)"
					    : xu.guid == vendor::kModernXu ? " (OBSBOT modern)"
									   : "";
			std::string lengths;
			const uint32_t count = xu.numControls ? std::min<uint32_t>(xu.numControls, 32) : 8;
			for (uint32_t sel = 1; sel <= count; sel++) {
				uint8_t buf[2] = {};
				char item[24];
				if (device_->xuQuery(xu.guid, static_cast<uint8_t>(sel), uvc::GET_LEN, buf,
						     sizeof(buf)))
					snprintf(item, sizeof(item), " %u:%u", sel, readLE(buf, 2));
				else
					snprintf(item, sizeof(item), " %u:-", sel);
				lengths += item;
			}
			obs_log(kLogInfo, "  {%s}%s id %u, %u controls, lengths%s", xu.guid.toString().c_str(), known,
				xu.id, xu.numControls, lengths.c_str());
		}

		std::vector<uint8_t> status;
		if (st.hasLegacyXu && xuGetCur(vendor::kLegacyXu, vendor::kLegacyStatusSelector, status))
			obs_log(kLogInfo, "legacy status: %s", vendor::hexDump(status.data(), status.size()).c_str());
		if (st.hasModernXu && xuGetCur(vendor::kModernXu, vendor::kModernSettingsSelector, status))
			obs_log(kLogInfo, "modern status: %s", vendor::hexDump(status.data(), status.size()).c_str());

		obs_log(kLogInfo, "vendor protocol: %s, AI tracking %s, state %d", protocolFamilyName(st.protocol),
			st.trackingAvailable ? "available" : "unavailable", st.tracking);
		obs_log(kLogInfo, "==== end of diagnostics ====");
	});
}

} // namespace obsbot
