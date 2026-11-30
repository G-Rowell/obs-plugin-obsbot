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
 * macOS backend.
 *
 * macOS has no public camera control API, so UVC class requests are sent
 * directly on the camera's default control pipe through IOKit (the same
 * approach used by tools like uvc-util). Class requests do not require the
 * device to be opened exclusively, so this works while AVFoundation (OBS'
 * capture source) streams from the camera.
 */

#include "../core/camera-device.hpp"
#include "../core/device-id.hpp"
#include "../core/uvc-descriptors.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/usb/IOUSBLib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace obsbot {

namespace {

using UsbDevice = IOUSBDeviceInterface182;

bool readNumber(io_registry_entry_t entry, const char *key, uint64_t &out)
{
	CFStringRef cfKey = CFStringCreateWithCString(kCFAllocatorDefault, key, kCFStringEncodingUTF8);
	CFTypeRef ref = IORegistryEntryCreateCFProperty(entry, cfKey, kCFAllocatorDefault, 0);
	CFRelease(cfKey);
	if (!ref)
		return false;
	bool ok = false;
	if (CFGetTypeID(ref) == CFNumberGetTypeID()) {
		int64_t value = 0;
		ok = CFNumberGetValue(static_cast<CFNumberRef>(ref), kCFNumberSInt64Type, &value);
		out = static_cast<uint64_t>(value);
	}
	CFRelease(ref);
	return ok;
}

std::string readString(io_registry_entry_t entry, const char *key)
{
	CFStringRef cfKey = CFStringCreateWithCString(kCFAllocatorDefault, key, kCFStringEncodingUTF8);
	CFTypeRef ref = IORegistryEntryCreateCFProperty(entry, cfKey, kCFAllocatorDefault, 0);
	CFRelease(cfKey);
	if (!ref)
		return {};
	std::string result;
	if (CFGetTypeID(ref) == CFStringGetTypeID()) {
		char buf[256];
		if (CFStringGetCString(static_cast<CFStringRef>(ref), buf, sizeof(buf), kCFStringEncodingUTF8))
			result = buf;
	}
	CFRelease(ref);
	return result;
}

struct UsbCamera {
	io_service_t device = IO_OBJECT_NULL; /* retained, caller releases */
	uint32_t locationId = 0;
	uint8_t interfaceNumber = 0;
	DeviceInfo info;
};

/* Every USB device that has a UVC VideoControl interface. */
std::vector<UsbCamera> listUsbCameras()
{
	std::vector<UsbCamera> cameras;
	std::set<uint32_t> seen;

	for (const char *className : {"IOUSBHostInterface", "IOUSBInterface"}) {
		io_iterator_t iter = IO_OBJECT_NULL;
		if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching(className), &iter) !=
		    KERN_SUCCESS)
			continue;

		while (io_service_t iface = IOIteratorNext(iter)) {
			uint64_t cls = 0, subclass = 0, number = 0;
			const bool isVideoControl = readNumber(iface, "bInterfaceClass", cls) &&
						    readNumber(iface, "bInterfaceSubClass", subclass) &&
						    cls == uvc::CC_VIDEO && subclass == uvc::SC_VIDEOCONTROL;
			readNumber(iface, "bInterfaceNumber", number);

			io_registry_entry_t parent = IO_OBJECT_NULL;
			if (isVideoControl &&
			    IORegistryEntryGetParentEntry(iface, kIOServicePlane, &parent) == KERN_SUCCESS) {
				uint64_t vid = 0, pid = 0, location = 0;
				readNumber(parent, "idVendor", vid);
				readNumber(parent, "idProduct", pid);
				readNumber(parent, "locationID", location);

				if (seen.insert(static_cast<uint32_t>(location)).second) {
					UsbCamera cam;
					cam.device = parent;
					cam.locationId = static_cast<uint32_t>(location);
					cam.interfaceNumber = static_cast<uint8_t>(number);
					cam.info.vendorId = static_cast<uint16_t>(vid);
					cam.info.productId = static_cast<uint16_t>(pid);
					cam.info.name = readString(parent, "USB Product Name");
					if (cam.info.name.empty())
						cam.info.name = readString(parent, "kUSBProductString");
					cam.info.serial = readString(parent, "USB Serial Number");
					cam.info.path = formatMacUniqueId(cam.locationId, cam.info.vendorId,
									  cam.info.productId);
					char location_text[48];
					snprintf(location_text, sizeof(location_text), "USB location 0x%08x",
						 cam.locationId);
					cam.info.location = location_text;
					cam.info.key = "mac:" + cam.info.path;
					cameras.push_back(cam);
					parent = IO_OBJECT_NULL; /* ownership moved */
				}
			}
			if (parent != IO_OBJECT_NULL)
				IOObjectRelease(parent);
			IOObjectRelease(iface);
		}
		IOObjectRelease(iter);
		if (!cameras.empty())
			break;
	}
	return cameras;
}

void releaseCameras(std::vector<UsbCamera> &cameras)
{
	for (auto &cam : cameras) {
		if (cam.device != IO_OBJECT_NULL)
			IOObjectRelease(cam.device);
		cam.device = IO_OBJECT_NULL;
	}
}

class MacCameraDevice final : public CameraDevice {
public:
	MacCameraDevice(UsbDevice **device, uint8_t interfaceNumber) : dev_(device), interface_(interfaceNumber)
	{
		IOUSBConfigurationDescriptorPtr config = nullptr;
		if ((*dev_)->GetConfigurationDescriptorPtr(dev_, 0, &config) == kIOReturnSuccess && config) {
			const uint16_t total = USBToHostWord(config->wTotalLength);
			const auto *bytes = reinterpret_cast<const uint8_t *>(config);
			for (auto &vc : parseVideoControlInterfaces(bytes, total)) {
				if (vc.interfaceNumber == interface_) {
					topology_ = vc;
					break;
				}
			}
		}
	}

	~MacCameraDevice() override
	{
		if (opened_)
			(*dev_)->USBDeviceClose(dev_);
		(*dev_)->Release(dev_);
	}

	std::string backendName() const override { return "IOKit"; }
	bool disconnected() const override { return disconnected_; }

	ControlRange queryRange(Control control) override
	{
		ControlRange range;
		const UvcControlDef &def = uvcControlDef(control);
		const uint8_t unit = unitFor(def.entity);
		if (!unit)
			return range;

		uint8_t info = 0;
		if (!request(uvc::GET_INFO, def.selector, unit, &info, 1) || !(info & 0x01))
			return range;

		uint8_t buf[8] = {};
		if (def.isBoolean || control == Control::PowerLineFrequency) {
			range.supported = true;
			range.min = 0;
			range.max = def.isBoolean ? 1 : 2;
			range.step = 1;
			if (request(uvc::GET_DEF, def.selector, unit, buf, def.size))
				range.def = extract(def, buf);
			if (!def.isBoolean && request(uvc::GET_MAX, def.selector, unit, buf, def.size))
				range.max = std::max<int32_t>(extract(def, buf), 2);
			return range;
		}

		if (!request(uvc::GET_MIN, def.selector, unit, buf, def.size))
			return range;
		range.min = extract(def, buf);
		if (!request(uvc::GET_MAX, def.selector, unit, buf, def.size))
			return range;
		range.max = extract(def, buf);
		range.step = request(uvc::GET_RES, def.selector, unit, buf, def.size) ? extract(def, buf) : 1;
		if (range.step <= 0)
			range.step = 1;
		range.def = request(uvc::GET_DEF, def.selector, unit, buf, def.size) ? extract(def, buf) : range.min;
		range.supported = range.max >= range.min;
		return range;
	}

	bool getControl(Control control, int32_t &value) override
	{
		const UvcControlDef &def = uvcControlDef(control);
		const uint8_t unit = unitFor(def.entity);
		uint8_t buf[8] = {};
		if (!unit || !request(uvc::GET_CUR, def.selector, unit, buf, def.size))
			return false;
		value = extract(def, buf);
		return true;
	}

	bool setControl(Control control, int32_t value) override
	{
		const UvcControlDef &def = uvcControlDef(control);
		const uint8_t unit = unitFor(def.entity);
		if (!unit)
			return false;

		uint8_t buf[8] = {};
		if (def.width != def.size && !request(uvc::GET_CUR, def.selector, unit, buf, def.size))
			return false;
		writeLE(buf + def.offset, def.width, static_cast<uint32_t>(value));
		return request(uvc::SET_CUR, def.selector, unit, buf, def.size);
	}

	bool setPanTilt(int32_t pan, int32_t tilt) override
	{
		const uint8_t unit = topology_.cameraTerminalId;
		if (!unit)
			return false;
		uint8_t buf[8];
		writeLE(buf, 4, static_cast<uint32_t>(pan));
		writeLE(buf + 4, 4, static_cast<uint32_t>(tilt));
		return request(uvc::SET_CUR, uvc::CT_PANTILT_ABSOLUTE, unit, buf, sizeof(buf));
	}

	RelativeCaps relativeCaps() override
	{
		if (relativeQueried_)
			return relative_;
		relativeQueried_ = true;

		const uint8_t unit = topology_.cameraTerminalId;
		uint8_t info = 0;
		uint8_t max[4] = {};
		if (!unit || !request(uvc::GET_INFO, uvc::CT_PANTILT_RELATIVE, unit, &info, 1) || !(info & 0x02) ||
		    !request(uvc::GET_MAX, uvc::CT_PANTILT_RELATIVE, unit, max, sizeof(max)))
			return relative_;

		/* bPanRelative, bPanSpeed, bTiltRelative, bTiltSpeed */
		if (max[1] == 0 || max[3] == 0)
			return relative_;
		relative_.panTilt = true;
		relative_.panMaxSpeed = max[1];
		relative_.tiltMaxSpeed = max[3];
		return relative_;
	}

	bool setPanTiltSpeed(int32_t panSpeed, int32_t tiltSpeed) override
	{
		const uint8_t unit = topology_.cameraTerminalId;
		if (!unit)
			return false;
		auto direction = [](int32_t speed) -> uint8_t {
			return speed == 0 ? 0x00 : (speed > 0 ? 0x01 : 0xFF);
		};
		auto magnitude = [](int32_t speed) -> uint8_t {
			return static_cast<uint8_t>(std::min<int32_t>(std::abs(speed), 0xFF));
		};
		uint8_t buf[4] = {direction(panSpeed), magnitude(panSpeed), direction(tiltSpeed), magnitude(tiltSpeed)};
		return request(uvc::SET_CUR, uvc::CT_PANTILT_RELATIVE, unit, buf, sizeof(buf));
	}

	std::vector<ExtensionUnitInfo> extensionUnits() override
	{
		std::vector<ExtensionUnitInfo> units;
		for (const auto &xu : topology_.extensionUnits)
			units.push_back({xu.guid, xu.unitId, xu.numControls});
		return units;
	}

	bool xuQuery(const Guid &unit, uint8_t selector, uint8_t req, uint8_t *data, uint16_t size) override
	{
		const ExtensionUnitDesc *xu = topology_.findExtensionUnit(unit);
		if (!xu)
			return false;
		return request(req, selector, xu->unitId, data, size);
	}

private:
	uint8_t unitFor(UvcEntity entity) const
	{
		return entity == UvcEntity::CameraTerminal ? topology_.cameraTerminalId : topology_.processingUnitId;
	}

	static int32_t extract(const UvcControlDef &def, const uint8_t *buf)
	{
		if (def.isSigned)
			return readSignedLE(buf + def.offset, def.width);
		return static_cast<int32_t>(readLE(buf + def.offset, def.width));
	}

	bool request(uint8_t req, uint8_t selector, uint8_t unit, void *data, uint16_t size)
	{
		IOUSBDevRequestTO r{};
		const bool in = req != uvc::SET_CUR;
		r.bmRequestType = USBmakebmRequestType(in ? kUSBIn : kUSBOut, kUSBClass, kUSBInterface);
		r.bRequest = req;
		r.wValue = static_cast<UInt16>(selector << 8);
		r.wIndex = static_cast<UInt16>((unit << 8) | interface_);
		r.wLength = size;
		r.pData = data;
		r.noDataTimeout = 1000;
		r.completionTimeout = 1000;

		IOReturn kr = (*dev_)->DeviceRequestTO(dev_, &r);
		if (kr == kIOReturnNotOpen && !triedOpen_) {
			triedOpen_ = true;
			if ((*dev_)->USBDeviceOpen(dev_) == kIOReturnSuccess) {
				opened_ = true;
				kr = (*dev_)->DeviceRequestTO(dev_, &r);
			}
		}
		if (kr == kIOReturnNoDevice || kr == kIOReturnNotAttached || kr == kIOReturnNotResponding)
			disconnected_ = true;
		return kr == kIOReturnSuccess;
	}

	UsbDevice **dev_ = nullptr;
	uint8_t interface_ = 0;
	VideoControlTopology topology_;
	bool disconnected_ = false;
	bool triedOpen_ = false;
	bool opened_ = false;
	bool relativeQueried_ = false;
	RelativeCaps relative_;
};

} // namespace

std::vector<DeviceInfo> enumerateDevices()
{
	std::vector<UsbCamera> cameras = listUsbCameras();
	std::vector<DeviceInfo> devices;
	for (const auto &cam : cameras)
		devices.push_back(cam.info);
	releaseCameras(cameras);
	return devices;
}

std::unique_ptr<CameraDevice> openDevice(const DeviceInfo &info, std::string &error)
{
	uint32_t location = 0;
	uint16_t vid = 0, pid = 0;
	if (!parseMacUniqueId(info.path, location, vid, pid)) {
		error = "invalid device id";
		return nullptr;
	}

	std::vector<UsbCamera> cameras = listUsbCameras();
	std::unique_ptr<CameraDevice> result;
	error = "device not found";

	for (auto &cam : cameras) {
		if (cam.locationId != location)
			continue;

		IOCFPlugInInterface **plugin = nullptr;
		SInt32 score = 0;
		kern_return_t kr = IOCreatePlugInInterfaceForService(cam.device, kIOUSBDeviceUserClientTypeID,
								     kIOCFPlugInInterfaceID, &plugin, &score);
		if (kr != KERN_SUCCESS || !plugin) {
			error = "cannot create USB plug-in interface";
			break;
		}

		UsbDevice **dev = nullptr;
		HRESULT hr = (*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID182),
						       reinterpret_cast<LPVOID *>(&dev));
		IODestroyPlugInInterface(plugin);
		if (hr != S_OK || !dev) {
			error = "cannot get USB device interface";
			break;
		}

		result = std::make_unique<MacCameraDevice>(dev, cam.interfaceNumber);
		error.clear();
		break;
	}

	releaseCameras(cameras);
	return result;
}

PlatformThreadScope::PlatformThreadScope() {}
PlatformThreadScope::~PlatformThreadScope() {}

} // namespace obsbot
