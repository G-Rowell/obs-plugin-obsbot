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
 * Linux backend: standard controls through V4L2, vendor extension units
 * through the uvcvideo UVCIOC_CTRL_QUERY ioctl. Both work while another
 * application (OBS' own V4L2 source) is streaming from the same device.
 */

#include "../core/camera-device.hpp"
#include "../core/uvc-descriptors.hpp"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>

#include <dirent.h>
#include <fcntl.h>
#include <linux/uvcvideo.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace obsbot {

namespace {

int xioctl(int fd, unsigned long request, void *arg)
{
	int r;
	do {
		r = ioctl(fd, request, arg);
	} while (r == -1 && errno == EINTR);
	return r;
}

std::string readFileLine(const std::string &path)
{
	std::ifstream in(path);
	std::string line;
	if (in)
		std::getline(in, line);
	while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' '))
		line.pop_back();
	return line;
}

std::vector<uint8_t> readFileBinary(const std::string &path)
{
	std::ifstream in(path, std::ios::binary);
	if (!in)
		return {};
	return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::string realPath(const std::string &path)
{
	char resolved[PATH_MAX];
	if (!realpath(path.c_str(), resolved))
		return {};
	return resolved;
}

std::string parentDir(const std::string &path)
{
	const size_t slash = path.find_last_of('/');
	if (slash == std::string::npos || slash == 0)
		return {};
	return path.substr(0, slash);
}

uint32_t v4l2Id(Control control)
{
	switch (control) {
	case Control::Pan:
		return V4L2_CID_PAN_ABSOLUTE;
	case Control::Tilt:
		return V4L2_CID_TILT_ABSOLUTE;
	case Control::Zoom:
		return V4L2_CID_ZOOM_ABSOLUTE;
	case Control::Focus:
		return V4L2_CID_FOCUS_ABSOLUTE;
	case Control::AutoFocus:
		return V4L2_CID_FOCUS_AUTO;
	case Control::WhiteBalance:
		return V4L2_CID_WHITE_BALANCE_TEMPERATURE;
	case Control::AutoWhiteBalance:
		return V4L2_CID_AUTO_WHITE_BALANCE;
	case Control::Brightness:
		return V4L2_CID_BRIGHTNESS;
	case Control::Contrast:
		return V4L2_CID_CONTRAST;
	case Control::Saturation:
		return V4L2_CID_SATURATION;
	case Control::Sharpness:
		return V4L2_CID_SHARPNESS;
	case Control::Hue:
		return V4L2_CID_HUE;
	case Control::Gain:
		return V4L2_CID_GAIN;
	case Control::BacklightCompensation:
		return V4L2_CID_BACKLIGHT_COMPENSATION;
	case Control::PowerLineFrequency:
		return V4L2_CID_POWER_LINE_FREQUENCY;
	case Control::Count:
		break;
	}
	return 0;
}

/* USB details of a /dev/videoN node, gathered from sysfs. */
struct SysfsInfo {
	bool isUsb = false;
	uint16_t vendorId = 0;
	uint16_t productId = 0;
	std::string serial;
	std::string usbDeviceDir;
	int interfaceNumber = -1;
};

SysfsInfo readSysfsInfo(const std::string &nodeName)
{
	SysfsInfo info;
	const std::string interfaceDir = realPath("/sys/class/video4linux/" + nodeName + "/device");
	if (interfaceDir.empty())
		return info;

	const std::string usbDir = parentDir(interfaceDir);
	const std::string vid = readFileLine(usbDir + "/idVendor");
	const std::string pid = readFileLine(usbDir + "/idProduct");
	if (vid.empty() || pid.empty())
		return info;

	info.isUsb = true;
	info.vendorId = static_cast<uint16_t>(strtoul(vid.c_str(), nullptr, 16));
	info.productId = static_cast<uint16_t>(strtoul(pid.c_str(), nullptr, 16));
	info.serial = readFileLine(usbDir + "/serial");
	info.usbDeviceDir = usbDir;

	const std::string ifnum = readFileLine(interfaceDir + "/bInterfaceNumber");
	if (!ifnum.empty())
		info.interfaceNumber = static_cast<int>(strtol(ifnum.c_str(), nullptr, 16));
	return info;
}

std::string nodeNameFromPath(const std::string &path)
{
	const std::string resolved = realPath(path);
	const std::string &p = resolved.empty() ? path : resolved;
	const size_t slash = p.find_last_of('/');
	return slash == std::string::npos ? p : p.substr(slash + 1);
}

class LinuxCameraDevice final : public CameraDevice {
public:
	LinuxCameraDevice(int fd, const DeviceInfo &info) : fd_(fd)
	{
		const SysfsInfo sys = readSysfsInfo(nodeNameFromPath(info.path));
		if (sys.isUsb) {
			const std::vector<uint8_t> raw = readFileBinary(sys.usbDeviceDir + "/descriptors");
			for (auto &vc : parseVideoControlInterfaces(raw.data(), raw.size())) {
				if (sys.interfaceNumber < 0 || vc.interfaceNumber == sys.interfaceNumber) {
					topology_ = vc;
					break;
				}
			}
		}
	}

	~LinuxCameraDevice() override
	{
		if (fd_ >= 0)
			close(fd_);
	}

	std::string backendName() const override { return "V4L2"; }
	bool disconnected() const override { return disconnected_; }

	ControlRange queryRange(Control control) override
	{
		ControlRange range;
		v4l2_queryctrl qc{};
		qc.id = v4l2Id(control);
		if (!qc.id || xioctl(fd_, VIDIOC_QUERYCTRL, &qc) != 0) {
			noteError();
			return range;
		}
		if (qc.flags & V4L2_CTRL_FLAG_DISABLED)
			return range;

		range.supported = true;
		range.min = qc.minimum;
		range.max = qc.maximum;
		range.step = qc.step > 0 ? qc.step : 1;
		range.def = qc.default_value;
		if (qc.type == V4L2_CTRL_TYPE_BOOLEAN) {
			range.min = 0;
			range.max = 1;
			range.step = 1;
		}
		return range;
	}

	bool getControl(Control control, int32_t &value) override
	{
		v4l2_control ctrl{};
		ctrl.id = v4l2Id(control);
		if (!ctrl.id || xioctl(fd_, VIDIOC_G_CTRL, &ctrl) != 0) {
			noteError();
			return false;
		}
		value = ctrl.value;
		return true;
	}

	bool setControl(Control control, int32_t value) override
	{
		v4l2_control ctrl{};
		ctrl.id = v4l2Id(control);
		ctrl.value = value;
		if (!ctrl.id || xioctl(fd_, VIDIOC_S_CTRL, &ctrl) != 0) {
			noteError();
			return false;
		}
		return true;
	}

	bool setPanTilt(int32_t pan, int32_t tilt) override
	{
		/* Both map to CT_PANTILT_ABSOLUTE, uvcvideo merges them into one request. */
		v4l2_ext_control ctrls[2]{};
		ctrls[0].id = V4L2_CID_PAN_ABSOLUTE;
		ctrls[0].value = pan;
		ctrls[1].id = V4L2_CID_TILT_ABSOLUTE;
		ctrls[1].value = tilt;
		v4l2_ext_controls ext{};
		ext.ctrl_class = V4L2_CTRL_CLASS_CAMERA;
		ext.count = 2;
		ext.controls = ctrls;
		if (xioctl(fd_, VIDIOC_S_EXT_CTRLS, &ext) == 0)
			return true;
		noteError();
		return setControl(Control::Pan, pan) && setControl(Control::Tilt, tilt);
	}

	RelativeCaps relativeCaps() override
	{
		if (relativeQueried_)
			return relative_;
		relativeQueried_ = true;

		v4l2_queryctrl pan{}, tilt{};
		pan.id = V4L2_CID_PAN_SPEED;
		tilt.id = V4L2_CID_TILT_SPEED;
		if (xioctl(fd_, VIDIOC_QUERYCTRL, &pan) != 0 || xioctl(fd_, VIDIOC_QUERYCTRL, &tilt) != 0)
			return relative_;
		if ((pan.flags | tilt.flags) & V4L2_CTRL_FLAG_DISABLED)
			return relative_;
		/*
		 * Kernels before the 2024 uvcvideo fix report the minimum speed
		 * (e.g. -1) as the control minimum, which makes moving left/down
		 * impossible at a usable speed. Only use speed control when the
		 * range is symmetric enough.
		 */
		if (pan.maximum <= 0 || tilt.maximum <= 0 || pan.minimum > -(pan.maximum / 2) ||
		    tilt.minimum > -(tilt.maximum / 2))
			return relative_;

		relative_.panTilt = true;
		relative_.panMaxSpeed = pan.maximum;
		relative_.tiltMaxSpeed = tilt.maximum;
		return relative_;
	}

	bool setPanTiltSpeed(int32_t panSpeed, int32_t tiltSpeed) override
	{
		v4l2_ext_control ctrls[2]{};
		ctrls[0].id = V4L2_CID_PAN_SPEED;
		ctrls[0].value = panSpeed;
		ctrls[1].id = V4L2_CID_TILT_SPEED;
		ctrls[1].value = tiltSpeed;
		v4l2_ext_controls ext{};
		ext.ctrl_class = V4L2_CTRL_CLASS_CAMERA;
		ext.count = 2;
		ext.controls = ctrls;
		if (xioctl(fd_, VIDIOC_S_EXT_CTRLS, &ext) != 0) {
			noteError();
			return false;
		}
		return true;
	}

	std::vector<ExtensionUnitInfo> extensionUnits() override
	{
		std::vector<ExtensionUnitInfo> units;
		for (const auto &xu : topology_.extensionUnits)
			units.push_back({xu.guid, xu.unitId, xu.numControls});
		return units;
	}

	bool xuQuery(const Guid &unit, uint8_t selector, uint8_t request, uint8_t *data, uint16_t size) override
	{
		const ExtensionUnitDesc *xu = topology_.findExtensionUnit(unit);
		if (!xu)
			return false;

		uvc_xu_control_query query{};
		query.unit = xu->unitId;
		query.selector = selector;
		query.query = request;
		query.size = size;
		query.data = data;
		if (xioctl(fd_, UVCIOC_CTRL_QUERY, &query) != 0) {
			noteError();
			return false;
		}
		return true;
	}

private:
	void noteError()
	{
		if (errno == ENODEV || errno == ENXIO)
			disconnected_ = true;
	}

	int fd_ = -1;
	bool disconnected_ = false;
	VideoControlTopology topology_;
	bool relativeQueried_ = false;
	RelativeCaps relative_;
};

} // namespace

std::vector<DeviceInfo> enumerateDevices()
{
	std::vector<DeviceInfo> devices;
	std::set<std::string> seenKeys;

	DIR *dir = opendir("/sys/class/video4linux");
	if (!dir)
		return devices;

	std::vector<std::string> nodes;
	while (dirent *entry = readdir(dir)) {
		if (strncmp(entry->d_name, "video", 5) == 0)
			nodes.emplace_back(entry->d_name);
	}
	closedir(dir);

	/* Natural order so /dev/video2 comes before /dev/video10. */
	std::sort(nodes.begin(), nodes.end(), [](const std::string &a, const std::string &b) {
		const long na = strtol(a.c_str() + 5, nullptr, 10);
		const long nb = strtol(b.c_str() + 5, nullptr, 10);
		return na < nb;
	});

	for (const std::string &node : nodes) {
		const std::string path = "/dev/" + node;
		const int fd = open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;

		v4l2_capability cap{};
		const bool ok = xioctl(fd, VIDIOC_QUERYCAP, &cap) == 0;
		close(fd);
		if (!ok)
			continue;

		const uint32_t caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
		if (!(caps & V4L2_CAP_VIDEO_CAPTURE))
			continue;

		const SysfsInfo sys = readSysfsInfo(node);

		DeviceInfo info;
		info.name = reinterpret_cast<const char *>(cap.card);
		info.path = path;
		info.location = reinterpret_cast<const char *>(cap.bus_info);
		info.vendorId = sys.vendorId;
		info.productId = sys.productId;
		info.serial = sys.serial;

		char prefix[32];
		snprintf(prefix, sizeof(prefix), "v4l2:%04x:%04x:", info.vendorId, info.productId);
		info.key = prefix + (info.serial.empty() ? info.location : info.serial);

		/* A camera can expose more than one capture node; keep the first. */
		if (!seenKeys.insert(info.key).second)
			continue;
		devices.push_back(std::move(info));
	}
	return devices;
}

std::unique_ptr<CameraDevice> openDevice(const DeviceInfo &info, std::string &error)
{
	const int fd = open(info.path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		error = std::string("cannot open ") + info.path + ": " + strerror(errno);
		return nullptr;
	}
	return std::make_unique<LinuxCameraDevice>(fd, info);
}

PlatformThreadScope::PlatformThreadScope() {}
PlatformThreadScope::~PlatformThreadScope() {}

} // namespace obsbot
