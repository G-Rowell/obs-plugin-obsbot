# How the plugin talks to OBSBOT cameras

OBSBOT cameras are standard **USB Video Class (UVC)** devices. Pan, tilt, zoom, focus, exposure and colour use standard UVC controls. OBSBOT-specific features such as AI tracking go through vendor **extension units (XUs)**. OBSBOT does not document these, so this file records what the plugin relies on and where each piece of information comes from.

The plugin only sends vendor commands that were observed being sent by OBSBOT's own software. It never probes or sweeps unknown commands. Community reports say blind sweeps can make a camera drop off the USB bus.

## Identification

| | |
|---|---|
| USB vendor ID | `0x3564` (current firmware), `0x6E30` (older units) |
| Tiny (1st gen) | `0xFEF0` — confirmed by a kernel log (`6e30:fef0`) |
| Tiny 4K (1st gen) | `0xFEF4` — community reported, unconfirmed |
| Tiny 2 / Tiny 2 Lite | `0xFEF8` / `0xFEF9` |
| Tiny SE | `0xFEFF` |
| Meet 2 / Meet SE | `0xFEFB` / `0xFEFE` |

A camera also counts as an OBSBOT camera when its name contains "OBSBOT". The vendor protocol is chosen from the model table and then **checked against the extension units the camera actually exposes** (`src/core/obsbot-protocol.cpp`).

## Standard UVC controls

These ranges were reported by a Tiny 4K through `v4l2-ctl`, and the original Tiny reports the same ranges.

| Control | UVC | Range |
|---|---|---|
| Pan absolute | CT `0x0D` bytes 0–3 | ±468000 arc-seconds (±130°), step 3600 |
| Tilt absolute | CT `0x0D` bytes 4–7 | ±324000 arc-seconds (±90°), step 3600 |
| Zoom absolute | CT `0x0B` | 0–100 |
| Pan/tilt relative | CT `0x0E` | speed 1–160 (pan), 1–120 (tilt) |
| Focus / auto focus | CT `0x06` / `0x08` | 0–100 |
| Exposure compensation | PU `0x01` (backlight compensation) | 0–18, 9 = 0 EV |
| Brightness, contrast, saturation, sharpness, hue | PU | 0–100 |
| White balance | PU `0x0A` / `0x0B` | 2800–6500 K |

How each platform reaches these controls:

- **Windows:** the UVC driver exposes pan and tilt in **degrees**, not arc-seconds. The plugin detects the unit from the range.
- **Linux:** `uvcvideo` caches the absolute pan/tilt value, so a readback returns the last value set. This is one reason "position steps" is the default movement mode.
- **macOS:** there is no camera control API, so the plugin sends UVC class requests on the default control pipe through IOKit.

The plugin deliberately does **not** change the exposure *mode*. On Tiny 4K firmware 1.2.6.2, leaving the boot-time auto exposure mode cannot be undone without a USB power cycle (reported in aaronsb/obsbot-camera-control#59).

## Legacy extension unit (Tiny, Tiny 4K)

GUID `{A29E7641-DE04-47E3-8B2B-F4341AFF003B}`. On the original Tiny it is unit `0x0A` with 7 controls, and every control is 60 bytes long.

| Selector | Use |
|---|---|
| 3 | **AI tracking**. `SET_CUR` 60 bytes, byte 0 = `1` on / `0` off |
| 6 | status block (`GET_CUR`, 60 bytes). Byte 0 appears to mirror the tracking state |
| 2 | framed gimbal commands (not used by the plugin) |

Source: USB captures of the official OBSBOT app driving an original Tiny ([taxfromdk/obsbot_tiny_reversing](https://github.com/taxfromdk/obsbot_tiny_reversing)). According to the maintainer of aaronsb/obsbot-camera-control, the Tiny 4K uses "similar APIs to the original Tiny", so the plugin uses this unit for the Tiny 4K. **Not yet verified on a Tiny 4K.**

## Modern extension unit (Tiny 2, Tiny SE, Meet 2 …)

GUID `{9A1E7291-6843-4683-6D92-39BC7906EE49}`. It is unit 2 on the Tiny 2 and Tiny SE, and controls are 60 bytes. The original Tiny also exposes this GUID, as unit `0x11`.

**Selector 6: short settings.** The payload is `[id, length, value…]`, zero-padded to 60 bytes.

| Setting | Bytes |
|---|---|
| AI tracking | `16 02 <mode> 00`. Mode `02` = human tracking, `00` = off |
| HDR | `01 01 <0/1>` |
| Face auto exposure | `03 01 <0/1>` |

**Selector 2: framed commands.** Each frame is 60 bytes:

```text
0      0xAA
1      flags (0x25 = command with payload)
2..3   sequence number, little-endian
4..5   0x000C
6..7   CRC-16/USB of bytes 0..11 (this field zeroed)
8      sender 0x0A (host)
9      receiver (0x02 camera, 0x04 AI/gimbal)
10..11 command, little-endian
12..13 payload length
14..15 CRC-16/USB of bytes 12..15+len (this field zeroed)
16..   payload
```

CRC-16/USB uses polynomial 0x8005 (reflected), init 0xFFFF and xorout 0xFFFF. The unit tests check the implementation against two frames captured from OBSBOT Center.

The plugin uses one framed command: **sleep/wake**, command `0xA0C2` to receiver `0x02` with a `u32` payload (1 = sleep, 0 = wake).

Sources: [lxman/obsbot-mcp](https://github.com/lxman/obsbot-mcp) (Tiny 2) and [Assar63/obscura](https://github.com/Assar63/obscura) (Tiny SE). HDR on the Tiny 4K is reported to work through OBSBOT's SDK. It is unknown whether it uses this unit there, so the HDR switch is marked experimental.

## Access per platform

| | Standard controls | Extension units |
|---|---|---|
| Windows | `IAMCameraControl`, `IAMVideoProcAmp`, `IKsControl` (relative pan/tilt, anti-flicker) on a separate DirectShow filter instance | KS topology node of type `KSNODETYPE_DEV_SPECIFIC`. Property set = XU GUID, property ID = selector, `KSPROPERTY_TYPE_TOPOLOGY` |
| Linux | V4L2 controls | `UVCIOC_CTRL_QUERY`, with the unit ID taken from the USB descriptors in sysfs |
| macOS | UVC class requests through `IOUSBDeviceInterface::DeviceRequestTO` | same, with the unit ID taken from the configuration descriptor |

On every platform these control paths can be used while OBS itself streams video from the camera.
