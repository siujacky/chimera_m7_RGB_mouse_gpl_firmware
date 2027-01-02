# Mouse GPL firmware: iBUYPOWER Chimera M7 RGB mouse (USB 3402:0200)

Open-source GPLv3 firmware for the iBUYPOWER Chimera M7 RGB mouse, which enumerates as "SINO WEALTH
Wired Gaming Mouse" (Sino Wealth SH68F90x-family 8051 MCU, PixArt PAW3212-class sensor), written
from scratch in C for SDCC. The factory firmware was only read to learn the board's wiring (see
[docs/HARDWARE.md](docs/HARDWARE.md)); none of its code is used or distributed here.

## Flash it from the browser (no tools to install)

1. Download **mouse_gpl_studio.html** from the [newest release](https://github.com/siujacky/chimera_m7_RGB_mouse_gpl_firmware/releases)
   (under Assets). It is one file with the firmware built in; it works offline.
2. Open it in Chrome, Edge or another Chromium browser on a desktop computer (Firefox and Safari
   have no WebHID). Linux only: install [udev/63-sinowealth-mouse.rules](udev/63-sinowealth-mouse.rules)
   first, then replug the mouse.
3. Click **Connect mouse**, pick the mouse, open the **Firmware** tab and click **Flash firmware**. When the
   browser asks a second time, pick the bootloader device (`0603:1020`).
4. Keep the file `mouse_stock_backup_28k.bin` the page saves: flashing it from the same page puts
   the stock firmware back.

Check first that your mouse shows up as USB `3402:0200`. The page reads the chip before writing
and asks before going on if the bootloader or the firmware is not one it knows. The bootloader is
never written, so a failed flash can be repeated: hold any mouse button while plugging in to
start the bootloader. Use a second mouse or the keyboard while flashing. This is unofficial
firmware, tested on one mouse, and comes with no warranty.

After flashing, the same page configures the mouse: DPI, buttons, macros, lighting, polling rate.

## Features

| Feature | Notes |
|---|---|
| DPI stages | 1–8 stages (default 8), ~38–2394 CPI (sensor register × 38), LED colour per stage; hold **DPI + Forward / Back** to step up / down (clicking DPI alone is ignored by default to prevent accidental changes) |
| Sniper button | hold for a low CPI, LED turns white |
| Polling rate | 1000 / 500 / 250 / 125 Hz |
| Debounce | eager: a click registers on the first 1 ms scan, then 0–30 ms lockout (default 4) |
| Button remap | 8 inputs → mouse button, key + modifiers, media key, DPI action, macro, keep-awake toggle, polling-rate cycle, lighting |
| Lighting | 7 RGB LEDs: 10 modes (**all off** by default, DPI colour steady / breathing, spectrum, rainbow wave, custom colour steady / breathing, reactive, comet, spectrum breathing), brightness, speed, custom colour; DPI changes flash the stage colour; blanks automatically during USB suspend |
| Macros | 8 slots × 21 steps (key / mouse button down-up, 8-bit media tap, 0–255 ms delays); play once, repeat while held, or toggle |
| Keep-awake | after 5–3600 idle seconds (**default 120 s / 2 min**), nudge the pointer 1–50 px (**default 10 px**) and back (net zero); turning it on wiggles the pointer immediately as a confirmation demo; toggle on the mouse with **Forward + Back + DPI** (2 green flashes = on, 2 red = off); pauses during USB suspend |
| USB power & wake | LEDs turn off and sensor rests when the PC sleeps; button click or wheel scroll wakes the host (USB Remote Wakeup) |
| Sensor access | read/write any register, burst reads for frame-capture experiments, adjustable t_SRAD |
| Settings | applied live; `save` stores them in a wear-levelled flash journal; on-mouse button changes autosave after 3 s |

Default buttons: Left, Right, Middle, Back, Forward, DPI shift (single click: ignored; hold +
Forward/Back: step DPI up/down; Forward + Back + DPI: keep-awake on/off with live pointer demo),
LED button (short press: next effect, hold 1 s: lights on/off), profile button (brightness step).
Changes made with the buttons on the mouse are saved by themselves after 3 s.
Default DPI (8 stages): 266 / 418 / 532 / **798** / 1216 / 1596 / 2014 / 2394 CPI (red / yellow / green / cyan / blue / magenta / yellow / white).

## Safety and recovery

- **Hold any mouse button while plugging in** → the mouse starts in the ISP bootloader (`0603:1020`)
  so it can always be reflashed. This recovery check is linked in Flash Page 0 (`< 0x0400`), so it
  works even if an earlier flash was interrupted mid-way.
- **First boot after flashing:** if the PC has not enumerated the mouse within 10 s, it jumps back to
  the bootloader on its own. After 3 s of healthy enumeration a flag is written at `0x6600` and this turns off.
- **Empty/interrupted flash guard:** the browser flasher detects uncommitted or erased flash and clears
  the `0x6FFB` boot marker if flashing is cancelled, keeping the mouse safely in the bootloader.
- The bootloader (`0x7000–0x7FFF`) is never written. Settings live in `0x6000–0x65FF` only.
- Restore the factory firmware: flash your `mouse_stock_backup_28k.bin` from the web page, or
  `make restore-stock FACTORY_FW=your_backup.bin`.

## Build, check, flash

```sh
make check   # build + image checks + static call-graph checks + ucsim simulation suite
make flash   # check, then flash with sinowisp (the running firmware switches itself to ISP)
```

Needs `sdcc` (with `ucsim_51`) and [sinowisp](https://github.com/karstx/sinowisp) on the PATH (or
`SINOWISP=/path/to/sinowisp`). The simulator boots through the real bootloader, so `make check`
also needs your own 32 KiB dump of the mouse: `FACTORY_FULL=your_dump.bin` (the web page's
"Back up current firmware only" button saves one; it is not distributed here). On Linux, `udev/63-sinowealth-mouse.rules`
gives your user access to the mouse and its bootloader.

## Web studio (configure and flash from the browser)

`release/mouse_gpl_studio.html` is one self-contained file with the checked firmware built in.
Open it in Chrome, Edge or another Chromium browser (straight from disk is fine) and:

- **Configure** DPI stages and colours, sniper CPI, button actions, macros (with key recording),
  polling rate, debounce, axis options and keep-awake; watch buttons, motion and wheel live; read
  and write sensor registers.
- **Flash a new mouse**: works from the stock firmware or Mouse GPL. The page switches the mouse to
  its bootloader, reads the whole chip, checks the bootloader and current firmware against known
  hashes, saves a backup of the stock firmware, then writes, reads back, verifies and starts the new
  firmware. An unknown bootloader or firmware makes it ask first. With "Keep my settings" it copies
  DPI, buttons and macros across a reflash.

Linux needs `udev/63-sinowealth-mouse.rules` so Chrome can open the devices.
`make web` rebuilds the page after `make check` and runs its headless-Chrome tests
(`web/test/`: a simulated mouse and bootloader, including the real factory dump).

## Configure from the command line

```sh
host/mouse_gpl_ctl.py info
host/mouse_gpl_ctl.py live -w                      # buttons, motion, wheel, worst tick time
host/mouse_gpl_ctl.py dpi                          # list stages
host/mouse_gpl_ctl.py dpi set 2 1600 blue
host/mouse_gpl_ctl.py sniper 400
host/mouse_gpl_ctl.py button 6 dpi:sniper          # or mouse:left, key:ctrl+c, media:volup, macro:0:hold
host/mouse_gpl_ctl.py macro set 0 "kd:a 20, ku:a 20"
host/mouse_gpl_ctl.py button 3 macro:0:hold
host/mouse_gpl_ctl.py poll 1000
host/mouse_gpl_ctl.py debounce 2
host/mouse_gpl_ctl.py keepawake on 120 10
host/mouse_gpl_ctl.py led                          # show lighting settings
host/mouse_gpl_ctl.py led mode all-off             # all-off (default) dpi breathe spectrum wave custom custom-breathe reactive comet spectrum-breathe
host/mouse_gpl_ctl.py led brightness 60
host/mouse_gpl_ctl.py led color ff8800
host/mouse_gpl_ctl.py led test rows                # hardware check: red, green, blue in turn
host/mouse_gpl_ctl.py button 7 led:toggle          # or led:mode, led:brightness, led:speed, led:set:comet
host/mouse_gpl_ctl.py save
host/mouse_gpl_ctl.py defaults                     # reset settings (add --macros to also clear macros, --save to persist)
host/mouse_gpl_ctl.py sensor dump
```

## Notification lights (single LEDs over HID)

Each of the 7 LEDs can be given its own colour from the PC, on top of the running effect, for
example LED 1 red for new mail and LED 2 blinking blue for a new message. An overridden LED
ignores the effect, "lights off" and the brightness setting until it is cleared or the mouse is
unplugged (overrides are not saved).

```sh
host/mouse_gpl_ctl.py led set 1 ff0000             # LED 1 red, steady
host/mouse_gpl_ctl.py led set 2 0000ff blink       # LED 2 blue, blinking (or: breathe)
host/mouse_gpl_ctl.py led set 3,4 00ff00           # several LEDs at once, or "all"
host/mouse_gpl_ctl.py led clear 1                  # LED 1 back to the effect
host/mouse_gpl_ctl.py led clear                    # all back
host/mouse_gpl_ctl.py led status
```

`led test 1` .. `led test 7` lights one LED at a time, to see which number is where on the mouse.
The web page has the same controls on the Lighting tab.

From your own program: send feature report 8 with `08 10 <mask> <R> <G> <B> <style>` (mask bit 0 =
LED 1 … bit 6 = LED 7; style 0 clear, 1 steady, 2 blink, 3 breathe). The full description, byte
tables and examples are in [docs/HID_PROTOCOL.md](docs/HID_PROTOCOL.md), and
[host/led_notify_example.py](host/led_notify_example.py) is a small standalone script to copy from.

## Layout

| Path | Purpose |
|---|---|
| `firmware/main.c` | startup, recovery checks, buttons, wheel, actions, macros, keep-awake, LED, reports |
| `firmware/usb.c` | USB HID stack (EP0 machine from the Chimera KM7 GPL firmware) |
| `firmware/led.c` | 7-LED RGB matrix: PWM columns, row-scan interrupt, effects, per-LED overrides |
| `firmware/sensor.c` | PAW3212-class 3-wire driver |
| `firmware/config.c` | config defaults/validation, flash journal, macro storage |
| `firmware/vendor.c` | vendor feature-report protocol (runs in the main loop, never in an interrupt) |
| `firmware/protocol.h` | protocol and config layout shared with the host tool |
| `docs/HID_PROTOCOL.md` | the HID protocol for your own programs: commands, settings layout, single-LED control |
| `docs/openrgb_mouse.md` | native OpenRGB USB HID specification and drop-in C++ `Controllers/MouseGPLController/` driver |
| `docs/HARDWARE.md` | pin map, LED matrix, PWM, bootloader ISP internals and USB SIE notes |
| `docs/LESSONS_LEARNED.md` | post-mortem of 8051/SDCC, Sino Wealth SIE/bootloader and WebHID traps & optimizations |
| `docs/AI_HANDOVER.md` | architecture, memory map, hard safety invariants and release runbook for maintainers & AI agents |
| `AGENTS.md` | quick-start instructions and safety rules automatically loaded by coding agents |
| `host/led_notify_example.py` | small standalone example: light one LED over HID |
| `tools/make_image.py` | builds and checks the 28 KiB ISP image and the simulator image |
| `tools/sim_verify.py` | pre-flash verification suite |
| `host/mouse_gpl_ctl.py` | configuration CLI |
| `web/mouse_gpl_studio.html` | WebHID studio template (`make web` embeds the firmware into `release/`) |
| `tools/embed_firmware_html.py` | embeds the ISP image + SHA-256 into the studio page |

Licence: GPL-3.0-or-later (see `LICENSE`).
