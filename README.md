# OBSBOT Camera Control for OBS

An [OBS Studio](https://obsproject.com) plugin that controls **OBSBOT** PTZ webcams from inside OBS: pan, tilt and zoom, AI tracking on/off, presets, a privacy position and image settings. It was written for the **OBSBOT Tiny 4K (1st generation)**.

It works with **several cameras connected at the same time**. Each camera is controlled on its own, and each is named after the OBS source that shows it ("OBSBOT Tiny 4K — Cam Left", "OBSBOT Tiny 4K — Cam Right"), so two identical cameras are easy to tell apart. Some other software only finds one camera; this plugin talks to every connected camera.

> Unofficial project. Not affiliated with or endorsed by OBSBOT / Remo Tech. "OBSBOT" is their trademark.

![OBSBOT Control dock with two cameras](docs/images/dock.png)

**Requirements:** OBS Studio 30 or newer (64-bit) on Windows 10/11, macOS 12+ or Linux.

## Features

- **OBSBOT Control dock** (Docks → OBSBOT Control):
  - camera picker listing every connected OBSBOT camera
  - pan/tilt pad with diagonals. Hold a button to move; ⌂ centres the camera
  - zoom buttons and slider, and a speed slider
  - **AI Tracking** toggle and **Privacy** toggle (the camera points down, and a second click puts it back)
  - **10 presets per camera**: click to recall; Ctrl+click or right-click to save, rename or clear
  - **Image** settings: auto focus and focus, auto white balance and colour temperature, exposure compensation, brightness, contrast, saturation, sharpness, hue and anti-flicker
  - **Advanced** settings: camera nickname, movement mode, invert pan/tilt, the vendor protocol, and diagnostics
- **"OBSBOT Camera Control" filter.** Add it to a camera source and it controls that source's camera. It adds **hotkeys for that camera** under the source's name in *Settings → Hotkeys*:
  - pan/tilt: hold the key to move
  - zoom in/out: hold the key to zoom
  - centre
  - AI tracking toggle, on and off
  - privacy toggle
  - recall presets 1–10

  These hotkeys also work from a Stream Deck through OBS's hotkey action.
- Settings and presets are saved **per physical camera**, keyed by its USB port like OBS does, and cameras can be unplugged and plugged back in.
- Runs on Windows (DirectShow), Linux (V4L2) and macOS (IOKit).

## Installation

Download the build for your system:

- **Releases**, once the repository has them.
- **The Actions tab**: open the latest successful *Push* run, then download the artifact under *Artifacts*. GitHub wraps each artifact in a zip, so unzip the download first to get the files below.

### Windows

1. Close OBS.
2. Unzip `obsbot-control-<version>-windows-x64.zip` into `C:\ProgramData\obs-studio\plugins\`, so you end up with `C:\ProgramData\obs-studio\plugins\obsbot-control\bin\64bit\obsbot-control.dll`.
3. Start OBS.

### macOS

Run the `.pkg` installer. Or copy `obsbot-control.plugin` into `~/Library/Application Support/obs-studio/plugins/`.

### Linux

Install the `.deb` from the build artifacts. Or copy the files yourself:

```text
~/.config/obs-studio/plugins/obsbot-control/bin/64bit/obsbot-control.so
~/.config/obs-studio/plugins/obsbot-control/data/locale/en-US.ini
```

On Linux your user needs access to `/dev/video*`, usually through the `video` group.

## Quick start with two cameras

1. Plug in both cameras.
2. In OBS, add a **Video Capture Device** source for each camera, for example "Cam Left" and "Cam Right".
3. Open **Docks → OBSBOT Control**. Both cameras are listed and named after their sources. Choose one and drive it.
4. *(Optional, for hotkeys)* Right-click each camera source → **Filters** → **+** → **OBSBOT Camera Control**. Then open **Settings → Hotkeys**: under "Cam Left" and "Cam Right" there is a separate set of `OBSBOT: …` hotkeys for each camera.

The camera list is refreshed every few seconds. **⟳** forces a rescan. **⋯ → Rename camera…** gives a camera a permanent nickname.

## Notes on behaviour

**Moving the camera**
- Pan, tilt and zoom use the camera's standard UVC controls. They work on any OBSBOT model, and on other UVC PTZ cameras if you turn on *⋯ → Show all cameras*.
- *Advanced → Movement*:
  - **Position steps** (the default): the plugin moves the camera in small absolute steps. This works on every camera.
  - **Speed control**: uses the camera's relative pan/tilt for smoother motion, when the camera and driver support it.
- Moving the camera by hand, or recalling a preset, turns AI tracking off first. Otherwise the camera would jump straight back to the subject. You can switch this off in *Advanced*.

**Presets and privacy**
- Presets are stored by the plugin, not inside the camera. You can have 10 per camera, and recalling one sets pan, tilt and zoom directly.
- **Privacy** tilts the camera fully down. Clicking it again returns the camera to where it was.

**AI tracking**
- OBSBOT does not publish the commands for AI tracking. The plugin sends only commands that have been observed coming from OBSBOT's own apps (see [docs/PROTOCOL.md](docs/PROTOCOL.md)).
- The **Automatic** vendor protocol picks the right command set from the camera model:
  - Tiny and Tiny 4K use the legacy set.
  - Tiny 2 and Tiny SE use the modern set.
- If the tracking button does nothing on your camera, try the other protocol in *Advanced → Vendor features*.
- The camera does not always report its tracking state. "(?)" on the button means the state is unknown.
- AI tracking on the Tiny 4K has not yet been confirmed on real hardware. Please report whether it works on yours. Diagnostics help (see Troubleshooting).
- *Experimental* switches appear only when the camera exposes OBSBOT's modern extension unit: HDR, face auto-exposure, and sleep (Tiny 2 family).

## Troubleshooting

- **Camera not listed.** Check that OBS can see it as a Video Capture Device, then press ⟳.
  - On Linux, check access rights to `/dev/video*`.
  - Non-OBSBOT cameras are only listed with *Show all cameras* turned on.
- **"Cannot control this camera".** Another program may hold the camera exclusively. Close OBSBOT's own app and try again.
- **Pan/tilt moves the wrong way.** Use *Advanced → Invert pan/tilt*.
- **Something doesn't work.** Choose *⋯ → Write diagnostics to the OBS log*, then open *Help → Log Files → View Current Log*. The diagnostics list the camera's controls, ranges and extension units. Please include them when you report a problem.
- **Linux, speed control unavailable.** Kernels older than mid-2024 report the relative pan/tilt range wrongly, so the plugin falls back to position steps automatically.

## Building from source

The project uses the official [obs-plugintemplate](https://github.com/obsproject/obs-plugintemplate) build system. GitHub Actions builds Windows, macOS and Ubuntu packages on every push to `main`, `release/**` or `claude/**` and for pull requests.

On Linux, with OBS development files and Qt 6 installed (Ubuntu: `libobs-dev qt6-base-dev qt6-base-private-dev libsimde-dev`):

```bash
cmake --preset ubuntu-x86_64
```

```bash
cmake --build build_x86_64
```

On Windows (Visual Studio 2022) and macOS (Xcode 16), use the `windows-x64` and `macos` presets. They download OBS sources and dependencies automatically.

### Tests

The camera logic (descriptor parsing, OBSBOT command encoding, motion, presets) has unit tests that need no OBS:

```bash
cmake -S tests -B build_tests && cmake --build build_tests && ctest --test-dir build_tests
```

To try the UI without hardware, start OBS with simulated cameras:

```bash
OBSBOT_SIMULATE=2 obs
```

## Credits

The vendor protocol notes build on public community work, including [taxfromdk/obsbot_tiny_reversing](https://github.com/taxfromdk/obsbot_tiny_reversing) (OBSBOT Tiny captures), [lxman/obsbot-mcp](https://github.com/lxman/obsbot-mcp) and [Assar63/obscura](https://github.com/Assar63/obscura) (Tiny 2 / Tiny SE protocol), and [aaronsb/obsbot-camera-control](https://github.com/aaronsb/obsbot-camera-control) (model notes). See [docs/PROTOCOL.md](docs/PROTOCOL.md).

## License

GPL-2.0-or-later, like OBS Studio. See [LICENSE](LICENSE).
