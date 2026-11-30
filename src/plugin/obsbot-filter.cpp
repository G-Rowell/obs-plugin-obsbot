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

#include "obsbot-filter.hpp"
#include "camera-manager.hpp"
#include "source-mapping.hpp"

#include <obs-module.h>

#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace obsbot {

namespace {

constexpr double kNudgeDegrees = 5.0;
constexpr double kZoomNudge = 0.1;
constexpr float kRebindInterval = 2.0f;

enum class Action {
	PanLeft,
	PanRight,
	TiltUp,
	TiltDown,
	ZoomIn,
	ZoomOut,
	Home,
	TrackingToggle,
	TrackingOn,
	TrackingOff,
	PrivacyToggle,
	Preset,
};

struct HotkeyDef {
	const char *name;
	const char *textKey;
	Action action;
	int preset;
};

std::vector<HotkeyDef> hotkeyDefs()
{
	std::vector<HotkeyDef> defs = {
		{"obsbot.pan_left", "OBSBOT.Hotkey.PanLeft", Action::PanLeft, 0},
		{"obsbot.pan_right", "OBSBOT.Hotkey.PanRight", Action::PanRight, 0},
		{"obsbot.tilt_up", "OBSBOT.Hotkey.TiltUp", Action::TiltUp, 0},
		{"obsbot.tilt_down", "OBSBOT.Hotkey.TiltDown", Action::TiltDown, 0},
		{"obsbot.zoom_in", "OBSBOT.Hotkey.ZoomIn", Action::ZoomIn, 0},
		{"obsbot.zoom_out", "OBSBOT.Hotkey.ZoomOut", Action::ZoomOut, 0},
		{"obsbot.home", "OBSBOT.Hotkey.Home", Action::Home, 0},
		{"obsbot.tracking_toggle", "OBSBOT.Hotkey.TrackingToggle", Action::TrackingToggle, 0},
		{"obsbot.tracking_on", "OBSBOT.Hotkey.TrackingOn", Action::TrackingOn, 0},
		{"obsbot.tracking_off", "OBSBOT.Hotkey.TrackingOff", Action::TrackingOff, 0},
		{"obsbot.privacy_toggle", "OBSBOT.Hotkey.PrivacyToggle", Action::PrivacyToggle, 0},
	};
	for (int i = 0; i < kPresetCount; i++)
		defs.push_back({nullptr, "OBSBOT.Hotkey.Preset", Action::Preset, i});
	return defs;
}

struct FilterData;

struct HotkeyContext {
	FilterData *filter;
	HotkeyDef def;
};

struct FilterData {
	obs_source_t *self = nullptr;

	std::mutex mutex;
	std::weak_ptr<CameraController> camera;
	bool held[4] = {false, false, false, false}; /* left, right, up, down */
	float sinceRebind = kRebindInterval;

	/*
	 * Hotkeys are registered on the parent camera source, not on the filter:
	 * libobs loads filters as private sources, which cannot own hotkeys, and
	 * this way they are listed under the camera source's name in OBS'
	 * hotkey settings (and saved with it).
	 */
	std::mutex hotkeyMutex;
	std::vector<obs_hotkey_id> hotkeys;
	bool hotkeysRegistered = false;
	std::vector<std::unique_ptr<HotkeyContext>> hotkeyContexts;

	std::shared_ptr<CameraController> controller()
	{
		std::lock_guard<std::mutex> lock(mutex);
		return camera.lock();
	}

	void rebind()
	{
		obs_source_t *parent = obs_filter_get_parent(self);
		std::shared_ptr<CameraController> found = parent ? controllerForSource(parent) : nullptr;
		std::lock_guard<std::mutex> lock(mutex);
		camera = found;
	}
};

const char *T(const char *key)
{
	return obs_module_text(key);
}

std::string statusText(FilterData *f)
{
	auto camera = f->controller();
	if (!camera)
		return T("OBSBOT.Filter.NoCamera");

	const CameraState st = camera->state();
	std::string text = std::string(T("OBSBOT.Filter.Controls")) + " " + camera->displayName();
	if (!st.connected)
		text += std::string(" (") + T("OBSBOT.Status.Disconnected") + ")";
	else if (st.trackingAvailable)
		text += std::string(" (") + T("OBSBOT.Status.AiAvailable") + ")";
	return text;
}

void applyHeldDirections(FilterData *f, const std::shared_ptr<CameraController> &camera)
{
	float pan, tilt;
	{
		std::lock_guard<std::mutex> lock(f->mutex);
		pan = (f->held[1] ? 1.0f : 0.0f) - (f->held[0] ? 1.0f : 0.0f);
		tilt = (f->held[2] ? 1.0f : 0.0f) - (f->held[3] ? 1.0f : 0.0f);
	}
	if (pan != 0.0f || tilt != 0.0f)
		camera->startMove(pan, tilt);
	else
		camera->stopMove();
}

void onHotkey(void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	auto *ctx = static_cast<HotkeyContext *>(data);
	FilterData *f = ctx->filter;
	auto camera = f->controller();
	if (!camera)
		return;

	auto setHeld = [&](int index) {
		{
			std::lock_guard<std::mutex> lock(f->mutex);
			f->held[index] = pressed;
		}
		applyHeldDirections(f, camera);
	};

	switch (ctx->def.action) {
	case Action::PanLeft:
		setHeld(0);
		break;
	case Action::PanRight:
		setHeld(1);
		break;
	case Action::TiltUp:
		setHeld(2);
		break;
	case Action::TiltDown:
		setHeld(3);
		break;
	case Action::ZoomIn:
		pressed ? camera->startZoom(1) : camera->stopZoom();
		break;
	case Action::ZoomOut:
		pressed ? camera->startZoom(-1) : camera->stopZoom();
		break;
	case Action::Home:
		if (pressed)
			camera->home();
		break;
	case Action::TrackingToggle:
		if (pressed)
			camera->toggleTracking();
		break;
	case Action::TrackingOn:
		if (pressed)
			camera->setTracking(true);
		break;
	case Action::TrackingOff:
		if (pressed)
			camera->setTracking(false);
		break;
	case Action::PrivacyToggle:
		if (pressed)
			camera->togglePrivacy();
		break;
	case Action::Preset:
		if (pressed)
			camera->recallPreset(ctx->def.preset);
		break;
	}
}

const char *filterName(void *)
{
	return T("OBSBOT.Filter.Name");
}

void registerHotkeys(FilterData *f, obs_source_t *parent)
{
	if (!parent)
		return;
	std::lock_guard<std::mutex> lock(f->hotkeyMutex);
	if (f->hotkeysRegistered)
		return;
	f->hotkeysRegistered = true;

	for (const auto &ctx : f->hotkeyContexts) {
		const HotkeyDef &def = ctx->def;
		std::string name = def.name ? def.name : "";
		std::string description = T(def.textKey);
		if (def.action == Action::Preset) {
			char buf[64];
			snprintf(buf, sizeof(buf), "obsbot.preset_%d", def.preset + 1);
			name = buf;
			snprintf(buf, sizeof(buf), "%s %d", description.c_str(), def.preset + 1);
			description = buf;
		}
		const obs_hotkey_id id =
			obs_hotkey_register_source(parent, name.c_str(), description.c_str(), onHotkey, ctx.get());
		if (id != OBS_INVALID_HOTKEY_ID)
			f->hotkeys.push_back(id);
	}
}

void unregisterHotkeys(FilterData *f)
{
	std::lock_guard<std::mutex> lock(f->hotkeyMutex);
	for (obs_hotkey_id id : f->hotkeys)
		obs_hotkey_unregister(id);
	f->hotkeys.clear();
	f->hotkeysRegistered = false;
}

void releaseHeldKeys(FilterData *f)
{
	bool wasMoving;
	{
		std::lock_guard<std::mutex> lock(f->mutex);
		wasMoving = f->held[0] || f->held[1] || f->held[2] || f->held[3];
		f->held[0] = f->held[1] = f->held[2] = f->held[3] = false;
	}
	if (auto camera = f->controller()) {
		if (wasMoving)
			camera->stopMove();
	}
}

void *filterCreate(obs_data_t *, obs_source_t *source)
{
	auto *f = new FilterData;
	f->self = source;
	for (const HotkeyDef &def : hotkeyDefs()) {
		auto ctx = std::make_unique<HotkeyContext>();
		ctx->filter = f;
		ctx->def = def;
		f->hotkeyContexts.push_back(std::move(ctx));
	}
	return f;
}

void filterDestroy(void *data)
{
	auto *f = static_cast<FilterData *>(data);
	unregisterHotkeys(f);
	releaseHeldKeys(f);
	delete f;
}

void filterAdd(void *data, obs_source_t *parent)
{
	auto *f = static_cast<FilterData *>(data);
	f->rebind();
	registerHotkeys(f, parent);
}

void filterRemove(void *data, obs_source_t *)
{
	auto *f = static_cast<FilterData *>(data);
	unregisterHotkeys(f);
	releaseHeldKeys(f);
	std::lock_guard<std::mutex> lock(f->mutex);
	f->camera.reset();
}

void filterTick(void *data, float seconds)
{
	auto *f = static_cast<FilterData *>(data);
	f->sinceRebind += seconds;
	if (f->sinceRebind >= kRebindInterval) {
		f->sinceRebind = 0.0f;
		f->rebind();
		bool registered;
		{
			std::lock_guard<std::mutex> lock(f->hotkeyMutex);
			registered = f->hotkeysRegistered;
		}
		if (!registered)
			registerHotkeys(f, obs_filter_get_parent(f->self));
	}
}

obs_source_frame *filterVideo(void *, obs_source_frame *frame)
{
	return frame;
}

void filterDefaults(obs_data_t *settings)
{
	obs_data_set_default_int(settings, "preset_slot", 0);
}

int selectedSlot(FilterData *f)
{
	obs_data_t *settings = obs_source_get_settings(f->self);
	const int slot = static_cast<int>(obs_data_get_int(settings, "preset_slot"));
	obs_data_release(settings);
	return slot;
}

using ButtonFn = void (*)(FilterData *, CameraController &);

template<ButtonFn Fn> bool onButton(obs_properties_t *, obs_property_t *, void *data)
{
	auto *f = static_cast<FilterData *>(data);
	f->rebind();
	if (auto camera = f->controller())
		Fn(f, *camera);
	return false;
}

void doPanLeft(FilterData *, CameraController &c)
{
	c.nudge(-1.0f, 0.0f, kNudgeDegrees);
}
void doPanRight(FilterData *, CameraController &c)
{
	c.nudge(1.0f, 0.0f, kNudgeDegrees);
}
void doTiltUp(FilterData *, CameraController &c)
{
	c.nudge(0.0f, 1.0f, kNudgeDegrees);
}
void doTiltDown(FilterData *, CameraController &c)
{
	c.nudge(0.0f, -1.0f, kNudgeDegrees);
}
void doHome(FilterData *, CameraController &c)
{
	c.home();
}
void doZoomIn(FilterData *, CameraController &c)
{
	c.nudgeZoom(1, kZoomNudge);
}
void doZoomOut(FilterData *, CameraController &c)
{
	c.nudgeZoom(-1, kZoomNudge);
}
void doTrackingOn(FilterData *, CameraController &c)
{
	c.setTracking(true);
}
void doTrackingOff(FilterData *, CameraController &c)
{
	c.setTracking(false);
}
void doPrivacy(FilterData *, CameraController &c)
{
	c.togglePrivacy();
}
void doRecallPreset(FilterData *f, CameraController &c)
{
	c.recallPreset(selectedSlot(f));
}
void doSavePreset(FilterData *f, CameraController &c)
{
	c.savePreset(selectedSlot(f));
}

obs_properties_t *filterProperties(void *data)
{
	auto *f = static_cast<FilterData *>(data);
	f->rebind();
	auto camera = f->controller();

	obs_properties_t *props = obs_properties_create();
	const std::string status = statusText(f);
	obs_properties_add_text(props, "status", status.c_str(), OBS_TEXT_INFO);

	obs_properties_t *ptz = obs_properties_create();
	obs_properties_add_button2(ptz, "pan_left", T("OBSBOT.Button.PanLeft"), onButton<doPanLeft>, f);
	obs_properties_add_button2(ptz, "pan_right", T("OBSBOT.Button.PanRight"), onButton<doPanRight>, f);
	obs_properties_add_button2(ptz, "tilt_up", T("OBSBOT.Button.TiltUp"), onButton<doTiltUp>, f);
	obs_properties_add_button2(ptz, "tilt_down", T("OBSBOT.Button.TiltDown"), onButton<doTiltDown>, f);
	obs_properties_add_button2(ptz, "home", T("OBSBOT.Button.Home"), onButton<doHome>, f);
	obs_properties_add_button2(ptz, "zoom_in", T("OBSBOT.Button.ZoomIn"), onButton<doZoomIn>, f);
	obs_properties_add_button2(ptz, "zoom_out", T("OBSBOT.Button.ZoomOut"), onButton<doZoomOut>, f);
	obs_properties_add_group(props, "ptz_group", T("OBSBOT.Group.PanTiltZoom"), OBS_GROUP_NORMAL, ptz);

	obs_properties_t *ai = obs_properties_create();
	obs_properties_add_button2(ai, "tracking_on", T("OBSBOT.Button.TrackingOn"), onButton<doTrackingOn>, f);
	obs_properties_add_button2(ai, "tracking_off", T("OBSBOT.Button.TrackingOff"), onButton<doTrackingOff>, f);
	obs_properties_add_button2(ai, "privacy", T("OBSBOT.Button.PrivacyToggle"), onButton<doPrivacy>, f);
	obs_properties_add_group(props, "ai_group", T("OBSBOT.Group.Camera"), OBS_GROUP_NORMAL, ai);

	obs_properties_t *presets = obs_properties_create();
	obs_property_t *list = obs_properties_add_list(presets, "preset_slot", T("OBSBOT.Preset"), OBS_COMBO_TYPE_LIST,
						       OBS_COMBO_FORMAT_INT);
	const CameraSettings settings = camera ? camera->settings() : CameraSettings{};
	for (int i = 0; i < kPresetCount; i++) {
		const Preset &p = settings.presets[static_cast<size_t>(i)];
		char label[160];
		if (p.valid && !p.name.empty())
			snprintf(label, sizeof(label), "%d - %s", i + 1, p.name.c_str());
		else if (p.valid)
			snprintf(label, sizeof(label), "%d", i + 1);
		else
			snprintf(label, sizeof(label), "%d (%s)", i + 1, T("OBSBOT.Preset.Empty"));
		obs_property_list_add_int(list, label, i);
	}
	obs_properties_add_button2(presets, "preset_recall", T("OBSBOT.Button.PresetRecall"), onButton<doRecallPreset>,
				   f);
	obs_properties_add_button2(presets, "preset_save", T("OBSBOT.Button.PresetSave"), onButton<doSavePreset>, f);
	obs_properties_add_group(props, "preset_group", T("OBSBOT.Group.Presets"), OBS_GROUP_NORMAL, presets);

	obs_properties_add_text(props, "hint", T("OBSBOT.Filter.Hint"), OBS_TEXT_INFO);
	return props;
}

} // namespace

void registerObsbotFilter()
{
	obs_source_info info = {};
	info.id = "obsbot_camera_control";
	info.type = OBS_SOURCE_TYPE_FILTER;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_ASYNC;
	info.get_name = filterName;
	info.create = filterCreate;
	info.destroy = filterDestroy;
	info.get_defaults = filterDefaults;
	info.get_properties = filterProperties;
	info.video_tick = filterTick;
	info.filter_video = filterVideo;
	info.filter_add = filterAdd;
	info.filter_remove = filterRemove;
	obs_register_source(&info);
}

} // namespace obsbot
