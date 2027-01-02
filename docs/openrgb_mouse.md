# OpenRGB Native USB HID Integration Guide — Chimera M7 RGB Mouse (`3402:0200`, Mouse GPL)

Complete USB HID wire protocol specification, cross-platform `hidapi` enumeration rules, mode/zone
mapping, and drop-in C++ `Controllers/MouseGPLController/` driver source for adding native
**OpenRGB** support to the **iBUYPOWER Chimera M7 RGB mouse** running **Mouse GPL firmware**
(`v1.3+`, with single-packet 7-LED `Direct` streaming on `v1.9+`).

---

## 1. USB & HID Identity

| Field | Value | Notes |
|---|---|---|
| USB Vendor ID (`VID`) | `0x3402` | SINO WEALTH / iBUYPOWER Chimera M7 RGB |
| USB Product ID (`PID`) | `0x0200` | Shared by stock firmware and Mouse GPL firmware |
| `bcdDevice` (`release_number`) | `0x1109` (`v1.9`) | `0x1000 \| (major << 8) \| minor` marks Mouse GPL firmware |
| Manufacturer / Product / Serial | `"MouseGPL"` / `"Wired Gaming Mouse GPL"` / `"GPLv3-MG10"` | Read via `hidapi` or verified via `VCMD_GET_INFO` |
| Control HID Interface | **Interface `1`** | Composite device: Interface `0` is boot mouse; Interface `1` has vendor feature reports |
| Vendor HID Usage Page / Usage | **`0xFF00` / `0x0001`** | Top-level Application Collection carrying Feature Report `8` |
| OpenRGB Feature Report ID | **`0x08` (`33` bytes incl. ID)** | `[0x08, cmd, arg0 .. arg30]` — **only** report OpenRGB ever touches |
| Forbidden Feature Report ID | **`0x05` (`6` bytes incl. ID)** | `05 75 00 00 00 00` enters `0603:1020` ISP bootloader — **NEVER send Report `5`!** |

### 1.1 Critical Cross-Platform `hidapi` Multi-Collection Rule

Interface `1`'s HID Report Descriptor declares **four** top-level Application Collections:

1. `Usage Page 0x0001, Usage 0x0006` — Report ID `1` (Keyboard)
2. `Usage Page 0x000C, Usage 0x0001` — Report ID `2` (Consumer Control)
3. `Usage Page 0xFF00, Usage 0x0001` — Report ID `5` (5-byte ISP bootloader trigger)
4. `Usage Page 0xFF00, Usage 0x0001` — Report ID `8` (32-byte Mouse GPL vendor protocol)

When OpenRGB scans with `REGISTER_HID_DETECTOR_IPU(..., 0x3402, 0x0200, 1, 0xFF00, 0x0001)`,
`hid_enumerate(0x3402, 0x0200)` returns **two** matching `(interface=1, usage_page=0xFF00,
usage=0x0001)` entries per physical mouse:

- **On Linux (`hidapi-hidraw`):** Both entries (`[3]` and `[4]`) share the **exact same
  `info->path`** (e.g. `/dev/hidraw1`). Without path deduplication, OpenRGB registers **two
  duplicate mice** fighting over `/dev/hidraw1`.
- **On Windows (`HidD_SetFeature`):** Windows gives each top-level collection a **distinct device
  path** and rejects feature reports whose Report ID belongs to another collection. Opening entry
  `[3]` (Report `5`) and calling `hid_send_feature_report(dev, [0x08, ...], 33)` returns `-1`
  (`ERROR_INVALID_PARAMETER`), whereas entry `[4]` (Report `8`) succeeds.
- **On a stock non-GPL `3402:0200` mouse:** Stock firmware also exposes `3402:0200` Interface `1`
  `0xFF00:0x0001`, so OpenRGB **must** verify the Mouse GPL `'M','G'` signature on Feature Report
  `8` (`VCMD_GET_INFO = 0x01`) before claiming the device, and must **never** touch Report `5`.

**Required Detector Pattern (works on Linux, Windows, and macOS):**
1. Build `location = "HID: " + std::string(info->path)` and return immediately if any already-registered
   `RGBController*` in `ResourceManager::get()->GetRGBControllers()` has `existing->location == location`.
2. Open `hid_open_path(info->path)` and send `VCMD_GET_INFO` (`[0x08, 0x01, 0...]`, 33 bytes). If
   `hid_send_feature_report` fails (Windows Report `5` node) or the response does not carry `'M','G'`
   (stock firmware), close the handle and return without registering.

---

## 2. Feature Report 8 Wire Protocol

All commands use **HID Feature Report ID `8`**, fixed at **33 bytes** (1-byte Report ID `0x08` +
32-byte payload). Sensor and flash operations run in the MCU's 1 kHz main loop (never inside the USB
interrupt), so `g_vreq` is a **1-deep mailbox** serviced within `<= 1 ms`.

### 2.1 Request / Response Handshake

1. **Send (`hid_send_feature_report`):** `33` bytes:
   `buf[0] = 0x08`, `buf[1] = cmd`, `buf[2..32] = arguments` (zero-padded).
2. **Receive (`hid_get_feature_report`):** `33` bytes with `resp[0] = 0x08` set before calling:
   - `resp[0]` = `0x08` (Report ID)
   - `resp[1]` = echoed `cmd`
   - `resp[2]` = status: `0x00` = **OK**, `0x01` = **BUSY** (poll again after `0.5–1 ms`), `0x02` = **ERROR**
   - `resp[3..32]` = command result bytes (`r[0..29]`)

> **Streaming Note for `Direct` Mode (`0x11`):** Reading back `hid_get_feature_report` (`~1 ms`
> round-trip) after sending `0x11` naturally paces frames to the MCU's main-loop consumption rate
> (`~500–1000 Hz` max, effortless `60–120 FPS` for OpenRGB Effects Plugin) and guarantees `g_vreq`
> is never overwritten before `vendor_process()` runs.

### 2.2 Commands Used by OpenRGB

#### A. `0x01` — `VCMD_GET_INFO` (Probe & Firmware Version)
- **Request:** `08 01 00 ...` (33 B)
- **Response (`resp[3..13]`):**
  - `resp[3]` = `'M'` (`0x4D`), `resp[4]` = `'G'` (`0x47`) — **mandatory signature check**
  - `resp[5]` = `fw_major` (`1`), `resp[6]` = `fw_minor` (`9` for `v1.9`)
  - `resp[7]` = optical sensor product ID (`0x30` = PAW3212)
  - `resp[8]` = flags (`0x01` sensor OK, `0x02` unsaved RAM edits, `0x04` keep-awake on, `0x08` sniper)
  - `resp[10]` = active DPI stage (`0..7`), `resp[11]` = CPI register, `resp[12]` = poll divider, `resp[13]` = save generation

#### B. `0x11` — `VCMD_LED_DIRECT` (`v1.9+` Atomic 1-Packet 7-LED RGB Frame — RAM Only)
Updates all 7 RGB LEDs in **one** 33-byte packet with **zero flash writes**. Overridden LEDs bypass
global brightness and hardware effects (the host RGB values directly drive the 7 LEDs through the
firmware's quadratic perceptual gamma curve `duty = (c * c + 255) >> 8`), and automatically blank
during USB bus suspend.

| Byte(s) | Value | Meaning |
|---|---|---|
| `0` | `0x08` | Feature Report ID |
| `1` | `0x11` | `VCMD_LED_DIRECT` |
| `2` | `mask` | Bit `0` = LED 1 … Bit `6` = LED 7. **`0x7F`** updates all 7 LEDs; **`0x00`** clears all overrides back to the onboard hardware mode |
| `3, 4, 5` | `R0, G0, B0` | LED 1 red, green, blue (`0–255`) |
| `6, 7, 8` | `R1, G1, B1` | LED 2 red, green, blue (`0–255`) |
| `9, 10, 11` | `R2, G2, B2` | LED 3 red, green, blue (`0–255`) |
| `12, 13, 14` | `R3, G3, B3` | LED 4 red, green, blue (`0–255`) |
| `15, 16, 17` | `R4, G4, B4` | LED 5 red, green, blue (`0–255`) |
| `18, 19, 20` | `R5, G5, B5` | LED 6 red, green, blue (`0–255`) |
| `21, 22, 23` | `R6, G6, B6` | LED 7 red, green, blue (`0–255`) |
| `24..32` | `0x00` | Padding |

- **Response:** `resp[3]` = `active_mask` (`0x7F` when active, `0x00` when cleared).

#### C. `0x10` — `VCMD_LED_OVERRIDE` (Fallback for `v1.3..v1.8` & Single-LED Updates)
- **Request:** `[0x08, 0x10, mask, R, G, B, style, 0...]`
  - `mask`: bits `0..6` = LEDs `1..7` (`0x7F` = all 7)
  - `style`: `0` = clear, `1` = steady (`LED_OV_STEADY`), `2` = blink, `3` = breathe
- **Fallback Strategy for `< v1.9`:** Coalesce LEDs sharing identical `(R, G, B)` colors into a
  single `mask` bitset (`1` packet if all 7 LEDs share one color, at most `7` packets if all 7
  differ).

#### D. `0x02` / `0x03` — `VCMD_GET_CONFIG` / `VCMD_SET_CONFIG` (Hardware Modes — RAM Only)
Reads or modifies up to `24` bytes of the 64-byte live configuration struct per call (applied
immediately in RAM, **not** written to flash):

- **Read (`0x02`):** `[0x08, 0x02, offset]` -> `resp[3] = offset`, `resp[4] = len (<= 24)`, `resp[5..5+len-1] = data`.
- **Write (`0x03`):** `[0x08, 0x03, offset, len (<= 24), data...]`.

Relevant lighting offsets in `g_cfg[64]`:

| Offset | Field | Range / Bits | Notes |
|---|---|---|---|
| `23` | `CFGO_FLAGS` | Bit `4` (`0x10`) = `CFG_LED_OFF` | Clear bit `0x10` (preserving bits `0x2F`, e.g. `0x20` Keep-awake!) when activating a non-off hardware mode |
| `27` | `CFGO_LED_BRIGHT` | `0..255` | Global hardware-effect brightness |
| `53` | `CFGO_LED_MODE` | `0..9` | Hardware lighting mode ID (table in Section 4) |
| `54` | `CFGO_LED_SPEED` | `1..10` | Effect animation speed (`1` slowest .. `10` fastest, default `5`) |
| `55..57` | `CFGO_LED_RGB` | `R, G, B` (`0..255`) | Mode-specific color used by `Custom Steady (4)`, `Custom Breathing (5)`, and `Reactive (6)` |

> **Important:** Always preserve non-lighting bits (`0x2F`: axis inversions and `0x20` Keep-awake)
> when modifying `CFGO_FLAGS` (offset `23`) via read-modify-write!

#### E. `0x04` — `VCMD_SAVE` (Commit to Wear-Levelled Flash Journal)
- **Request:** `08 04 00 ...` (33 B)
- **Behavior:** Commits `g_cfg` to the ping-pong wear-levelled flash journal (`0x6200..0x65FF`, 16
  saves per erase) and flashes green twice. Invoke **only** from OpenRGB's `DeviceSaveMode()`.

---

## 3. LED & Zone Topology

The mouse has **7 individually addressable RGB LEDs** arranged in a 3×7 hardware-PWM matrix
(`~1.1 kHz` full-frame refresh, `23.5 kHz` 8-bit column PWM):

| OpenRGB Index | OpenRGB LED Name | `mask` Bit | MCU PWM Column |
|---|---|---|---|
| `0` | `"LED 1"` | `0x01` (`1 << 0`) | `PWM10` (`P2.0`) |
| `1` | `"LED 2"` | `0x02` (`1 << 1`) | `PWM11` (`P2.1`) |
| `2` | `"LED 3"` | `0x04` (`1 << 2`) | `PWM12` (`P2.2`) |
| `3` | `"LED 4"` | `0x08` (`1 << 3`) | `PWM13` (`P2.3`) |
| `4` | `"LED 5"` | `0x10` (`1 << 4`) | `PWM00` (`P3.0`) |
| `5` | `"LED 6"` | `0x20` (`1 << 5`) | `PWM01` (`P3.1`) |
| `6` | `"LED 7"` | `0x40` (`1 << 6`) | `PWM02` (`P3.2`) |

- **OpenRGB Zone Configuration:** Single linear zone `"Mouse LEDs"` (`ZONE_TYPE_LINEAR`,
  `leds_min = 7`, `leds_max = 7`, `leds_count = 7`).
- To see which physical shell diffuser corresponds to `LED 1`..`LED 7`, run
  `python3 host/mouse_gpl_ctl.py led test 1` through `led test 7`.

---

## 4. OpenRGB Mode Mapping

Place **`"Direct"` at `modes[0]`** so `SetCustomMode()` selects real-time software control by
default for OpenRGB SDK / Effects Plugin clients:

| OpenRGB Mode Name | `mode.value` | Firmware Mapping | OpenRGB Flags (`MODE_FLAG_*`) | `color_mode` | Speed | Brightness |
|---|---|---|---|---|---|---|
| `"Direct"` | `0xFF` | `VCMD_LED_DIRECT` (`0x11`, mask `0x7F`) | `HAS_PER_LED_COLOR` | `MODE_COLORS_PER_LED` | – | – (per-LED RGB) |
| `"Off"` | `9` (`LED_MODE_OFF`) | `CFGO_LED_MODE = 9` | `MANUAL_SAVE` | `MODE_COLORS_NONE` | – | – |
| `"Static"` | `4` (`LED_MODE_CUSTOM`) | `CFGO_LED_MODE = 4` + `CFGO_LED_RGB` | `HAS_MODE_SPECIFIC_COLOR \| HAS_BRIGHTNESS \| MANUAL_SAVE` | `MODE_COLORS_MODE_SPECIFIC` (1 color) | – | `0..255` |
| `"Breathing"` | `5` (`LED_MODE_CUSTOM_BR`) | `CFGO_LED_MODE = 5` + `CFGO_LED_RGB` | `HAS_MODE_SPECIFIC_COLOR \| HAS_SPEED \| HAS_BRIGHTNESS \| MANUAL_SAVE` | `MODE_COLORS_MODE_SPECIFIC` (1 color) | `1..10` | `0..255` |
| `"Reactive"` | `6` (`LED_MODE_REACTIVE`) | `CFGO_LED_MODE = 6` + `CFGO_LED_RGB` | `HAS_MODE_SPECIFIC_COLOR \| HAS_SPEED \| HAS_BRIGHTNESS \| MANUAL_SAVE` | `MODE_COLORS_MODE_SPECIFIC` (1 color) | `1..10` | `0..255` |
| `"Rainbow Wave"` | `3` (`LED_MODE_WAVE`) | `CFGO_LED_MODE = 3` | `HAS_SPEED \| HAS_BRIGHTNESS \| MANUAL_SAVE` | `MODE_COLORS_NONE` | `1..10` | `0..255` |
| `"Spectrum Cycle"` | `2` (`LED_MODE_SPECTRUM`) | `CFGO_LED_MODE = 2` | `HAS_SPEED \| HAS_BRIGHTNESS \| MANUAL_SAVE` | `MODE_COLORS_NONE` | `1..10` | `0..255` |
| `"Spectrum Breathing"` | `8` (`LED_MODE_SPEC_BR`) | `CFGO_LED_MODE = 8` | `HAS_SPEED \| HAS_BRIGHTNESS \| MANUAL_SAVE` | `MODE_COLORS_NONE` | `1..10` | `0..255` |
| `"Comet"` | `7` (`LED_MODE_COMET`) | `CFGO_LED_MODE = 7` | `HAS_SPEED \| HAS_BRIGHTNESS \| MANUAL_SAVE` | `MODE_COLORS_NONE` | `1..10` | `0..255` |
| `"DPI Steady"` | `0` (`LED_MODE_DPI`) | `CFGO_LED_MODE = 0` | `HAS_BRIGHTNESS \| MANUAL_SAVE` | `MODE_COLORS_NONE` | – | `0..255` |
| `"DPI Breathing"` | `1` (`LED_MODE_BREATHE`) | `CFGO_LED_MODE = 1` | `HAS_SPEED \| HAS_BRIGHTNESS \| MANUAL_SAVE` | `MODE_COLORS_NONE` | `1..10` | `0..255` |

> **Transitioning out of `"Direct"` Mode:** Whenever `DeviceUpdateMode()` activates a hardware mode
> (`mode.value != 0xFF`), first clear RAM overrides via `ClearDirectOverrides()` (`0x11` with
> `mask = 0x00`, or `0x10` with `mask = 0x7F, style = 0`) so none of the 7 LEDs stay pinned to
> the last Direct frame.

---

## 5. Drop-In C++ OpenRGB Controller (`Controllers/MouseGPLController/`)

Upstream OpenRGB's `OpenRGB.pro` automatically compiles every subfolder under `Controllers/` via
`$$files("Controllers/*.h", true)` and `$$files("Controllers/*.cpp", true)`. Create the five files
below inside `Controllers/MouseGPLController/`:

### 5.1 `Controllers/MouseGPLController/MouseGPLController.h`

```cpp
/*---------------------------------------------------------*\
| MouseGPLController.h                                      |
|                                                           |
|   Driver for Mouse GPL open-source mouse firmware         |
|   (iBUYPOWER Chimera M7 RGB / SINO WEALTH 3402:0200)      |
|                                                           |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>
#include <hidapi.h>
#include "RGBController.h"

#define MOUSE_GPL_VID                   0x3402
#define MOUSE_GPL_PID                   0x0200
#define MOUSE_GPL_INTERFACE             1
#define MOUSE_GPL_USAGE_PAGE            0xFF00
#define MOUSE_GPL_USAGE                 0x0001

#define MOUSE_GPL_REPORT_ID             0x08
#define MOUSE_GPL_PACKET_LEN            33      /* 1-byte report ID + 32-byte payload */
#define MOUSE_GPL_NUM_LEDS              7

enum
{
    MOUSE_GPL_CMD_GET_INFO              = 0x01,
    MOUSE_GPL_CMD_GET_CONFIG            = 0x02,
    MOUSE_GPL_CMD_SET_CONFIG            = 0x03,
    MOUSE_GPL_CMD_SAVE                  = 0x04,
    MOUSE_GPL_CMD_LED_OVERRIDE          = 0x10,
    MOUSE_GPL_CMD_LED_DIRECT            = 0x11,
};

enum
{
    MOUSE_GPL_MODE_DPI_STEADY           = 0,
    MOUSE_GPL_MODE_DPI_BREATHE          = 1,
    MOUSE_GPL_MODE_SPECTRUM             = 2,
    MOUSE_GPL_MODE_WAVE                 = 3,
    MOUSE_GPL_MODE_CUSTOM_STEADY        = 4,
    MOUSE_GPL_MODE_CUSTOM_BREATHE       = 5,
    MOUSE_GPL_MODE_REACTIVE             = 6,
    MOUSE_GPL_MODE_COMET                = 7,
    MOUSE_GPL_MODE_SPECTRUM_BREATHE     = 8,
    MOUSE_GPL_MODE_OFF                  = 9,
    MOUSE_GPL_MODE_DIRECT               = 0xFF,
};

struct MouseGPLState
{
    uint8_t     mode        = MOUSE_GPL_MODE_OFF;
    uint8_t     speed       = 5;
    uint8_t     brightness  = 160;
    uint8_t     r           = 0x00;
    uint8_t     g           = 0x80;
    uint8_t     b           = 0xFF;
    bool        led_off_bit = false;
};

class MouseGPLController
{
public:
    MouseGPLController(hid_device* dev_handle, const char* path);
    ~MouseGPLController();

    bool            Probe();
    bool            ReadState(MouseGPLState& out);

    std::string     GetLocation() const;
    std::string     GetSerialString() const;
    std::string     GetVersionString() const;
    bool            HasBulkDirect() const;

    void            SetDirectFrame(const std::vector<RGBColor>& colors);
    void            SetSingleLED(int led, RGBColor color);
    void            ClearDirectOverrides();
    void            SetHardwareMode(uint8_t hw_mode, uint8_t speed, uint8_t brightness, RGBColor color);
    void            SaveToFlash();

private:
    hid_device*     dev;
    std::string     location;
    std::string     serial;
    uint8_t         fw_major    = 0;
    uint8_t         fw_minor    = 0;
    std::mutex      io_mutex;

    bool            Transact(uint8_t cmd, const uint8_t* args, size_t arg_len, uint8_t resp_out[30]);
};
```

### 5.2 `Controllers/MouseGPLController/MouseGPLController.cpp`

```cpp
/*---------------------------------------------------------*\
| MouseGPLController.cpp                                    |
|                                                           |
|   Driver for Mouse GPL open-source mouse firmware         |
|   (iBUYPOWER Chimera M7 RGB / SINO WEALTH 3402:0200)      |
|                                                           |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include "MouseGPLController.h"
#include <chrono>
#include <cstring>
#include <thread>

using namespace std::chrono_literals;

MouseGPLController::MouseGPLController(hid_device* dev_handle, const char* path)
    : dev(dev_handle), location(path ? path : "")
{
    wchar_t wbuf[128] = {0};
    if(dev && hid_get_serial_number_string(dev, wbuf, 127) == 0)
    {
        for(size_t i = 0; wbuf[i] != 0; i++)
        {
            serial.push_back(static_cast<char>(wbuf[i] & 0x7F));
        }
    }
}

MouseGPLController::~MouseGPLController()
{
    if(dev)
    {
        hid_close(dev);
        dev = nullptr;
    }
}

std::string MouseGPLController::GetLocation() const
{
    return("HID: " + location);
}

std::string MouseGPLController::GetSerialString() const
{
    return(serial);
}

std::string MouseGPLController::GetVersionString() const
{
    return("v" + std::to_string(fw_major) + "." + std::to_string(fw_minor));
}

bool MouseGPLController::HasBulkDirect() const
{
    return(fw_major > 1 || (fw_major == 1 && fw_minor >= 9));
}

bool MouseGPLController::Transact(uint8_t cmd, const uint8_t* args, size_t arg_len, uint8_t resp_out[30])
{
    std::lock_guard<std::mutex> lock(io_mutex);
    if(!dev || arg_len > 31)
    {
        return(false);
    }

    uint8_t req[MOUSE_GPL_PACKET_LEN];
    std::memset(req, 0, sizeof(req));
    req[0] = MOUSE_GPL_REPORT_ID;
    req[1] = cmd;
    if(args && arg_len > 0)
    {
        std::memcpy(&req[2], args, arg_len);
    }

    if(hid_send_feature_report(dev, req, MOUSE_GPL_PACKET_LEN) < 0)
    {
        return(false);
    }

    for(int attempt = 0; attempt < 100; attempt++)
    {
        uint8_t r[MOUSE_GPL_PACKET_LEN];
        std::memset(r, 0, sizeof(r));
        r[0] = MOUSE_GPL_REPORT_ID;

        int got = hid_get_feature_report(dev, r, MOUSE_GPL_PACKET_LEN);
        if(got < 3)
        {
            return(false);
        }
        /* Some platforms strip byte 0 report ID if got == 32; normalize offset */
        const uint8_t* p = (r[0] == MOUSE_GPL_REPORT_ID) ? &r[1] : &r[0];
        if(p[0] == cmd && p[1] != 0x01)
        {
            if(p[1] != 0x00)
            {
                return(false);
            }
            if(resp_out)
            {
                std::memcpy(resp_out, &p[2], 30);
            }
            return(true);
        }
        std::this_thread::sleep_for(1ms);
    }
    return(false);
}

bool MouseGPLController::Probe()
{
    uint8_t r[30] = {0};
    if(!Transact(MOUSE_GPL_CMD_GET_INFO, nullptr, 0, r))
    {
        return(false);
    }
    if(r[0] != 'M' || r[1] != 'G')
    {
        return(false);
    }
    fw_major = r[2];
    fw_minor = r[3];
    /* Require v1.3+ (per-LED HID override support) */
    return(fw_major > 1 || (fw_major == 1 && fw_minor >= 3));
}

bool MouseGPLController::ReadState(MouseGPLState& out)
{
    uint8_t r1[30] = {0};
    uint8_t r2[30] = {0};
    uint8_t off1   = 23;    /* reads bytes 23..46 (FLAGS at 23, LED_BRIGHT at 27) */
    uint8_t off2   = 48;    /* reads bytes 48..63 (LED_MODE 53, SPEED 54, RGB 55..57) */

    if(!Transact(MOUSE_GPL_CMD_GET_CONFIG, &off1, 1, r1) || r1[1] < 5)
    {
        return(false);
    }
    if(!Transact(MOUSE_GPL_CMD_GET_CONFIG, &off2, 1, r2) || r2[1] < 10)
    {
        return(false);
    }

    const uint8_t flags = r1[2 + (23 - 23)];
    out.led_off_bit     = (flags & 0x10) != 0;
    out.brightness      = r1[2 + (27 - 23)];
    out.mode            = r2[2 + (53 - 48)];
    out.speed           = r2[2 + (54 - 48)];
    out.r               = r2[2 + (55 - 48)];
    out.g               = r2[2 + (56 - 48)];
    out.b               = r2[2 + (57 - 48)];
    return(true);
}

void MouseGPLController::SetDirectFrame(const std::vector<RGBColor>& colors)
{
    const size_t n = (colors.size() < MOUSE_GPL_NUM_LEDS) ? colors.size() : MOUSE_GPL_NUM_LEDS;
    if(HasBulkDirect())
    {
        /* v1.9+: all 7 LEDs in 1 single Feature Report 8 packet (0x11) */
        uint8_t args[1 + MOUSE_GPL_NUM_LEDS * 3];
        std::memset(args, 0, sizeof(args));
        args[0] = 0x7F;
        for(size_t i = 0; i < n; i++)
        {
            args[1 + i * 3 + 0] = static_cast<uint8_t>(RGBGetRValue(colors[i]));
            args[1 + i * 3 + 1] = static_cast<uint8_t>(RGBGetGValue(colors[i]));
            args[1 + i * 3 + 2] = static_cast<uint8_t>(RGBGetBValue(colors[i]));
        }
        Transact(MOUSE_GPL_CMD_LED_DIRECT, args, sizeof(args), nullptr);
        return;
    }

    /* v1.3..v1.8 fallback: coalesce identical RGB values into 7-bit masks via 0x10 */
    uint8_t remaining = static_cast<uint8_t>((1u << n) - 1u);
    for(size_t i = 0; i < n && remaining != 0; i++)
    {
        if(!(remaining & (1u << i)))
        {
            continue;
        }
        uint8_t mask = static_cast<uint8_t>(1u << i);
        for(size_t j = i + 1; j < n; j++)
        {
            if((remaining & (1u << j)) && colors[j] == colors[i])
            {
                mask |= static_cast<uint8_t>(1u << j);
            }
        }
        remaining = static_cast<uint8_t>(remaining & ~mask);
        uint8_t args[5] = {
            mask,
            static_cast<uint8_t>(RGBGetRValue(colors[i])),
            static_cast<uint8_t>(RGBGetGValue(colors[i])),
            static_cast<uint8_t>(RGBGetBValue(colors[i])),
            1 /* LED_OV_STEADY */
        };
        Transact(MOUSE_GPL_CMD_LED_OVERRIDE, args, sizeof(args), nullptr);
    }
}

void MouseGPLController::SetSingleLED(int led, RGBColor color)
{
    if(led < 0 || led >= MOUSE_GPL_NUM_LEDS)
    {
        return;
    }
    uint8_t args[5] = {
        static_cast<uint8_t>(1u << led),
        static_cast<uint8_t>(RGBGetRValue(color)),
        static_cast<uint8_t>(RGBGetGValue(color)),
        static_cast<uint8_t>(RGBGetBValue(color)),
        1 /* LED_OV_STEADY */
    };
    Transact(MOUSE_GPL_CMD_LED_OVERRIDE, args, sizeof(args), nullptr);
}

void MouseGPLController::ClearDirectOverrides()
{
    if(HasBulkDirect())
    {
        uint8_t mask = 0x00;
        Transact(MOUSE_GPL_CMD_LED_DIRECT, &mask, 1, nullptr);
    }
    else
    {
        uint8_t args[5] = { 0x7F, 0, 0, 0, 0 };
        Transact(MOUSE_GPL_CMD_LED_OVERRIDE, args, sizeof(args), nullptr);
    }
}

void MouseGPLController::SetHardwareMode(uint8_t hw_mode, uint8_t speed, uint8_t brightness, RGBColor color)
{
    ClearDirectOverrides();

    /* Read-modify-write CFGO_FLAGS (23) so keep-awake & axis flags (0x2F) are preserved */
    uint8_t r[30] = {0};
    uint8_t off_flags = 23;
    if(Transact(MOUSE_GPL_CMD_GET_CONFIG, &off_flags, 1, r) && r[1] >= 1)
    {
        uint8_t new_flags = static_cast<uint8_t>(r[2] & ~0x10u);
        if(new_flags != r[2])
        {
            uint8_t w_flags[3] = { 23, 1, new_flags };
            Transact(MOUSE_GPL_CMD_SET_CONFIG, w_flags, sizeof(w_flags), nullptr);
        }
    }

    uint8_t w_bright[3] = { 27, 1, brightness };
    Transact(MOUSE_GPL_CMD_SET_CONFIG, w_bright, sizeof(w_bright), nullptr);

    uint8_t w_tail[7] = {
        53, 5,
        hw_mode,
        speed,
        static_cast<uint8_t>(RGBGetRValue(color)),
        static_cast<uint8_t>(RGBGetGValue(color)),
        static_cast<uint8_t>(RGBGetBValue(color))
    };
    Transact(MOUSE_GPL_CMD_SET_CONFIG, w_tail, sizeof(w_tail), nullptr);
}

void MouseGPLController::SaveToFlash()
{
    Transact(MOUSE_GPL_CMD_SAVE, nullptr, 0, nullptr);
}
```

### 5.3 `Controllers/MouseGPLController/RGBController_MouseGPL.h`

```cpp
/*---------------------------------------------------------*\
| RGBController_MouseGPL.h                                  |
|                                                           |
|   OpenRGB RGBController for Mouse GPL firmware            |
|   (iBUYPOWER Chimera M7 RGB / SINO WEALTH 3402:0200)      |
|                                                           |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#pragma once

#include "RGBController.h"
#include "MouseGPLController.h"

class RGBController_MouseGPL : public RGBController
{
public:
    explicit RGBController_MouseGPL(MouseGPLController* controller_ptr);
    ~RGBController_MouseGPL();

    void SetupZones() override;
    void ResizeZone(int zone, int new_size) override;

    void DeviceUpdateLEDs() override;
    void UpdateZoneLEDs(int zone) override;
    void UpdateSingleLED(int led) override;

    void DeviceUpdateMode() override;
    void DeviceSaveMode() override;
    void SetCustomMode() override;

private:
    MouseGPLController* controller;
};
```

### 5.4 `Controllers/MouseGPLController/RGBController_MouseGPL.cpp`

```cpp
/*---------------------------------------------------------*\
| RGBController_MouseGPL.cpp                                |
|                                                           |
|   OpenRGB RGBController for Mouse GPL firmware            |
|   (iBUYPOWER Chimera M7 RGB / SINO WEALTH 3402:0200)      |
|                                                           |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include "RGBController_MouseGPL.h"

RGBController_MouseGPL::RGBController_MouseGPL(MouseGPLController* controller_ptr)
    : controller(controller_ptr)
{
    name        = "iBUYPOWER Chimera M7 RGB (Mouse GPL)";
    vendor      = "MouseGPL";
    type        = DEVICE_TYPE_MOUSE;
    description = "Mouse GPL Open-Source Firmware HID Device (3402:0200)";
    version     = controller->GetVersionString();
    serial      = controller->GetSerialString();
    location    = controller->GetLocation();

    MouseGPLState st;
    controller->ReadState(st);
    const RGBColor init_color = ToRGBColor(st.r, st.g, st.b);

    auto add_mode = [&](const char* mname, int val, unsigned int flags, unsigned int cmode)
    {
        mode m;
        m.name       = mname;
        m.value      = val;
        m.flags      = flags;
        m.color_mode = cmode;
        if(flags & MODE_FLAG_HAS_SPEED)
        {
            m.speed_min = 1;
            m.speed_max = 10;
            m.speed     = st.speed;
        }
        if(flags & MODE_FLAG_HAS_BRIGHTNESS)
        {
            m.brightness_min = 0;
            m.brightness_max = 255;
            m.brightness     = st.brightness;
        }
        if(cmode == MODE_COLORS_MODE_SPECIFIC)
        {
            m.colors_min = 1;
            m.colors_max = 1;
            m.colors.resize(1, init_color);
        }
        modes.push_back(m);
    };

    /* modes[0] MUST be "Direct" for SetCustomMode() and Effects Plugin streaming */
    add_mode("Direct",             MOUSE_GPL_MODE_DIRECT,           MODE_FLAG_HAS_PER_LED_COLOR,                                                             MODE_COLORS_PER_LED);
    add_mode("Off",                MOUSE_GPL_MODE_OFF,              MODE_FLAG_MANUAL_SAVE,                                                                   MODE_COLORS_NONE);
    add_mode("Static",             MOUSE_GPL_MODE_CUSTOM_STEADY,    MODE_FLAG_HAS_MODE_SPECIFIC_COLOR | MODE_FLAG_HAS_BRIGHTNESS | MODE_FLAG_MANUAL_SAVE,    MODE_COLORS_MODE_SPECIFIC);
    add_mode("Breathing",          MOUSE_GPL_MODE_CUSTOM_BREATHE,   MODE_FLAG_HAS_MODE_SPECIFIC_COLOR | MODE_FLAG_HAS_SPEED | MODE_FLAG_HAS_BRIGHTNESS | MODE_FLAG_MANUAL_SAVE, MODE_COLORS_MODE_SPECIFIC);
    add_mode("Reactive",           MOUSE_GPL_MODE_REACTIVE,         MODE_FLAG_HAS_MODE_SPECIFIC_COLOR | MODE_FLAG_HAS_SPEED | MODE_FLAG_HAS_BRIGHTNESS | MODE_FLAG_MANUAL_SAVE, MODE_COLORS_MODE_SPECIFIC);
    add_mode("Rainbow Wave",       MOUSE_GPL_MODE_WAVE,             MODE_FLAG_HAS_SPEED | MODE_FLAG_HAS_BRIGHTNESS | MODE_FLAG_MANUAL_SAVE,                  MODE_COLORS_NONE);
    add_mode("Spectrum Cycle",     MOUSE_GPL_MODE_SPECTRUM,         MODE_FLAG_HAS_SPEED | MODE_FLAG_HAS_BRIGHTNESS | MODE_FLAG_MANUAL_SAVE,                  MODE_COLORS_NONE);
    add_mode("Spectrum Breathing", MOUSE_GPL_MODE_SPECTRUM_BREATHE, MODE_FLAG_HAS_SPEED | MODE_FLAG_HAS_BRIGHTNESS | MODE_FLAG_MANUAL_SAVE,                  MODE_COLORS_NONE);
    add_mode("Comet",              MOUSE_GPL_MODE_COMET,            MODE_FLAG_HAS_SPEED | MODE_FLAG_HAS_BRIGHTNESS | MODE_FLAG_MANUAL_SAVE,                  MODE_COLORS_NONE);
    add_mode("DPI Steady",         MOUSE_GPL_MODE_DPI_STEADY,       MODE_FLAG_HAS_BRIGHTNESS | MODE_FLAG_MANUAL_SAVE,                                        MODE_COLORS_NONE);
    add_mode("DPI Breathing",      MOUSE_GPL_MODE_DPI_BREATHE,      MODE_FLAG_HAS_SPEED | MODE_FLAG_HAS_BRIGHTNESS | MODE_FLAG_MANUAL_SAVE,                  MODE_COLORS_NONE);

    /* Sync OpenRGB's active mode dropdown to the mouse's actual current mode */
    active_mode = 1; /* Off fallback */
    const int cur_val = st.led_off_bit ? MOUSE_GPL_MODE_OFF : st.mode;
    for(size_t i = 0; i < modes.size(); i++)
    {
        if(modes[i].value == cur_val)
        {
            active_mode = static_cast<int>(i);
            break;
        }
    }

    SetupZones();
}

RGBController_MouseGPL::~RGBController_MouseGPL()
{
    delete controller;
}

void RGBController_MouseGPL::SetupZones()
{
    zone mouse_zone;
    mouse_zone.name       = "Mouse LEDs";
    mouse_zone.type       = ZONE_TYPE_LINEAR;
    mouse_zone.leds_min   = MOUSE_GPL_NUM_LEDS;
    mouse_zone.leds_max   = MOUSE_GPL_NUM_LEDS;
    mouse_zone.leds_count = MOUSE_GPL_NUM_LEDS;
    mouse_zone.matrix_map = nullptr;
    zones.push_back(mouse_zone);

    for(unsigned int i = 0; i < MOUSE_GPL_NUM_LEDS; i++)
    {
        led l;
        l.name  = "LED " + std::to_string(i + 1);
        l.value = i;
        leds.push_back(l);
    }

    SetupColors();
}

void RGBController_MouseGPL::ResizeZone(int /*zone*/, int /*new_size*/)
{
    /* Fixed 7-LED topology */
}

void RGBController_MouseGPL::DeviceUpdateLEDs()
{
    if(modes[active_mode].value == MOUSE_GPL_MODE_DIRECT)
    {
        controller->SetDirectFrame(colors);
    }
}

void RGBController_MouseGPL::UpdateZoneLEDs(int /*zone*/)
{
    DeviceUpdateLEDs();
}

void RGBController_MouseGPL::UpdateSingleLED(int led)
{
    if(modes[active_mode].value == MOUSE_GPL_MODE_DIRECT && led >= 0 && static_cast<size_t>(led) < colors.size())
    {
        controller->SetSingleLED(led, colors[led]);
    }
}

void RGBController_MouseGPL::DeviceUpdateMode()
{
    const mode& m = modes[active_mode];
    if(m.value == MOUSE_GPL_MODE_DIRECT)
    {
        controller->SetDirectFrame(colors);
        return;
    }

    const uint8_t  spd = (m.flags & MODE_FLAG_HAS_SPEED)      ? static_cast<uint8_t>(m.speed)      : 5;
    const uint8_t  bri = (m.flags & MODE_FLAG_HAS_BRIGHTNESS) ? static_cast<uint8_t>(m.brightness) : 160;
    const RGBColor col = (!m.colors.empty())                  ? m.colors[0]                        : ToRGBColor(0x00, 0x80, 0xFF);
    controller->SetHardwareMode(static_cast<uint8_t>(m.value), spd, bri, col);
}

void RGBController_MouseGPL::DeviceSaveMode()
{
    DeviceUpdateMode();
    controller->SaveToFlash();
}

void RGBController_MouseGPL::SetCustomMode()
{
    active_mode = 0; /* "Direct" */
}
```

### 5.5 `Controllers/MouseGPLController/MouseGPLControllerDetect.cpp`

```cpp
/*---------------------------------------------------------*\
| MouseGPLControllerDetect.cpp                              |
|                                                           |
|   Detector for Mouse GPL open-source mouse firmware       |
|   (iBUYPOWER Chimera M7 RGB / SINO WEALTH 3402:0200)      |
|                                                           |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include "Detector.h"
#include "MouseGPLController.h"
#include "RGBController_MouseGPL.h"
#include "ResourceManager.h"
#include <hidapi.h>

void DetectMouseGPLControllers(hid_device_info* info, const std::string& name)
{
    if(!info || !info->path)
    {
        return;
    }

    /*----------------------------------------------------------------------*\
    | Linux hidapi-hidraw enumerates both 0xFF00/0x0001 collections          |
    | (Report 5 ISP + Report 8 Vendor) with the same /dev/hidrawN path.      |
    | Deduplicate against already-registered controllers in this scan.       |
    \*----------------------------------------------------------------------*/
    const std::string location = "HID: " + std::string(info->path);
    for(RGBController* existing : ResourceManager::get()->GetRGBControllers())
    {
        if(existing && existing->location == location)
        {
            return;
        }
    }

    hid_device* dev = hid_open_path(info->path);
    if(!dev)
    {
        return;
    }

    /*----------------------------------------------------------------------*\
    | Probe Feature Report 8 VCMD_GET_INFO ('M','G').                        |
    | - Windows Report 5 collection handle rejects Report 8 (-1) cleanly.    |
    | - Stock Sino Wealth 3402:0200 firmware lacks 'M','G' and is ignored.   |
    | - Never touches Feature Report 5 (0x75 = ISP bootloader entry).        |
    \*----------------------------------------------------------------------*/
    MouseGPLController* controller = new MouseGPLController(dev, info->path);
    if(!controller->Probe())
    {
        delete controller;
        return;
    }

    RGBController_MouseGPL* rgb_controller = new RGBController_MouseGPL(controller);
    rgb_controller->name = name;
    ResourceManager::get()->RegisterRGBController(rgb_controller);
}

REGISTER_HID_DETECTOR_IPU(
    "iBUYPOWER Chimera M7 RGB (Mouse GPL)",
    DetectMouseGPLControllers,
    MOUSE_GPL_VID,
    MOUSE_GPL_PID,
    MOUSE_GPL_INTERFACE,
    MOUSE_GPL_USAGE_PAGE,
    MOUSE_GPL_USAGE
);
```

---

## 6. Build, `udev`, and Testing Guide

### 6.1 Building OpenRGB with `MouseGPLController`

```sh
git clone https://gitlab.com/CalcProgrammer1/OpenRGB.git
cd OpenRGB
# Copy Controllers/MouseGPLController/*.{h,cpp} into Controllers/MouseGPLController/
qmake OpenRGB.pro          # or qmake6 / cmake -B build if using CMake branch
make -j"$(nproc)"
```

*(If building an OpenRGB branch that uses `CMakeLists.txt` instead of `OpenRGB.pro` wildcard
globbing, ensure `Controllers/MouseGPLController/*.cpp` is included in the controller sources glob
or `CMakeLists.txt` list.)*

### 6.2 Linux `udev` Permissions

Either install this repository's [`udev/63-sinowealth-mouse.rules`](../udev/63-sinowealth-mouse.rules)
(which already grants `TAG+="uaccess"` to `3402:0200` `hidraw` and `usb_device` nodes), or generate
OpenRGB's rules directly from your compiled binary:

```sh
sudo ./openrgb --generate-udev-rules /etc/udev/rules.d/60-openrgb.rules
sudo udevadm control --reload-rules && sudo udevadm trigger
```

### 6.3 Verification Checklist

1. **Single Device Enumeration:** Run `./openrgb --list-devices` and confirm **exactly one**
   `iBUYPOWER Chimera M7 RGB (Mouse GPL)` device is listed with `Version: v1.9`, `Serial: GPLv3-MG10`,
   `Zone: Mouse LEDs (7 LEDs)`, and the current active hardware mode (`Off` by default).
2. **`Direct` 60 FPS Streaming (Zero Flash Writes):** Select `Direct` mode (or attach OpenRGB
   Effects Plugin / Python `openrgb-python` SDK at 60 FPS), verify all 7 LEDs animate independently
   with no tearing, and confirm `mouse_gpl_ctl.py info` shows `save generation` **unchanged**.
3. **Hardware Modes & Clean Override Release:** Switch from `Direct` to `Rainbow Wave`, `Static`,
   and `Off` in OpenRGB; verify `Direct` overrides clear automatically and `Keep-awake` status in
   `mouse_gpl_ctl.py info` remains untouched.
4. **Save to Device:** Click **Save to Device** in OpenRGB; verify the mouse flashes green twice
   and `save generation` increments by `1`.
