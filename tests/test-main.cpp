/*
OBSBOT Camera Control for OBS - unit tests
Copyright (C) 2026 G-Rowell

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * Tests for the platform independent core: descriptor parsing, OBSBOT
 * protocol encoding, OBS device id parsing and the camera controller
 * (driven against a mock camera). Build with tests/CMakeLists.txt.
 */

#include "../src/core/camera-controller.hpp"
#include "../src/core/device-id.hpp"
#include "../src/core/obsbot-protocol.hpp"
#include "../src/core/uvc-descriptors.hpp"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace obsbot;
using namespace std::chrono_literals;

/* plugin-support.h stub */
extern "C" void obs_log(int level, const char *format, ...)
{
	if (level > 300 && !getenv("OBSBOT_TEST_VERBOSE"))
		return;
	va_list args;
	va_start(args, format);
	printf("    [log %d] ", level);
	vprintf(format, args);
	printf("\n");
	va_end(args);
}

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                                \
	do {                                                                       \
		g_checks++;                                                        \
		if (!(cond)) {                                                     \
			g_failures++;                                              \
			printf("  FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		}                                                                  \
	} while (0)

#define CHECK_EQ(a, b)                                                                                        \
	do {                                                                                                  \
		g_checks++;                                                                                   \
		const auto va_ = (a);                                                                         \
		const auto vb_ = (b);                                                                         \
		if (!(va_ == vb_)) {                                                                          \
			g_failures++;                                                                         \
			printf("  FAILED %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b,       \
			       static_cast<long long>(va_), static_cast<long long>(vb_));                     \
		}                                                                                             \
	} while (0)

static std::vector<uint8_t> hex(const char *text)
{
	std::vector<uint8_t> out;
	unsigned value = 0;
	int digits = 0;
	for (const char *p = text; *p; p++) {
		int v = -1;
		if (*p >= '0' && *p <= '9')
			v = *p - '0';
		else if (*p >= 'a' && *p <= 'f')
			v = *p - 'a' + 10;
		else if (*p >= 'A' && *p <= 'F')
			v = *p - 'A' + 10;
		if (v < 0)
			continue;
		value = value << 4 | static_cast<unsigned>(v);
		if (++digits == 2) {
			out.push_back(static_cast<uint8_t>(value));
			value = 0;
			digits = 0;
		}
	}
	return out;
}

static bool waitFor(const std::function<bool()> &cond, std::chrono::milliseconds timeout = 2000ms)
{
	const auto end = std::chrono::steady_clock::now() + timeout;
	while (std::chrono::steady_clock::now() < end) {
		if (cond())
			return true;
		std::this_thread::sleep_for(5ms);
	}
	return cond();
}

/* ------------------------------------------------------------------------ */

static void testGuid()
{
	printf("guid\n");
	auto g = Guid::fromString("{A29E7641-DE04-47E3-8B2B-F4341AFF003B}");
	CHECK(g.has_value());
	/* Wire order as found in the OBSBOT Tiny extension unit descriptor. */
	const auto wire = hex("41 76 9E A2 04 DE E3 47 8B 2B F4 34 1A FF 00 3B");
	CHECK(std::memcmp(g->bytes.data(), wire.data(), 16) == 0);
	CHECK(g->toString() == "A29E7641-DE04-47E3-8B2B-F4341AFF003B");
	CHECK(*g == vendor::kLegacyXu);
	CHECK(vendor::kModernXu.toString() == "9A1E7291-6843-4683-6D92-39BC7906EE49");
	CHECK(!Guid::fromString("not-a-guid").has_value());
	CHECK(!Guid::fromString("A29E7641-DE04-47E3-8B2B-F4341AFF00").has_value());
}

/* Synthetic configuration descriptor modelled on the OBSBOT Tiny. */
static std::vector<uint8_t> tinyDescriptors()
{
	std::vector<uint8_t> d;
	auto add = [&](const char *h) {
		auto b = hex(h);
		d.insert(d.end(), b.begin(), b.end());
	};
	add("12 01 00 02 EF 02 01 40 30 6E F0 FE 09 04 01 02 00 01"); /* device */
	add("09 02 00 00 04 01 00 80 FA");                            /* configuration */
	add("08 0B 00 02 0E 03 00 02");                               /* IAD */
	add("09 04 00 00 01 0E 01 00 02");                            /* VC interface 0 */
	add("0D 24 01 00 01 4D 00 80 C3 C9 01 01 01");                /* VC header */
	add("12 24 02 01 01 02 00 00 00 00 00 00 00 00 03 2A 2A 02"); /* camera terminal id 1 */
	add("0B 24 05 02 01 00 40 02 FF 17 00");                      /* processing unit id 2 */
	add("1B 24 06 0A 41 76 9E A2 04 DE E3 47 8B 2B F4 34 1A FF 00 3B 07 01 02 02 FF FF 00"); /* XU 10 */
	add("1B 24 06 11 91 72 1E 9A 43 68 83 46 6D 92 39 BC 79 06 EE 49 07 01 0A 02 7F 00 00"); /* XU 17 */
	add("09 24 03 03 01 01 00 11 00");                                                       /* output terminal */
	add("07 05 83 03 10 00 08");       /* interrupt endpoint */
	add("09 04 01 00 00 0E 02 00 00"); /* VS interface 1 */
	add("09 04 02 00 00 01 01 00 00"); /* audio control */
	/* An extension-unit-looking descriptor inside a non VC interface must be ignored. */
	add("1B 24 06 0B 41 76 9E A2 04 DE E3 47 8B 2B F4 34 1A FF 00 3B 07 01 02 02 FF FF 00");
	return d;
}

static void testDescriptors()
{
	printf("descriptors\n");
	const auto d = tinyDescriptors();
	const auto vcs = parseVideoControlInterfaces(d.data(), d.size());
	CHECK_EQ(vcs.size(), 1u);
	if (vcs.size() != 1)
		return;
	const auto &vc = vcs[0];
	CHECK_EQ(vc.interfaceNumber, 0);
	CHECK_EQ(vc.cameraTerminalId, 1);
	CHECK_EQ(vc.processingUnitId, 2);
	CHECK_EQ(vc.extensionUnits.size(), 2u);
	const ExtensionUnitDesc *legacy = vc.findExtensionUnit(vendor::kLegacyXu);
	const ExtensionUnitDesc *modern = vc.findExtensionUnit(vendor::kModernXu);
	CHECK(legacy != nullptr);
	CHECK(modern != nullptr);
	if (legacy) {
		CHECK_EQ(legacy->unitId, 0x0A);
		CHECK_EQ(legacy->numControls, 7);
		CHECK_EQ(legacy->controlsBitmap, 0xFFFFu);
	}
	if (modern) {
		CHECK_EQ(modern->unitId, 0x11);
		CHECK_EQ(modern->controlsBitmap, 0x7Fu);
	}

	/* Truncated and garbage input must not crash and must keep what was parsed. */
	for (size_t len = 0; len < d.size(); len += 7)
		parseVideoControlInterfaces(d.data(), len);
	std::vector<uint8_t> garbage(300);
	for (size_t i = 0; i < garbage.size(); i++)
		garbage[i] = static_cast<uint8_t>((i * 37 + 11) & 0xFF);
	parseVideoControlInterfaces(garbage.data(), garbage.size());
	const uint8_t zeroLength[] = {0x00, 0x24, 0x06};
	CHECK(parseVideoControlInterfaces(zeroLength, sizeof(zeroLength)).empty());
	CHECK(parseVideoControlInterfaces(nullptr, 10).empty());
}

static void testProtocol()
{
	printf("protocol\n");
	const char *check = "123456789";
	CHECK_EQ(vendor::crc16Usb(reinterpret_cast<const uint8_t *>(check), 9), 0xB4C8);

	/* Reference frames captured from OBSBOT Center (locked target = 0 / 1). */
	const auto frame0 = vendor::modernFrame(0x0020, 0x04, 0x30C4, {0x00});
	const auto expected0 = hex("aa 25 20 00 0c 00 ab da 0a 04 c4 30 01 00 e6 3f 00");
	CHECK_EQ(frame0.size(), vendor::kPayloadSize);
	CHECK(std::equal(expected0.begin(), expected0.end(), frame0.begin()));
	const auto frame1 = vendor::modernFrame(0x0021, 0x04, 0x30C4, {0x01});
	const auto expected1 = hex("aa 25 21 00 0c 00 fa 1f 0a 04 c4 30 01 00 27 ff 01");
	CHECK(std::equal(expected1.begin(), expected1.end(), frame1.begin()));
	for (size_t i = expected1.size(); i < frame1.size(); i++)
		CHECK_EQ(frame1[i], 0);

	const auto sleep = vendor::modernSleepFrame(7, true);
	CHECK_EQ(sleep[0], 0xAA);
	CHECK_EQ(sleep[9], 0x02);
	CHECK_EQ(sleep[10], 0xC2);
	CHECK_EQ(sleep[11], 0xA0);
	CHECK_EQ(sleep[12], 4);
	CHECK_EQ(sleep[16], 1);

	auto legacyOn = vendor::legacyTrackingPayload(true);
	auto legacyOff = vendor::legacyTrackingPayload(false, 64);
	CHECK_EQ(legacyOn.size(), 60u);
	CHECK_EQ(legacyOn[0], 1);
	CHECK_EQ(legacyOff.size(), 64u);
	CHECK_EQ(legacyOff[0], 0);

	const auto tracking = vendor::modernTrackingPayload(true);
	CHECK_EQ(tracking.size(), 60u);
	CHECK(tracking[0] == 0x16 && tracking[1] == 0x02 && tracking[2] == 0x02 && tracking[3] == 0x00);
	const auto hdr = vendor::modernHdrPayload(true);
	CHECK(hdr[0] == 0x01 && hdr[1] == 0x01 && hdr[2] == 0x01);

	CHECK_EQ(vendor::legacyTrackingFromStatus({0x01, 0x00}), 1);
	CHECK_EQ(vendor::legacyTrackingFromStatus({0x00}), 0);
	CHECK_EQ(vendor::legacyTrackingFromStatus({0x07}), -1);
	CHECK_EQ(vendor::legacyTrackingFromStatus({}), -1);

	using PS = ProtocolSetting;
	using PF = ProtocolFamily;
	CHECK(resolveProtocol(PS::Auto, 0x3564, 0xFEF4, true, true) == PF::Legacy);
	CHECK(resolveProtocol(PS::Auto, 0x6E30, 0xFEF4, true, false) == PF::Legacy);
	CHECK(resolveProtocol(PS::Auto, 0x3564, 0xFEF4, false, true) == PF::Modern);
	CHECK(resolveProtocol(PS::Auto, 0x3564, 0xFEF8, true, true) == PF::Modern);
	CHECK(resolveProtocol(PS::Auto, 0x3564, 0xFEF8, true, false) == PF::None);
	CHECK(resolveProtocol(PS::Auto, 0x3564, 0x1234, true, true) == PF::Legacy);
	CHECK(resolveProtocol(PS::Auto, 0x3564, 0x1234, false, true) == PF::None);
	CHECK(resolveProtocol(PS::Auto, 0x046D, 0x0825, true, true) == PF::None);
	CHECK(resolveProtocol(PS::Off, 0x3564, 0xFEF4, true, true) == PF::None);
	CHECK(resolveProtocol(PS::Modern, 0x3564, 0xFEF4, true, true) == PF::Modern);
	CHECK(resolveProtocol(PS::Legacy, 0x3564, 0xFEF8, false, true) == PF::None);
	CHECK(resolveProtocol(PS::Auto, 0x3564, 0xFEF3, true, true) == PF::None);

	CHECK(modelDisplayName(0x3564, 0xFEF4, "whatever") == "OBSBOT Tiny 4K");
	CHECK(modelDisplayName(0x6E30, 0xFEF0, "") == "OBSBOT Tiny");
	CHECK(modelDisplayName(0x046D, 0x0825, "Webcam C270") == "Webcam C270");
	CHECK(looksLikeObsbot(0x0000, "OBSBOT Tiny 4K Camera"));
	CHECK(!looksLikeObsbot(0x046D, "HD Webcam"));
}

static void testDeviceIds()
{
	printf("device ids\n");
	std::string name, path;
	CHECK(decodeDshowDeviceId("OBSBOT Tiny 4K Camera:\\\\?\\usb#22vid_3564&pid_fef4&mi_00#227&2a5c3b0f&0&0000"
				  "#22{65e8773d-8f56-11d0-a3b9-00a0c9223196}\\global",
				  name, path));
	CHECK(name == "OBSBOT Tiny 4K Camera");
	CHECK(path == "\\\\?\\usb#vid_3564&pid_fef4&mi_00#7&2a5c3b0f&0&0000#{65e8773d-8f56-11d0-a3b9-00a0c9223196}"
		      "\\global");
	CHECK(decodeDshowDeviceId("Cam#3A 1:path#3Awith#22hash", name, path));
	CHECK(name == "Cam: 1");
	CHECK(path == "path:with#hash");
	CHECK(!decodeDshowDeviceId("no separator", name, path));

	uint16_t vid = 0, pid = 0;
	CHECK(parseVidPidFromPath(path, vid, pid) == false);
	CHECK(parseVidPidFromPath("\\\\?\\USB#VID_6E30&PID_FEF4&MI_00#x", vid, pid));
	CHECK_EQ(vid, 0x6E30);
	CHECK_EQ(pid, 0xFEF4);

	uint32_t loc = 0;
	CHECK(parseMacUniqueId("0x14200000046d0825", loc, vid, pid));
	CHECK_EQ(loc, 0x14200000u);
	CHECK_EQ(vid, 0x046D);
	CHECK_EQ(pid, 0x0825);
	CHECK(parseMacUniqueId("0x1100000035640fef4", loc, vid, pid) == false);
	CHECK(parseMacUniqueId("0x11000003564fef4", loc, vid, pid));
	CHECK_EQ(loc, 0x1100000u);
	CHECK_EQ(vid, 0x3564);
	CHECK_EQ(pid, 0xFEF4);
	CHECK(!parseMacUniqueId("CC2B3A1B-0000-1000-8000-0000F0FEFE00", loc, vid, pid));
	CHECK(formatMacUniqueId(0x14200000, 0x3564, 0xFEF4) == "0x142000003564fef4");
}

/* ------------------------------------------------------------------------ */

struct MockLog {
	std::mutex mutex;
	std::vector<std::pair<int32_t, int32_t>> panTilt;
	std::vector<std::pair<int32_t, int32_t>> speeds;
	std::vector<int32_t> zoom;
	std::vector<std::vector<uint8_t>> xuSets;
	std::vector<uint8_t> xuSelectors;
	std::vector<Guid> xuUnits;
	std::atomic<int> opens{0};
	std::atomic<bool> disconnect{false};
	std::atomic<bool> failOpen{false};
	int32_t pan = 0, tilt = 0, zoomValue = 0;
};

class MockDevice : public CameraDevice {
public:
	MockDevice(MockLog &log, bool relative, bool legacyXu) : log_(log), relative_(relative), legacy_(legacyXu) {}

	std::string backendName() const override { return "mock"; }
	bool disconnected() const override { return log_.disconnect.load(); }

	ControlRange queryRange(Control c) override
	{
		ControlRange r;
		switch (c) {
		case Control::Pan:
			r = {true, -468000, 468000, 3600, 0};
			break;
		case Control::Tilt:
			r = {true, -324000, 324000, 3600, 0};
			break;
		case Control::Zoom:
			r = {true, 0, 100, 1, 0};
			break;
		case Control::Brightness:
			r = {true, 0, 100, 1, 50};
			break;
		default:
			break;
		}
		return r;
	}

	bool getControl(Control c, int32_t &v) override
	{
		std::lock_guard<std::mutex> lock(log_.mutex);
		if (c == Control::Pan)
			v = log_.pan;
		else if (c == Control::Tilt)
			v = log_.tilt;
		else if (c == Control::Zoom)
			v = log_.zoomValue;
		else if (c == Control::Brightness)
			v = 50;
		else
			return false;
		return true;
	}

	bool setControl(Control c, int32_t v) override
	{
		if (log_.disconnect)
			return false;
		std::lock_guard<std::mutex> lock(log_.mutex);
		if (c == Control::Zoom) {
			log_.zoomValue = v;
			log_.zoom.push_back(v);
		}
		return true;
	}

	bool setPanTilt(int32_t pan, int32_t tilt) override
	{
		if (log_.disconnect)
			return false;
		std::lock_guard<std::mutex> lock(log_.mutex);
		log_.pan = pan;
		log_.tilt = tilt;
		log_.panTilt.emplace_back(pan, tilt);
		return true;
	}

	RelativeCaps relativeCaps() override
	{
		RelativeCaps caps;
		caps.panTilt = relative_;
		caps.panMaxSpeed = 160;
		caps.tiltMaxSpeed = 120;
		return caps;
	}

	bool setPanTiltSpeed(int32_t p, int32_t t) override
	{
		std::lock_guard<std::mutex> lock(log_.mutex);
		log_.speeds.emplace_back(p, t);
		return true;
	}

	std::vector<ExtensionUnitInfo> extensionUnits() override
	{
		std::vector<ExtensionUnitInfo> units;
		if (legacy_)
			units.push_back({vendor::kLegacyXu, 10, 7});
		units.push_back({vendor::kModernXu, 17, 7});
		return units;
	}

	bool xuQuery(const Guid &unit, uint8_t selector, uint8_t request, uint8_t *data, uint16_t size) override
	{
		std::lock_guard<std::mutex> lock(log_.mutex);
		if (request == uvc::GET_LEN) {
			writeLE(data, 2, 60);
			return true;
		}
		if (request == uvc::GET_CUR) {
			std::memset(data, 0, size);
			return true;
		}
		if (request == uvc::SET_CUR) {
			log_.xuSets.emplace_back(data, data + size);
			log_.xuSelectors.push_back(selector);
			log_.xuUnits.push_back(unit);
			return true;
		}
		return false;
	}

private:
	MockLog &log_;
	bool relative_;
	bool legacy_;
};

static DeviceInfo tinyInfo()
{
	DeviceInfo info;
	info.key = "test:tiny4k";
	info.name = "OBSBOT Tiny 4K";
	info.path = "/dev/video-test";
	info.vendorId = 0x3564;
	info.productId = 0xFEF4;
	return info;
}

static CameraController::DeviceFactory mockFactory(MockLog &log, bool relative, bool legacy)
{
	return [&log, relative, legacy](const DeviceInfo &, std::string &error) -> std::unique_ptr<CameraDevice> {
		if (log.failOpen) {
			error = "mock open failure";
			return nullptr;
		}
		log.opens++;
		log.disconnect = false;
		return std::make_unique<MockDevice>(log, relative, legacy);
	};
}

static void testControllerStepMotion()
{
	printf("controller: step motion, presets, tracking, privacy\n");
	MockLog log;
	CameraSettings settings;
	settings.speed = 100;
	CameraController controller(tinyInfo(), settings, mockFactory(log, false, true));
	controller.start();

	CHECK(waitFor([&] { return controller.state().connected; }));
	CameraState st = controller.state();
	CHECK(st.hasPanTilt());
	CHECK_EQ(st.unitsPerDegree, 3600);
	CHECK(st.protocol == ProtocolFamily::Legacy);
	CHECK(st.trackingAvailable);
	CHECK(st.hdrAvailable);
	CHECK(!st.sleepAvailable);
	CHECK_EQ(st.tracking, 0); /* mock status block reports 0 */
	CHECK(controller.displayName() == "OBSBOT Tiny 4K");

	/* Move right for a while: pan increases monotonically, tilt untouched. */
	controller.startMove(1.0f, 0.0f);
	std::this_thread::sleep_for(300ms);
	controller.stopMove();
	CHECK(waitFor([&] { return !controller.state().moving; }));
	{
		std::lock_guard<std::mutex> lock(log.mutex);
		CHECK(log.panTilt.size() >= 3);
		bool monotonic = true;
		for (size_t i = 1; i < log.panTilt.size(); i++)
			monotonic = monotonic && log.panTilt[i].first >= log.panTilt[i - 1].first;
		CHECK(monotonic);
		CHECK(log.pan > 0);
		CHECK_EQ(log.tilt, 0);
		CHECK_EQ(log.pan % 3600, 0); /* snapped to the camera's resolution */
		/* ~90 deg/s for 0.3s, generous bounds for slow CI machines */
		CHECK(log.pan >= 10 * 3600 && log.pan <= 60 * 3600);
	}
	const size_t movesAfterStop = [&] {
		std::lock_guard<std::mutex> lock(log.mutex);
		return log.panTilt.size();
	}();
	std::this_thread::sleep_for(150ms);
	{
		std::lock_guard<std::mutex> lock(log.mutex);
		CHECK_EQ(log.panTilt.size(), movesAfterStop);
	}

	/* A very short tap still moves the camera. */
	int32_t before = 0;
	{
		std::lock_guard<std::mutex> lock(log.mutex);
		before = log.pan;
	}
	controller.startMove(-1.0f, 0.0f);
	controller.stopMove();
	std::this_thread::sleep_for(50ms);
	controller.startMove(-1.0f, 0.0f);
	std::this_thread::sleep_for(10ms);
	controller.stopMove();
	CHECK(waitFor([&] {
		std::lock_guard<std::mutex> lock(log.mutex);
		return log.pan < before;
	}));

	/* Presets */
	controller.setPanTilt(36000, -18000);
	controller.setZoom(40);
	CHECK(waitFor([&] {
		std::lock_guard<std::mutex> lock(log.mutex);
		return log.pan == 36000 && log.tilt == -18000 && log.zoomValue == 40;
	}));
	controller.savePreset(2, "Desk");
	CHECK(waitFor([&] { return controller.settings().presets[2].valid; }));
	CameraSettings saved = controller.settings();
	CHECK_EQ(saved.presets[2].pan, 36000);
	CHECK_EQ(saved.presets[2].tilt, -18000);
	CHECK_EQ(saved.presets[2].zoom, 40);
	CHECK(saved.presets[2].name == "Desk");

	controller.home();
	controller.setZoom(0);
	CHECK(waitFor([&] {
		std::lock_guard<std::mutex> lock(log.mutex);
		return log.pan == 0 && log.tilt == 0 && log.zoomValue == 0;
	}));
	controller.recallPreset(2);
	CHECK(waitFor([&] {
		std::lock_guard<std::mutex> lock(log.mutex);
		return log.pan == 36000 && log.tilt == -18000 && log.zoomValue == 40;
	}));
	controller.recallPreset(5); /* empty: no-op */
	controller.clearPreset(2);
	CHECK(waitFor([&] { return !controller.settings().presets[2].valid; }));

	/* Out of range values are clamped */
	controller.setPanTilt(10000000, -10000000);
	CHECK(waitFor([&] {
		std::lock_guard<std::mutex> lock(log.mutex);
		return log.pan == 468000 && log.tilt == -324000;
	}));

	/* AI tracking uses the legacy unit, selector 3, 60 bytes */
	controller.setTracking(true);
	CHECK(waitFor([&] { return controller.state().tracking == 1; }));
	{
		std::lock_guard<std::mutex> lock(log.mutex);
		CHECK(!log.xuSets.empty());
		if (!log.xuSets.empty()) {
			CHECK_EQ(log.xuSelectors.back(), 3);
			CHECK(log.xuUnits.back() == vendor::kLegacyXu);
			CHECK_EQ(log.xuSets.back().size(), 60u);
			CHECK_EQ(log.xuSets.back()[0], 1);
		}
	}

	/* A manual move pauses tracking first */
	controller.nudge(0.0f, 1.0f, 5.0);
	CHECK(waitFor([&] {
		std::lock_guard<std::mutex> lock(log.mutex);
		return controller.state().tracking == 0 && log.tilt == -324000 + 5 * 3600;
	}));
	{
		std::lock_guard<std::mutex> lock(log.mutex);
		CHECK_EQ(log.xuSets.back()[0], 0);
		CHECK_EQ(log.tilt, -324000 + 5 * 3600);
	}

	/* Privacy points the camera down and restores the previous position */
	controller.setPanTilt(7200, 3600);
	CHECK(waitFor([&] {
		std::lock_guard<std::mutex> lock(log.mutex);
		return log.pan == 7200 && log.tilt == 3600;
	}));
	controller.setPrivacy(true);
	CHECK(waitFor([&] { return controller.state().privacy; }));
	{
		std::lock_guard<std::mutex> lock(log.mutex);
		CHECK_EQ(log.tilt, -324000);
		CHECK_EQ(log.pan, 7200);
	}
	controller.togglePrivacy();
	CHECK(waitFor([&] { return !controller.state().privacy; }));
	{
		std::lock_guard<std::mutex> lock(log.mutex);
		CHECK_EQ(log.pan, 7200);
		CHECK_EQ(log.tilt, 3600);
	}

	/* Zoom while held increases, stops when released */
	controller.startZoom(1);
	std::this_thread::sleep_for(200ms);
	controller.stopZoom();
	std::this_thread::sleep_for(100ms);
	int32_t zoomAfter = 0;
	{
		std::lock_guard<std::mutex> lock(log.mutex);
		zoomAfter = log.zoomValue;
		CHECK(zoomAfter > 40);
	}
	std::this_thread::sleep_for(100ms);
	{
		std::lock_guard<std::mutex> lock(log.mutex);
		CHECK_EQ(log.zoomValue, zoomAfter);
	}

	/* Disconnect: controller closes and reopens */
	const int opensBefore = log.opens;
	log.disconnect = true;
	controller.setPanTilt(0, 0);
	CHECK(waitFor([&] { return log.opens > opensBefore && controller.state().connected; }, 6000ms));

	/* Physically unplugged */
	DeviceInfo gone = tinyInfo();
	controller.updatePresence(gone, false);
	CHECK(waitFor([&] { return !controller.state().connected && !controller.state().present; }));
	const int opensWhileGone = log.opens;
	std::this_thread::sleep_for(100ms);
	CHECK_EQ(log.opens.load(), opensWhileGone);
	controller.updatePresence(gone, true);
	CHECK(waitFor([&] { return controller.state().connected; }));

	controller.shutdown();
}

static void testControllerSmoothMotion()
{
	printf("controller: speed based motion, modern protocol\n");
	MockLog log;
	CameraSettings settings;
	settings.moveMode = MoveMode::Smooth;
	settings.speed = 100;
	settings.invertPan = true;
	DeviceInfo info = tinyInfo();
	info.productId = 0xFEF8; /* Tiny 2 */
	CameraController controller(info, settings, mockFactory(log, true, false));
	controller.start();
	CHECK(waitFor([&] { return controller.state().connected; }));
	CameraState st = controller.state();
	CHECK(st.activeMoveMode == MoveMode::Smooth);
	CHECK(st.protocol == ProtocolFamily::Modern);
	CHECK(st.sleepAvailable);

	controller.startMove(1.0f, -1.0f);
	CHECK(waitFor([&] {
		std::lock_guard<std::mutex> lock(log.mutex);
		return !log.speeds.empty();
	}));
	controller.stopMove();
	CHECK(waitFor([&] {
		std::lock_guard<std::mutex> lock(log.mutex);
		return log.speeds.size() >= 2 && log.speeds.back() == std::make_pair(0, 0);
	}));
	{
		std::lock_guard<std::mutex> lock(log.mutex);
		/* inverted pan: right becomes negative, full speed */
		CHECK_EQ(log.speeds.front().first, -160);
		CHECK_EQ(log.speeds.front().second, -120);
	}

	controller.setTracking(true);
	CHECK(waitFor([&] { return controller.state().tracking == 1; }));
	{
		std::lock_guard<std::mutex> lock(log.mutex);
		CHECK_EQ(log.xuSelectors.back(), 6);
		CHECK(log.xuUnits.back() == vendor::kModernXu);
		CHECK_EQ(log.xuSets.back()[0], 0x16);
		CHECK_EQ(log.xuSets.back()[2], 0x02);
	}

	controller.setSleep(true);
	CHECK(waitFor([&] { return controller.state().asleep == 1; }));
	{
		std::lock_guard<std::mutex> lock(log.mutex);
		CHECK_EQ(log.xuSelectors.back(), 2);
		CHECK_EQ(log.xuSets.back()[0], 0xAA);
	}

	/* Turning vendor features off */
	controller.setProtocolSetting(ProtocolSetting::Off);
	CHECK(waitFor([&] { return !controller.state().trackingAvailable; }));
	CHECK(!controller.state().hdrAvailable);

	/* Speed setting and factor */
	controller.setSpeed(500);
	CHECK_EQ(controller.settings().speed, 100);
	CHECK(speedFactor(1) > 0.04 && speedFactor(1) < 0.06);
	CHECK(speedFactor(100) > 0.999);
	CHECK(speedFactor(50) < speedFactor(60));

	controller.shutdown();
}

static void testControllerOpenFailure()
{
	printf("controller: open failure and retry\n");
	MockLog log;
	log.failOpen = true;
	CameraController controller(tinyInfo(), CameraSettings{}, mockFactory(log, false, true));
	std::atomic<int> saves{0};
	controller.setSettingsChangedCallback([&] { saves++; });
	controller.start();
	CHECK(waitFor([&] { return !controller.state().error.empty(); }));
	CHECK(!controller.state().connected);
	/* Commands while disconnected are harmless */
	controller.startMove(1.0f, 1.0f);
	controller.setZoom(10);
	controller.recallPreset(0);
	controller.setTracking(true);
	controller.stopMove();
	controller.setNickname("Left camera");
	CHECK(controller.displayName() == "Left camera");
	CHECK(saves.load() >= 1);
	log.failOpen = false;
	CHECK(waitFor([&] { return controller.state().connected; }, 6000ms));
	controller.shutdown();
}

int main()
{
	testGuid();
	testDescriptors();
	testProtocol();
	testDeviceIds();
	testControllerStepMotion();
	testControllerSmoothMotion();
	testControllerOpenFailure();

	printf("\n%d checks, %d failures\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
