# Mouse GPL HID protocol

How a program on the PC talks to the Mouse GPL firmware (USB `3402:0200`). The source of truth
is [`firmware/protocol.h`](../firmware/protocol.h); `host/mouse_gpl_ctl.py` and the web page are
complete users of it, and [`host/led_notify_example.py`](../host/led_notify_example.py) is the
smallest one.

## Transport

The mouse has two HID interfaces. Interface 0 is the mouse itself. Interface 1 carries the
keyboard and media reports used by remapped buttons and macros, plus two **feature reports** on
vendor usage page `0xFF00`:

| Report ID | Size (with ID) | Use |
|---|---|---|
| 5 | 6 bytes | `05 75 00 00 00 00` switches the mouse to its ISP bootloader (`0603:1020`) |
| 8 | 33 bytes | the vendor protocol described here |

Every command is one request and one answer on feature report 8:

1. **Send** feature report 8: `08 <cmd> <arguments…>`, padded with zeros to 33 bytes.
2. **Read** feature report 8 until byte 1 equals your `<cmd>` and byte 2 is not 1:

| Byte | Meaning |
|---|---|
| 0 | `08` |
| 1 | the command this answer belongs to |
| 2 | status: 0 = done, 1 = busy (read again), 2 = rejected |
| 3… | result bytes of the command |

The firmware handles a command within about a millisecond; the tools retry the read up to 200
times. Send one command at a time. On Linux the device node needs the udev rule in `udev/`.

Operating-system notes:

- **Linux:** `HIDIOCSFEATURE` / `HIDIOCGFEATURE` on the `/dev/hidraw*` node of interface 1 (the
  one whose report descriptor contains report ID 8).
- **Windows, macOS, or a HID library (hidapi and similar):** open the interface with usage page
  `0xFF00` and use its send / get feature report calls with report ID 8.
- **Browser (WebHID):** `device.sendFeatureReport(8, data)` and `device.receiveFeatureReport(8)`,
  where `data` is the 32 bytes after the report ID.

## Single LEDs: command `0x10` (notification lights)

Gives any of the 7 LEDs its own colour on top of the running lighting effect. Firmware v1.3 or
newer.

Request:

| Byte | Value |
|---|---|
| 0 | `08` report ID |
| 1 | `10` command |
| 2 | LED mask: bit 0 = LED 1, bit 1 = LED 2, … bit 6 = LED 7. `7F` = all. `00` = change nothing, only read the state |
| 3 | red, 0–255 |
| 4 | green, 0–255 |
| 5 | blue, 0–255 |
| 6 | style: 0 = clear (back to the effect), 1 = steady, 2 = blink (320 ms on, 320 ms off), 3 = breathe (2.6 s cycle) |

Answer: byte 3 is the mask of LEDs that are overridden after the command.

Behaviour:

- Each LED keeps its own colour and style, so separate commands can set LED 1 red and LED 2 blue.
  One command with several mask bits sets those LEDs to the same colour and style.
- An overridden LED ignores the effect, the "lights off" switch and the brightness setting; the
  colour you send is the brightness. The other LEDs carry on with the effect.
- Overrides are kept in RAM only. They are gone after unplugging, and they are never saved.
- The LED test patterns (command `0x0F`) hide overrides while a test is on.
- LED numbers follow the wiring, not their position on the shell. `mouse_gpl_ctl.py led test 1`
  to `led test 7` lights one at a time so you can see which is which.

Examples (the 7 bytes that matter; pad to 33):

| Bytes | Effect |
|---|---|
| `08 10 01 FF 00 00 01` | LED 1 red, steady |
| `08 10 02 00 00 FF 02` | LED 2 blue, blinking |
| `08 10 0C 00 FF 00 03` | LEDs 3 and 4 green, breathing |
| `08 10 01 00 00 00 00` | LED 1 back to the effect |
| `08 10 7F 00 00 00 00` | all LEDs back to the effect |
| `08 10 00 00 00 00 00` | read which LEDs are overridden |

Ready-made:

```sh
host/mouse_gpl_ctl.py led set 1 ff0000            # or: led set 2 0000ff blink, led set 3,4 00ff00 breathe
host/mouse_gpl_ctl.py led clear 1                 # or: led clear (all), led status
host/led_notify_example.py 1 ff0000               # 70-line standalone example to copy from
```

In a web page (the device must be the interface that has feature report 8):

```js
async function ledOverride(device, mask, r, g, b, style) {
  const data = new Uint8Array(32);
  data.set([0x10, mask, r, g, b, style]);
  await device.sendFeatureReport(8, data);
  for (let i = 0; i < 200; i++) {
    const v = await device.receiveFeatureReport(8);
    const a = new Uint8Array(v.buffer, v.byteOffset, v.byteLength);
    const o = (a.length >= 33 && a[0] === 8) ? 1 : 0;   // some systems include the report ID
    if (a[o] === 0x10 && a[o + 1] !== 1) return a[o + 2];   // mask of overridden LEDs
  }
}
```

## All commands

Arguments start at byte 2 of the request, results at byte 3 of the answer.

| Cmd | Name | Arguments | Result |
|---|---|---|---|
| `01` | info | – | `'M' 'G'`, version major, minor, sensor product ID, flags (1 sensor OK, 2 unsaved changes, 4 keep-awake on, 8 sniper held), raw buttons, DPI stage, CPI register, polling divider, save generation |
| `02` | read settings | offset | offset, n, up to 24 settings bytes |
| `03` | write settings | offset, n ≤ 24, data | – (applied at once, values are clamped; not saved) |
| `04` | save | – | – (settings and macros to flash) |
| `05` | defaults | save (0 / 1), clear macros (0 / 1) | – |
| `06` | reload | – | – (settings and macros from flash) |
| `07` | read macro | slot, offset | slot, offset, n, up to 24 bytes |
| `08` | write macro | slot, offset, n ≤ 24, data | – |
| `09` | read sensor registers | register, n ≤ 24 | register, n, values |
| `0A` | write sensor register | register, value | – |
| `0B` | sensor burst | write reg, write value, read reg, n ≤ 24, flags | reads one register n times (frame-capture experiments) |
| `0C` | live | – | raw buttons, motion, dx (2), dy (2), wheel, idle seconds (2), debounced buttons, worst tick time (2, in 0.5 µs), ms counter (2) |
| `0D` | play macro | slot | – |
| `0E` | sensor timing | set, t_SRAD | t_SRAD |
| `0F` | LED test | pattern: 0 = off, 1–3 = one colour row, `10`+n = LED n+1 white, `20` = all white | pattern |
| `10` | LED override | mask, r, g, b, style | active mask |
| `11` | LED direct frame | mask (`7F` = all 7, `00` = clear all), `R0, G0, B0 … R6, G6, B6` (21 B) | active mask (v1.9+, atomic 1-packet frame for OpenRGB `Direct` streaming; RAM only) |

## Settings block (64 bytes, commands `02` / `03`)

| Offset | Content |
|---|---|
| 0, 1 | magic `4D`, layout version (2) |
| 2 | number of DPI stages, 1–8 |
| 3 | current stage |
| 4–11 | CPI register per stage (CPI ≈ value × 38, 1–63) |
| 12–19 | colour per stage: bit 0 red, bit 1 green, bit 2 blue |
| 20 | sniper CPI register |
| 21 | polling divider: 1, 2, 4, 8 = 1000, 500, 250, 125 Hz |
| 22 | debounce, 0–30 ms |
| 23 | flags: 1 invert X, 2 invert Y, 4 swap X/Y, 8 invert wheel, 16 lights off, 32 keep-awake |
| `24, 25` | keep-awake idle time in seconds (low, high, clamped to 5–3600) |
| 26 | keep-awake distance, 1–50 px |
| 27 | lighting brightness, 0–255 |
| 28–51 | 8 inputs × 3 bytes: action type, p1, p2 (below) |
| 52 | sensor t_SRAD override (0 = default) |
| 53 | lighting effect, 0–9 |
| 54 | lighting speed, 1–10 |
| 55–57 | custom colour: red, green, blue |
| 58–63 | reserved |

Inputs in order: left, right, middle, back, forward, DPI button, LED button, profile button.

| Action type | p1 | p2 |
|---|---|---|
| 0 none | – | – |
| 1 mouse button | mask: 1 left, 2 right, 4 middle, 8 back, 16 forward | – |
| 2 key | modifier mask (1 Ctrl, 2 Shift, 4 Alt, 8 Win; ×16 for the right-hand ones) | HID keyboard usage |
| 3 media key | consumer usage, low byte | high byte |
| 4 DPI | 0 cycle (tap cycles; hold + Forward/Back steps up/down; Forward + Back + DPI toggles keep-awake), 1 up, 2 down, 3 sniper (hold), 4 go to stage, 5 shift (default: solo click ignored; hold + Forward/Back steps up/down; Forward + Back + DPI toggles keep-awake) | stage for 4 |
| 5 macro | slot 0–7 | 0 once, 1 repeat while held, 2 toggle |
| 6 keep-awake on/off | – | – |
| 7 cycle polling rate | – | – |
| 8 lighting | 0 next effect (hold: on/off), 1 on/off, 2 brightness step, 3 speed step, 4 go to effect | effect for 4 |

Lighting effects: 0 DPI colour steady, 1 DPI colour breathing, 2 spectrum, 3 rainbow wave,
4 custom steady, 5 custom breathing, 6 reactive, 7 comet, 8 spectrum breathing, 9 all off (default).

## Macro slot (64 bytes, commands `07` / `08`)

Byte 0 is the number of steps (0–21); each step is 3 bytes: operation, code, delay in ms after
the step.

| Operation | Code |
|---|---|
| 1 key down, 2 key up | HID keyboard usage (`E0`–`E7` are the modifier keys) |
| 3 mouse button down, 4 up | button mask |
| 5 wait | – |
| 6 media key tap | low byte of the consumer usage (`0x00–0xFF`, e.g. `E9` vol up, `EA` vol down, `E2` mute, `CD` play/pause, `B5`/`B6`/`B7` next/prev/stop; for 16-bit usages > `0xFF` such as `0x192` calculator, use button action type 3) |
