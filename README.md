# Mouse GPL firmware: SINO WEALTH Wired Gaming Mouse (USB 3402:0200)

Open-source GPLv3 firmware for the "SINO WEALTH Wired Gaming Mouse" (Sino Wealth SH68F90x-family
8051 MCU, PixArt PAW3212-class sensor), written from scratch in C for SDCC. The factory firmware
was only read to learn the board's wiring (see `../analysis/HARDWARE.md`); none of its code is used.

## Features

| Feature | Notes |
|---|---|
| DPI stages | 1–8 stages, ~38–2394 CPI (sensor register × 38), LED colour per stage |
| Sniper button | hold for a low CPI, LED turns white |
| Polling rate | 1000 / 500 / 250 / 125 Hz |
| Debounce | eager: a click registers on the first 1 ms scan, then 0–30 ms lockout (default 4) |
| Button remap | 8 inputs → mouse button, key + modifiers, media key, DPI action, macro, keep-awake toggle, polling-rate cycle, lighting |
| Lighting | 7 RGB LEDs: 10 effects (DPI colour steady / breathing, spectrum, rainbow wave, custom colour steady / breathing, reactive, comet, spectrum breathing, off), brightness, speed, custom colour; DPI changes flash the stage colour |
| Macros | 8 slots × 21 steps (key / mouse button down-up, media tap, 0–255 ms delays); play once, repeat while held, or toggle |
| Keep-awake | after N idle seconds, nudge the pointer N px and back (net zero) |
| Sensor access | read/write any register, burst reads for frame-capture experiments, adjustable t_SRAD |
| Settings | applied live; `save` stores them in a wear-levelled flash journal |

Default buttons: Left, Right, Middle, Back, Forward, DPI cycle, LED button (short press: next
effect, hold 1 s: lights on/off), profile button (brightness step). Changes made with the
buttons on the mouse are saved by themselves after 3 s.
Default DPI: 418 / **798** / 1596 / 2394 CPI (red / green / blue / magenta).

## Safety and recovery

- **Hold any mouse button while plugging in** → the mouse starts in the ISP bootloader (`0603:1020`)
  so it can always be reflashed.
- **First boot after flashing:** if the PC has not enumerated the mouse within 10 s, it jumps back to
  the bootloader on its own. After the first good enumeration a flag is written and this turns off.
- The bootloader (0x7000–0x7FFF) is never written. Settings live in 0x6000–0x67FF only.
- Restore the factory firmware: `make restore-stock` (uses `../factory/factory_firmware_28k.bin`).

## Build, check, flash

```sh
make check   # build + image checks + static call-graph checks + ucsim simulation suite
make flash   # check, then flash with sinowisp (the running firmware switches itself to ISP)
```

Needs `sdcc` (with `ucsim_51`) and sinowisp. The udev rule `../63-sinowealth-mouse.rules` gives
your user access to the mouse; `62-sinowealth-isp.rules` covers the bootloader.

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

Linux needs the udev rules for `3402:0200` and `0603:1020/1021` so Chrome can open the devices.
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
host/mouse_gpl_ctl.py keepawake on 240 1
host/mouse_gpl_ctl.py led                          # show lighting settings
host/mouse_gpl_ctl.py led mode wave                # dpi breathe spectrum wave custom custom-breathe reactive comet spectrum-breathe off
host/mouse_gpl_ctl.py led brightness 60
host/mouse_gpl_ctl.py led color ff8800
host/mouse_gpl_ctl.py led test rows                # hardware check: red, green, blue in turn
host/mouse_gpl_ctl.py button 7 led:toggle          # or led:mode, led:brightness, led:speed, led:set:comet
host/mouse_gpl_ctl.py save
host/mouse_gpl_ctl.py sensor dump
```

## Layout

| Path | Purpose |
|---|---|
| `firmware/main.c` | startup, recovery checks, buttons, wheel, actions, macros, keep-awake, LED, reports |
| `firmware/usb.c` | USB HID stack (EP0 machine from the Chimera KM7 GPL firmware) |
| `firmware/led.c` | 7-LED RGB matrix: PWM columns, row-scan interrupt, effects |
| `firmware/sensor.c` | PAW3212-class 3-wire driver |
| `firmware/config.c` | config defaults/validation, flash journal, macro storage |
| `firmware/vendor.c` | vendor feature-report protocol (runs in the main loop, never in an interrupt) |
| `firmware/protocol.h` | protocol and config layout shared with the host tool |
| `tools/make_image.py` | builds and checks the 28 KiB ISP image and the simulator image |
| `tools/sim_verify.py` | pre-flash verification suite |
| `host/mouse_gpl_ctl.py` | configuration CLI |
| `web/mouse_gpl_studio.html` | WebHID studio template (`make web` embeds the firmware into `release/`) |
| `tools/embed_firmware_html.py` | embeds the ISP image + SHA-256 into the studio page |

Licence: GPL-3.0-or-later (see `LICENSE`).
