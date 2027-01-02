# AI & Maintainer Handover Guide

Technical reference, safety invariants, verification workflow, hardware flash procedure, and
release runbook for AI coding agents and human maintainers working on the **Mouse GPL firmware**
(iBUYPOWER Chimera M7 RGB / SINO WEALTH Wired Gaming Mouse, USB `3402:0200`).

Read this document alongside [`docs/LESSONS_LEARNED.md`](LESSONS_LEARNED.md),
[`docs/HARDWARE.md`](HARDWARE.md), and [`docs/HID_PROTOCOL.md`](HID_PROTOCOL.md) before modifying
firmware, ISP flashing logic, or tests.

---

## 1. Project Scope & Clean-Room Boundary

- **Target hardware:** SINO WEALTH Wired Gaming Mouse (`3402:0200`, ISP bootloader `0603:1020`),
  Sino Wealth SH68F90x-family 1T 8051 MCU @ 24 MHz, 32 KiB SSP flash, 256 B IRAM, 2 KiB XRAM,
  PixArt PAW3212-class 3-wire optical sensor, 8 active-low buttons, quadrature scroll wheel, and
  3×7 multiplexed RGB PWM LED matrix.
- **License:** GPL-3.0-or-later ([`LICENSE`](../LICENSE)).
- **Clean-room rule (strict):** Never copy, commit, or distribute proprietary factory dumps
  (`factory_full_32k.bin`, `factory_firmware_28k.bin`, `bootloader_local.bin`). Local dumps live
  outside this repository (e.g. `../factory/factory_full_32k.bin`) solely to supply the 4 KiB
  bootloader (`0x7000..0x7FFF`) for `uCsim` and WebHID backup/restore simulation. Only clean-room
  GPL outputs (`release/mouse_gpl_isp.bin` and `release/mouse_gpl_studio.html`) are tracked in git.

---

## 2. Firmware Architecture & Execution Contexts

The firmware is compiled with `sdcc -mmcs51 --model-small --std-c11 --opt-code-size` and runs
across five strictly non-overlapping contexts (verified statically by
[`tools/sim_verify.py`](../tools/sim_verify.py)):

| Context | File | Trigger / Rate | Responsibilities |
|---|---|---|---|
| `early_boot_init` | `firmware/main.c` | Cold boot (`__sdcc_external_startup`, Page 0 `< 0x0400`) | Starts 24 MHz PLL + USB LDO, initializes GPIOs, checks raw mouse buttons; if any button is held, jumps immediately to ISP (`0x7B00`). Returns `1` so SDCC skips `MOVX @Ri` startup loops. |
| `timer2_isr` | `firmware/main.c` | `__interrupt(0)` (`0x0003`), 1 kHz | Reloads/clears `TF2`, increments `g_ms`, sets `g_tick_1ms = 1`. |
| `usb_isr` | `firmware/usb.c` | `__interrupt(7)` (`0x003B`), event-driven | Handles USB bus reset, suspend/resume (`USBIE1` `0x57` <-> `0x5D`), EP0 control requests (`SETUP`, descriptors, `GET_REPORT`, `SET_REPORT` for report 5 ISP request & report 8 vendor buffer), and EP1/EP2 IN completion flags. |
| `led_isr` | `firmware/led.c` | `__interrupt(12)` (`0x0063`), PWM4 ~3.3 kHz (~300 µs/row) | Blanks rows (`P6 |= 0x38`), loads 7 PWM duty registers + `PWMxxCON` constants from `__idata g_led_fb[row][0..6]`, enables one active-low colour row (`P6.3` R / `P6.4` G / `P6.5` B). |
| `main()` loop | `firmware/main.c`, `vendor.c`, `sensor.c`, `config.c`, `led.c` | Continuous super-loop + `g_tick_1ms` 1 kHz frame | Polls quadrature wheel every iteration (~20+ kHz); executes `vendor_poll()` on `g_vendor_pending` (including flash saves); on each 1 ms tick runs first-boot 10 s USB failsafe / 3 s `0x6600` commit, eager button debounce + action dispatch, macro engine, PAW3212 motion read + CPI/sniper sync, keep-awake nudges, USB remote wakeup, 3 s on-mouse autosave, LED effect frame render, EP1/EP2 HID report TX, and worst-tick timing. |

---

## 3. Memory Maps (v1.9 Baseline)

### 3.1 32 KiB Flash Layout (512-byte erase sectors; erased state = `0x00`)

| Address Range | Size | Owner / Purpose |
|---|---|---|
| `0x0000..0x0065` | ~102 B | Reset (`LJMP __sdcc_gsinit_startup` relocated by ISP to `0x6FFB`) & interrupt vectors (`0x0003` Timer2, `0x003B` USB, `0x0063` PWM4). |
| `0x0066..0x03FF` | < 1 KiB | **Page-0 recovery zone:** `isp_jump`, `clock_and_ldo_init`, `gpio_init`, `input_read_buttons_raw`, `early_boot_init`, `__sdcc_external_startup` (must stay `< 0x0400`). |
| `0x0000..0x5FFF` | 24 KiB max | Firmware code & const tables (`v1.9` uses `12,766 B`, highest address `0x322F`, > 11.7 KiB free). |
| `0x6000..0x61FF` | 512 B | 8 × 64 B macro slots (`NVM_MACRO_ADDR`). |
| `0x6200..0x65FF` | 1,024 B | Config wear-levelling journal: 2 × 512 B ping-pong sectors × 8 × 64 B slots (`NVM_CFG_A_ADDR`, `NVM_CFG_B_ADDR`). |
| `0x6600..0x67FF` | 512 B | First-boot verified flag (`0x6600 == 0xA5` after 3 s enumerated; `0x00` on fresh flash arms 10 s auto-ISP fallback). |
| `0x6800..0x6FFA` | 2,043 B | Reserved (`0x00`). |
| `0x6FFB..0x6FFD` | 3 B | Bootloader-managed `LJMP` target (written by `SHXSD2962` ISP `0x55` + page-0 `0x77`). |
| `0x7000..0x7FFF` | 4,096 B | Factory `SHXSD2962` USB ISP bootloader (`0603:1020`) — **read-only, never touched**. |

### 3.2 256 B IRAM & 2,048 B XRAM Layout (`build/firmware.mem`)

- **IRAM `0x00..0x1F`:** Register bank 0 (`0x00..0x07`) + compiler scratch/locals.
- **IRAM `0x20..0x23`:** Bit-addressable flags (`__bit` state in `main.c`, `usb.c`, `led.c`).
- **IRAM `0x24..0x63`:** Direct `__data` hot scalars + SDCC static local overlay (`Q`) segment.
- **IRAM `0x66..0x7A`:** `__idata uint8_t g_led_fb[3][7]` (21-byte RGB PWM duty framebuffer).
- **IRAM `0x7B..0xFF`:** Hardware stack (**133 B available**; `sim_verify.py` enforces a hard floor).
- **XRAM `0x0000..0x035B`:** `860 B` of `2,048 B` used (`g_cfg`, `g_macros`, `g_vendor_req`/`resp`,
  LED override arrays). Note: `0xFF80..0xFFFF` maps hardware PWM registers (`XPAGE` high), and
  setting `INSCON = 0x80` temporarily swaps the USB endpoint FIFO RAM window into `MOVX` space.

---

## 4. Six Non-Negotiable Safety Invariants

Every firmware or tooling change **must** preserve all six invariants below:

1. **Never touch `0x7000..0x7FFF` or spill code into `0x6000..0x6FFF`:** Code must end strictly
   below `0x6000`, and `0x6000..0x6FFF` in `mouse_gpl_isp.bin` must be all `0x00` (so `0x6600`
   starts cleared and first-boot 10 s auto-ISP recovery is armed).
2. **Preserve both ISP entry paths (Page-0 held button + Feature Report 5 `0x75`):**
   `early_boot_init` and `isp_jump` (`CLR EA; MOV B,#0xA5; MOV A,#0x5A; LJMP 0x7B00`) must link at
   `< 0x0400`, and Interface 1 Feature Report 5 byte `0x75` must set `g_isp_req` so `sinowisp` and
   WebHID Studio can always re-enter ISP without opening the mouse.
3. **Keep `__sdcc_external_startup()` returning `1` and `l_XINIT == 0`:** Never add non-zero
   compile-time initializers to `__xdata` variables (`__xdata uint8_t foo = 1;` is forbidden);
   initialize `__xdata` state explicitly in C functions instead so SDCC never emits `MOVX @Ri`
   (which corrupts GPIO `P3` at SFR `0xA0`).
4. **Keep ISR call graphs completely disjoint:** `main()`, `usb_isr()`, `timer2_isr()`, and
   `led_isr()` must never call the same C helper function (nor pull in non-reentrant SDCC library
   helpers inside an ISR). Do heavy work (vendor commands, flash SSP writes, LED animations) in the
   main loop, communicating with ISRs via `volatile` flags.
5. **Preserve SIE `USBIF1` two-step clear & `USBIE1` active/suspend masks:** In `usb.c`, clear
   `USBIF1_SETUP` before `USBIF1_OW | USBIF1_OVER`, clear `OW | OVER` before `EP0CON |= OEPRDY`,
   and keep `USBIE1` switching between `0x57` (active, no 1 kHz `SOF` IRQ) and `0x5D` (suspended,
   no 3 ms `SUSP` IRQ storm).
6. **Guard `0x6FFB` when leaving ISP in host/WebHID flashers:** Because bootloader command `0x55`
   writes `0x02` to `0x6FFB` immediately, any tool that sends `0x55` and then aborts on an erased
   or non-bootable chip must send `0x45` (Erase) rather than `0x5A` (Reboot).

---

## 5. Build, Verification & Hardware Flash Procedures

### 5.1 Required Pre-Commit Verification (`make web`)

Run from the repository root (`gpl/`):

```sh
make clean && make web
```

`make web` runs the entire pipeline in order:
1. Compiles all 6 firmware C modules with SDCC (`build/firmware.ihx`).
2. Runs [`tools/make_image.py`](../tools/make_image.py): checks code `< 0x6000`, vectors at
   `0x0000`/`0x0003`/`0x003B`, ISP jump sequence `75 F0 A5 74 5A 02 7B 00`, HID descriptors, and
   erased NVM `0x6000..0x6FFF`; builds `build/mouse_gpl_isp.bin` (28 KiB) and
   `build/mouse_gpl_sim_32k.hex` (32 KiB, merging `../factory/factory_full_32k.bin`'s bootloader
   slice if available or an open stub).
3. Runs [`tools/sim_verify.py`](../tools/sim_verify.py): checks `l_XINIT == 0`, stack headroom,
   Page-0 `< 0x0400` placement of boot recovery functions, absence of `__mulint`, disjoint ISR call
   graphs, and 7 `ucsim_51` runtime tests (held-button ISP jump, 10 s unenumerated failsafe,
   normal enumeration + 3 s `0x6600` commit + `USBIE1=0x57`, Feature Report 5 `0x75` ISP jump,
   vendor protocol + flash journal + defaults macro-keep + live tick load + back-to-back 0 ms
   consumer taps, and quadrature wheel decoding).
4. Runs [`tools/embed_firmware_html.py`](../tools/embed_firmware_html.py) to produce
   `release/mouse_gpl_studio.html` and copies `release/mouse_gpl_isp.bin`.
5. Runs [`web/test/run_studio_test.mjs`](../web/test/run_studio_test.mjs) in headless Chrome
   against [`web/test/mock_hid.js`](../web/test/mock_hid.js) across Scenarios A (full configurator
   UI round-trip), B (stock -> GPL flash & restore), C (settings migration across reflash), and D
   (erased-chip detection & `0x45` safe-leave guard).

### 5.2 Flashing Physical Hardware Safely (Preserving User Settings)

Because `sinowisp write` erases `0x0000..0x6FFF` (including `0x6000..0x65FF` NVM), back up and
restore the user's live settings when flashing from the CLI (WebHID Studio's "Keep my settings"
checkbox does this automatically in the browser):

```sh
# 1. Back up raw 64-byte config + 8x64-byte macro slots before flashing
python3 -c '
import json, sys; sys.path.insert(0, "host"); import mouse_gpl_ctl as ctl
with ctl.Mouse() as m:
    d = {"cfg": m.get_cfg().hex(), "macs": [m.get_macro(s).hex() for s in range(8)]}
open("/tmp/mouse_gpl_backup.json", "w").write(json.dumps(d))
'

# 2. Check and flash (switches 3402:0200 -> 0603:1020 automatically via report 5 0x75)
make flash SINOWISP=/path/to/sinowisp

# 3. Restore config & macros and persist to flash journal
python3 -c '
import json, sys, time; sys.path.insert(0, "host"); import mouse_gpl_ctl as ctl
for _ in range(30):
    try: m = ctl.Mouse(); break
    except SystemExit: time.sleep(0.2)
with m:
    d = json.load(open("/tmp/mouse_gpl_backup.json"))
    m.set_cfg(0, bytes.fromhex(d["cfg"]))
    for s, hx in enumerate(d["macs"]):
        b = bytes.fromhex(hx)
        if b[0]: m.set_macro(s, b)
    m.request(0x04)  # VCMD_SAVE
'

# 4. Verify hardware version, sensor ID 0x30, and < 600 us worst tick time
python3 host/mouse_gpl_ctl.py info
python3 host/mouse_gpl_ctl.py live
```

---

## 6. Versioning & GitHub Release Runbook

GitHub Releases are published automatically by
[`.github/workflows/release.yml`](../.github/workflows/release.yml) whenever a `v*` tag is pushed.
CI does **not** recompile the firmware (because CI does not have the non-distributable bootloader
dump); it publishes the pre-verified `release/mouse_gpl_studio.html` and
`release/mouse_gpl_isp.bin` committed in the repository using `docs/releases/<TAG>.md` as release
notes.

To cut a new release `vX.Y`:

1. Update `FW_VER_MAJOR` / `FW_VER_MINOR` in [`firmware/protocol.h`](../firmware/protocol.h).
2. Update the expected version in [`web/test/mock_hid.js`](../web/test/mock_hid.js) and
   [`web/test/run_studio_test.mjs`](../web/test/run_studio_test.mjs).
3. Run `make clean && make web` and confirm every static, simulator, and headless-Chrome check
   passes.
4. Compute `sha256sum release/mouse_gpl_isp.bin` and create `docs/releases/vX.Y.md` modeled on
   [`docs/releases/v1.9.md`](releases/v1.9.md) (note: starting any line with `Pre-release.` tells
   `release.yml` to pass `--prerelease` to `gh release create`; omit it for hardware-tested
   releases).
5. Audit `git status` to ensure no proprietary dumps or temporary files are present, commit all
   files (including `release/` and `docs/releases/vX.Y.md`), tag, and push:
   ```sh
   git add -A
   git commit -m "vX.Y: <concise summary>"
   git tag -a vX.Y -m "Mouse GPL firmware vX.Y"
   git push origin main vX.Y
   ```
6. Verify the GitHub Actions `release` workflow succeeds (`gh run list` / `gh release view vX.Y`).

---

## 7. Where to Edit When Extending Features

- **Add or extend a vendor HID command:**
  1. Define `VCMD_*` / struct fields in [`firmware/protocol.h`](../firmware/protocol.h) (keep
     `cfg_t` exactly `64` bytes; `sim_verify.py` / SDCC `_Static_assert` checks size).
  2. Implement main-loop handling in [`firmware/vendor.c`](../firmware/vendor.c) and clamping in
     `config_sanitize()` ([`firmware/config.c`](../firmware/config.c)).
  3. Update [`host/mouse_gpl_ctl.py`](../host/mouse_gpl_ctl.py),
     [`web/mouse_gpl_studio.html`](../web/mouse_gpl_studio.html), and
     [`docs/HID_PROTOCOL.md`](HID_PROTOCOL.md).
  4. Mirror the behavior in [`web/test/mock_hid.js`](../web/test/mock_hid.js), add test assertions
     in [`tools/sim_verify.py`](../tools/sim_verify.py) and
     [`web/test/run_studio_test.mjs`](../web/test/run_studio_test.mjs), then run `make web`.
- **Add a new lighting effect:**
  1. Add `LED_MODE_*` before `LED_MODE_COUNT` in `firmware/protocol.h` (note `LED_MODE_OFF` index
     is persisted in user configs — append new modes or migrate carefully).
  2. Render into `__idata g_led_fb[3][7]` inside `led_tick_1ms()` in
     [`firmware/led.c`](../firmware/led.c) without using `DIV`/`MUL` in hot loops or calling any
     helper shared with `led_isr()`.
  3. Expose the mode name in `host/mouse_gpl_ctl.py` (`LED_MODES`) and `web/mouse_gpl_studio.html`.
