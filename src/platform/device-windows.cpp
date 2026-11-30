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

/*
 * Windows backend.
 *
 * Each camera is opened as its own DirectShow filter instance (separate from
 * the one OBS streams from), which is how camera control applications work
 * alongside other apps. Standard controls go through IAMCameraControl /
 * IAMVideoProcAmp, relative pan/tilt and anti-flicker through IKsControl, and
 * UVC extension units are KS topology nodes of type KSNODETYPE_DEV_SPECIFIC
 * whose property set GUID is the extension unit GUID and whose property IDs
 * are the control selectors.
 */

#include "../core/camera-device.hpp"
#include "../core/device-id.hpp"
#include "../core/obsbot-protocol.hpp"

#include <windows.h>
#include <dshow.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <vidcap.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace obsbot {

namespace {

/* GUIDs defined locally so no particular import library is required. */
const GUID kCLSID_SystemDeviceEnum = {0x62BE5D10, 0x60EB, 0x11D0, {0xBD, 0x3B, 0x00, 0xA0, 0xC9, 0x11, 0xCE, 0x86}};
const GUID kCLSID_VideoInputDeviceCategory = {0x860BB310,
					      0x5D01,
					      0x11D0,
					      {0xBD, 0x3B, 0x00, 0xA0, 0xC9, 0x11, 0xCE, 0x86}};
const GUID kIID_ICreateDevEnum = {0x29840822, 0x5B84, 0x11D0, {0xBD, 0x3B, 0x00, 0xA0, 0xC9, 0x11, 0xCE, 0x86}};
const GUID kIID_IBaseFilter = {0x56A86895, 0x0AD4, 0x11CE, {0xB0, 0x3A, 0x00, 0x20, 0xAF, 0x0B, 0xA7, 0x70}};
const GUID kIID_IPropertyBag = {0x55272A00, 0x42CB, 0x11CE, {0x81, 0x35, 0x00, 0xAA, 0x00, 0x4B, 0xB8, 0x51}};
const GUID kIID_IAMCameraControl = {0xC6E13370, 0x30AC, 0x11D0, {0xA1, 0x8C, 0x00, 0xA0, 0xC9, 0x11, 0x89, 0x56}};
const GUID kIID_IAMVideoProcAmp = {0xC6E13360, 0x30AC, 0x11D0, {0xA1, 0x8C, 0x00, 0xA0, 0xC9, 0x11, 0x89, 0x56}};
const GUID kIID_IKsControl = {0x28F54685, 0x06FD, 0x11D2, {0xB2, 0x7A, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96}};
const GUID kIID_IKsTopologyInfo = {0x720D4AC0, 0x7533, 0x11D0, {0xA5, 0xD6, 0x28, 0xDB, 0x04, 0xC1, 0x00, 0x00}};
const GUID kKSNODETYPE_DEV_SPECIFIC = {0x941C7AC0, 0xC559, 0x11D0, {0x8A, 0x2B, 0x00, 0xA0, 0xC9, 0x25, 0x5A, 0xC1}};
const GUID kPROPSETID_VIDCAP_CAMERACONTROL = {0xC6E13370,
					      0x30AC,
					      0x11D0,
					      {0xA1, 0x8C, 0x00, 0xA0, 0xC9, 0x11, 0x89, 0x56}};
const GUID kPROPSETID_VIDCAP_VIDEOPROCAMP = {0xC6E13360,
					     0x30AC,
					     0x11D0,
					     {0xA1, 0x8C, 0x00, 0xA0, 0xC9, 0x11, 0x89, 0x56}};

constexpr ULONG kPanRelativeId = 10;     /* KSPROPERTY_CAMERACONTROL_PAN_RELATIVE */
constexpr ULONG kTiltRelativeId = 11;    /* KSPROPERTY_CAMERACONTROL_TILT_RELATIVE */
constexpr ULONG kPanTiltRelativeId = 17; /* KSPROPERTY_CAMERACONTROL_PANTILT_RELATIVE */
constexpr ULONG kPowerLineId = 13;       /* KSPROPERTY_VIDEOPROCAMP_POWERLINE_FREQUENCY */

constexpr long kFlagAuto = 0x0001;     /* KSPROPERTY_CAMERACONTROL_FLAGS_AUTO */
constexpr long kFlagManual = 0x0002;   /* KSPROPERTY_CAMERACONTROL_FLAGS_MANUAL */
constexpr long kFlagRelative = 0x0010; /* KSPROPERTY_CAMERACONTROL_FLAGS_RELATIVE */

/* Minimal COM smart pointer. */
template<typename T> class Com {
public:
	Com() = default;
	~Com() { reset(); }
	Com(const Com &) = delete;
	Com &operator=(const Com &) = delete;
	Com(Com &&other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
	Com &operator=(Com &&other) noexcept
	{
		if (this != &other) {
			reset();
			ptr_ = other.ptr_;
			other.ptr_ = nullptr;
		}
		return *this;
	}

	void reset()
	{
		if (ptr_) {
			ptr_->Release();
			ptr_ = nullptr;
		}
	}
	T *get() const { return ptr_; }
	T *operator->() const { return ptr_; }
	explicit operator bool() const { return ptr_ != nullptr; }
	T **put()
	{
		reset();
		return &ptr_;
	}
	void **putVoid() { return reinterpret_cast<void **>(put()); }

private:
	T *ptr_ = nullptr;
};

std::string toUtf8(const wchar_t *text)
{
	if (!text || !*text)
		return {};
	const int len = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
	if (len <= 1)
		return {};
	std::string out(static_cast<size_t>(len - 1), '\0');
	WideCharToMultiByte(CP_UTF8, 0, text, -1, &out[0], len, nullptr, nullptr);
	return out;
}

std::string readBagString(IPropertyBag *bag, const wchar_t *name)
{
	VARIANT var;
	VariantInit(&var);
	std::string result;
	if (SUCCEEDED(bag->Read(name, &var, nullptr)) && var.vt == VT_BSTR)
		result = toUtf8(var.bstrVal);
	VariantClear(&var);
	return result;
}

bool isGoneError(HRESULT hr)
{
	return hr == HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED) || hr == HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST) ||
	       hr == HRESULT_FROM_WIN32(ERROR_DEVICE_REMOVED);
}

bool sizeProbeSucceeded(HRESULT hr, ULONG returned)
{
	return hr == HRESULT_FROM_WIN32(ERROR_MORE_DATA) || hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) ||
	       (SUCCEEDED(hr) && returned > 0);
}

struct MonikerEntry {
	Com<IMoniker> moniker;
	std::string name;
	std::string path;
};

std::vector<MonikerEntry> listVideoMonikers()
{
	std::vector<MonikerEntry> entries;

	Com<ICreateDevEnum> devEnum;
	if (FAILED(CoCreateInstance(kCLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER, kIID_ICreateDevEnum,
				    devEnum.putVoid())))
		return entries;

	Com<IEnumMoniker> enumMoniker;
	if (devEnum->CreateClassEnumerator(kCLSID_VideoInputDeviceCategory, enumMoniker.put(), 0) != S_OK)
		return entries;

	for (;;) {
		MonikerEntry entry;
		if (enumMoniker->Next(1, entry.moniker.put(), nullptr) != S_OK)
			break;

		Com<IPropertyBag> bag;
		if (FAILED(entry.moniker->BindToStorage(nullptr, nullptr, kIID_IPropertyBag, bag.putVoid())))
			continue;

		entry.name = readBagString(bag.get(), L"FriendlyName");
		entry.path = readBagString(bag.get(), L"DevicePath");
		/* Software cameras (OBS Virtual Camera...) have no device path. */
		if (entry.path.empty())
			continue;
		entries.push_back(std::move(entry));
	}
	return entries;
}

std::string locationFromPath(const std::string &path)
{
	/* \\?\usb#vid_6e30&pid_fef4&mi_00#7&2a5c3b0f&0&0000#{65e8773d-...}\global */
	const size_t first = path.find('#');
	if (first == std::string::npos)
		return path;
	const size_t second = path.find('#', first + 1);
	if (second == std::string::npos)
		return path;
	const size_t third = path.find('#', second + 1);
	return path.substr(second + 1, third == std::string::npos ? std::string::npos : third - second - 1);
}

bool cameraControlProperty(Control control, long &prop)
{
	switch (control) {
	case Control::Pan:
		prop = CameraControl_Pan;
		return true;
	case Control::Tilt:
		prop = CameraControl_Tilt;
		return true;
	case Control::Zoom:
		prop = CameraControl_Zoom;
		return true;
	case Control::Focus:
	case Control::AutoFocus:
		prop = CameraControl_Focus;
		return true;
	default:
		return false;
	}
}

bool videoProcAmpProperty(Control control, long &prop)
{
	switch (control) {
	case Control::Brightness:
		prop = VideoProcAmp_Brightness;
		return true;
	case Control::Contrast:
		prop = VideoProcAmp_Contrast;
		return true;
	case Control::Hue:
		prop = VideoProcAmp_Hue;
		return true;
	case Control::Saturation:
		prop = VideoProcAmp_Saturation;
		return true;
	case Control::Sharpness:
		prop = VideoProcAmp_Sharpness;
		return true;
	case Control::WhiteBalance:
	case Control::AutoWhiteBalance:
		prop = VideoProcAmp_WhiteBalance;
		return true;
	case Control::BacklightCompensation:
		prop = VideoProcAmp_BacklightCompensation;
		return true;
	case Control::Gain:
		prop = VideoProcAmp_Gain;
		return true;
	default:
		return false;
	}
}

bool isAutoToggle(Control control)
{
	return control == Control::AutoFocus || control == Control::AutoWhiteBalance;
}

class WindowsCameraDevice final : public CameraDevice {
public:
	WindowsCameraDevice(Com<IBaseFilter> filter) : filter_(std::move(filter))
	{
		filter_->QueryInterface(kIID_IAMCameraControl, camera_.putVoid());
		filter_->QueryInterface(kIID_IAMVideoProcAmp, procAmp_.putVoid());
		filter_->QueryInterface(kIID_IKsControl, ks_.putVoid());
		filter_->QueryInterface(kIID_IKsTopologyInfo, topology_.putVoid());
		discoverExtensionUnits();
	}

	std::string backendName() const override { return "DirectShow"; }
	bool disconnected() const override { return disconnected_; }

	ControlRange queryRange(Control control) override
	{
		ControlRange range;
		long prop = 0, min = 0, max = 0, step = 0, def = 0, caps = 0;
		HRESULT hr = E_NOTIMPL;

		if (camera_ && cameraControlProperty(control, prop))
			hr = camera_->GetRange(prop, &min, &max, &step, &def, &caps);
		else if (procAmp_ && videoProcAmpProperty(control, prop))
			hr = procAmp_->GetRange(prop, &min, &max, &step, &def, &caps);
		else if (control == Control::PowerLineFrequency)
			return powerLineRange();

		if (FAILED(hr)) {
			note(hr);
			return range;
		}

		if (isAutoToggle(control)) {
			if (!(caps & kFlagAuto))
				return range;
			range.supported = true;
			range.min = 0;
			range.max = 1;
			range.step = 1;
			range.def = 1;
			return range;
		}

		range.supported = true;
		range.min = min;
		range.max = max;
		range.step = step > 0 ? step : 1;
		range.def = def;
		return range;
	}

	bool getControl(Control control, int32_t &value) override
	{
		long prop = 0, v = 0, flags = 0;
		HRESULT hr = E_NOTIMPL;

		if (camera_ && cameraControlProperty(control, prop))
			hr = camera_->Get(prop, &v, &flags);
		else if (procAmp_ && videoProcAmpProperty(control, prop))
			hr = procAmp_->Get(prop, &v, &flags);
		else if (control == Control::PowerLineFrequency)
			return getPowerLine(value);

		if (FAILED(hr)) {
			note(hr);
			return false;
		}
		value = isAutoToggle(control) ? ((flags & kFlagAuto) ? 1 : 0) : v;
		return true;
	}

	bool setControl(Control control, int32_t value) override
	{
		long prop = 0;
		HRESULT hr = E_NOTIMPL;

		if (camera_ && cameraControlProperty(control, prop)) {
			if (isAutoToggle(control)) {
				long current = 0, flags = 0;
				hr = camera_->Get(prop, &current, &flags);
				if (SUCCEEDED(hr))
					hr = camera_->Set(prop, current, value ? kFlagAuto : kFlagManual);
			} else {
				hr = camera_->Set(prop, value, kFlagManual);
			}
		} else if (procAmp_ && videoProcAmpProperty(control, prop)) {
			if (isAutoToggle(control)) {
				long current = 0, flags = 0;
				hr = procAmp_->Get(prop, &current, &flags);
				if (SUCCEEDED(hr))
					hr = procAmp_->Set(prop, current, value ? kFlagAuto : kFlagManual);
			} else {
				hr = procAmp_->Set(prop, value, kFlagManual);
			}
		} else if (control == Control::PowerLineFrequency) {
			return setPowerLine(value);
		}

		if (FAILED(hr)) {
			note(hr);
			return false;
		}
		return true;
	}

	bool setPanTilt(int32_t pan, int32_t tilt) override
	{
		const bool panOk = setControl(Control::Pan, pan);
		const bool tiltOk = setControl(Control::Tilt, tilt);
		return panOk && tiltOk;
	}

	RelativeCaps relativeCaps() override
	{
		if (relativeQueried_)
			return relative_;
		relativeQueried_ = true;

		int32_t panMin = 0, panMax = 0, tiltMin = 0, tiltMax = 0;
		if (!basicSupportRange(kPROPSETID_VIDCAP_CAMERACONTROL, kPanRelativeId, panMin, panMax) ||
		    !basicSupportRange(kPROPSETID_VIDCAP_CAMERACONTROL, kTiltRelativeId, tiltMin, tiltMax))
			return relative_;

		const int32_t panSpeed = (std::max)(panMax, -panMin);
		const int32_t tiltSpeed = (std::max)(tiltMax, -tiltMin);
		if (panSpeed <= 0 || tiltSpeed <= 0)
			return relative_;

		relative_.panTilt = true;
		relative_.panMaxSpeed = panSpeed;
		relative_.tiltMaxSpeed = tiltSpeed;
		return relative_;
	}

	bool setPanTiltSpeed(int32_t panSpeed, int32_t tiltSpeed) override
	{
		if (!ks_)
			return false;

		/* Prefer the combined property so diagonal moves are a single request. */
		if (usePanTiltRelative_) {
			KSPROPERTY_CAMERACONTROL_S2 s2{};
			s2.Property.Set = kPROPSETID_VIDCAP_CAMERACONTROL;
			s2.Property.Id = kPanTiltRelativeId;
			s2.Property.Flags = KSPROPERTY_TYPE_SET;
			s2.Value1 = panSpeed;
			s2.Value2 = tiltSpeed;
			s2.Flags = kFlagRelative | kFlagManual;
			ULONG returned = 0;
			HRESULT hr = ks_->KsProperty(&s2.Property, sizeof(s2), &s2, sizeof(s2), &returned);
			if (SUCCEEDED(hr))
				return true;
			note(hr);
			if (disconnected_)
				return false;
			usePanTiltRelative_ = false;
		}

		const bool panOk = setRelative(kPanRelativeId, panSpeed);
		const bool tiltOk = setRelative(kTiltRelativeId, tiltSpeed);
		return panOk && tiltOk;
	}

	std::vector<ExtensionUnitInfo> extensionUnits() override { return units_; }

	bool xuQuery(const Guid &unit, uint8_t selector, uint8_t request, uint8_t *data, uint16_t size) override
	{
		if (!ks_)
			return false;

		const ExtensionUnitInfo *xu = nullptr;
		for (const auto &u : units_) {
			if (u.guid == unit)
				xu = &u;
		}
		if (!xu)
			return false;

		KSP_NODE node{};
		std::memcpy(&node.Property.Set, unit.bytes.data(), sizeof(GUID));
		node.Property.Id = selector;
		node.NodeId = xu->id;
		ULONG returned = 0;
		HRESULT hr;

		switch (request) {
		case uvc::SET_CUR:
			node.Property.Flags = KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_TOPOLOGY;
			hr = ks_->KsProperty(&node.Property, sizeof(node), data, size, &returned);
			break;
		case uvc::GET_CUR:
			node.Property.Flags = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_TOPOLOGY;
			hr = ks_->KsProperty(&node.Property, sizeof(node), data, size, &returned);
			break;
		case uvc::GET_LEN:
			if (size < 2)
				return false;
			node.Property.Flags = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_TOPOLOGY;
			hr = ks_->KsProperty(&node.Property, sizeof(node), nullptr, 0, &returned);
			if (!sizeProbeSucceeded(hr, returned)) {
				note(hr);
				return false;
			}
			writeLE(data, 2, returned);
			return true;
		default:
			return false;
		}

		if (FAILED(hr)) {
			note(hr);
			return false;
		}
		return true;
	}

private:
	void note(HRESULT hr)
	{
		if (isGoneError(hr))
			disconnected_ = true;
	}

	bool basicSupportRange(const GUID &set, ULONG id, int32_t &min, int32_t &max)
	{
		if (!ks_)
			return false;

		KSPROPERTY_CAMERACONTROL_S request{};
		request.Property.Set = set;
		request.Property.Id = id;
		request.Property.Flags = KSPROPERTY_TYPE_BASICSUPPORT;

		struct {
			KSPROPERTY_DESCRIPTION description;
			KSPROPERTY_MEMBERSHEADER header;
			KSPROPERTY_STEPPING_LONG stepping;
		} info{};

		ULONG returned = 0;
		HRESULT hr = ks_->KsProperty(&request.Property, sizeof(request), &info, sizeof(info), &returned);
		if (FAILED(hr)) {
			note(hr);
			return false;
		}
		if (returned < sizeof(info) || info.header.MembersCount == 0)
			return false;

		min = info.stepping.Bounds.SignedMinimum;
		max = info.stepping.Bounds.SignedMaximum;
		return true;
	}

	bool setRelative(ULONG id, int32_t speed)
	{
		KSPROPERTY_CAMERACONTROL_S s{};
		s.Property.Set = kPROPSETID_VIDCAP_CAMERACONTROL;
		s.Property.Id = id;
		s.Property.Flags = KSPROPERTY_TYPE_SET;
		s.Value = speed;
		s.Flags = kFlagRelative | kFlagManual;
		ULONG returned = 0;
		HRESULT hr = ks_->KsProperty(&s.Property, sizeof(s), &s, sizeof(s), &returned);
		if (FAILED(hr)) {
			note(hr);
			return false;
		}
		return true;
	}

	ControlRange powerLineRange()
	{
		ControlRange range;
		int32_t value = 0;
		if (!getPowerLine(value))
			return range;
		range.supported = true;
		range.min = 0;
		range.max = value > 2 ? 3 : 2;
		range.step = 1;
		range.def = value;
		return range;
	}

	bool getPowerLine(int32_t &value)
	{
		if (!ks_)
			return false;
		KSPROPERTY_VIDEOPROCAMP_S s{};
		s.Property.Set = kPROPSETID_VIDCAP_VIDEOPROCAMP;
		s.Property.Id = kPowerLineId;
		s.Property.Flags = KSPROPERTY_TYPE_GET;
		ULONG returned = 0;
		HRESULT hr = ks_->KsProperty(&s.Property, sizeof(s), &s, sizeof(s), &returned);
		if (FAILED(hr)) {
			note(hr);
			return false;
		}
		value = s.Value;
		return true;
	}

	bool setPowerLine(int32_t value)
	{
		if (!ks_)
			return false;
		KSPROPERTY_VIDEOPROCAMP_S s{};
		s.Property.Set = kPROPSETID_VIDCAP_VIDEOPROCAMP;
		s.Property.Id = kPowerLineId;
		s.Property.Flags = KSPROPERTY_TYPE_SET;
		s.Value = value;
		s.Flags = kFlagManual;
		ULONG returned = 0;
		HRESULT hr = ks_->KsProperty(&s.Property, sizeof(s), &s, sizeof(s), &returned);
		if (FAILED(hr)) {
			note(hr);
			return false;
		}
		return true;
	}

	bool nodeSupportsSet(DWORD nodeId, const Guid &guid)
	{
		KSP_NODE node{};
		std::memcpy(&node.Property.Set, guid.bytes.data(), sizeof(GUID));
		node.NodeId = nodeId;
		ULONG returned = 0;

		node.Property.Id = 0;
		node.Property.Flags = KSPROPERTY_TYPE_SETSUPPORT | KSPROPERTY_TYPE_TOPOLOGY;
		if (SUCCEEDED(ks_->KsProperty(&node.Property, sizeof(node), nullptr, 0, &returned)))
			return true;

		/* Fall back to asking for the size of the first few controls. */
		for (ULONG selector = 1; selector <= 8; selector++) {
			node.Property.Id = selector;
			node.Property.Flags = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_TOPOLOGY;
			returned = 0;
			HRESULT hr = ks_->KsProperty(&node.Property, sizeof(node), nullptr, 0, &returned);
			if (sizeProbeSucceeded(hr, returned))
				return true;
		}
		return false;
	}

	void discoverExtensionUnits()
	{
		if (!ks_ || !topology_)
			return;

		DWORD numNodes = 0;
		if (FAILED(topology_->get_NumNodes(&numNodes)))
			return;

		const Guid known[] = {vendor::kLegacyXu, vendor::kModernXu};
		for (DWORD node = 0; node < numNodes; node++) {
			GUID type;
			if (FAILED(topology_->get_NodeType(node, &type)) || type != kKSNODETYPE_DEV_SPECIFIC)
				continue;
			for (const Guid &guid : known) {
				bool already = false;
				for (const auto &u : units_)
					already = already || u.guid == guid;
				if (!already && nodeSupportsSet(node, guid))
					units_.push_back({guid, node, 0});
			}
		}
	}

	Com<IBaseFilter> filter_;
	Com<IAMCameraControl> camera_;
	Com<IAMVideoProcAmp> procAmp_;
	Com<IKsControl> ks_;
	Com<IKsTopologyInfo> topology_;
	std::vector<ExtensionUnitInfo> units_;
	bool disconnected_ = false;
	bool relativeQueried_ = false;
	bool usePanTiltRelative_ = true;
	RelativeCaps relative_;
};

} // namespace

std::vector<DeviceInfo> enumerateDevices()
{
	std::vector<DeviceInfo> devices;
	for (auto &entry : listVideoMonikers()) {
		DeviceInfo info;
		info.name = entry.name;
		info.path = entry.path;
		info.location = locationFromPath(entry.path);
		parseVidPidFromPath(entry.path, info.vendorId, info.productId);
		info.key = "dshow:" + asciiLower(entry.path);
		devices.push_back(std::move(info));
	}
	return devices;
}

std::unique_ptr<CameraDevice> openDevice(const DeviceInfo &info, std::string &error)
{
	const std::string wanted = asciiLower(info.path);
	for (auto &entry : listVideoMonikers()) {
		if (asciiLower(entry.path) != wanted)
			continue;

		Com<IBaseFilter> filter;
		HRESULT hr = entry.moniker->BindToObject(nullptr, nullptr, kIID_IBaseFilter, filter.putVoid());
		if (FAILED(hr) || !filter) {
			char buf[64];
			snprintf(buf, sizeof(buf), "BindToObject failed (0x%08lx)", static_cast<unsigned long>(hr));
			error = buf;
			return nullptr;
		}
		return std::make_unique<WindowsCameraDevice>(std::move(filter));
	}
	error = "device not found";
	return nullptr;
}

PlatformThreadScope::PlatformThreadScope()
{
	const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	/* S_FALSE means COM was already initialized on this thread: still balance it. */
	initialized_ = SUCCEEDED(hr);
}

PlatformThreadScope::~PlatformThreadScope()
{
	if (initialized_)
		CoUninitialize();
}

} // namespace obsbot
