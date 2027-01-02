#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
mouse-gpl-ctl: configure the Mouse GPL firmware (SINO WEALTH Wired Gaming Mouse, USB 3402:0200)
over hidraw. No dependencies beyond the Python standard library. Linux only.

  mouse_gpl_ctl.py info | live [-w] | config
  mouse_gpl_ctl.py dpi                         show stages (0..7)
  mouse_gpl_ctl.py dpi set STAGE CPI [COLOR]   COLOR: red green blue yellow magenta cyan white off
  mouse_gpl_ctl.py dpi count N | dpi active STAGE | sniper CPI
  mouse_gpl_ctl.py poll 1000|500|250|125 | debounce MS
  mouse_gpl_ctl.py flag invert-x|invert-y|swap-xy|wheel-invert|led-off on|off
  mouse_gpl_ctl.py keepawake on|off [SECONDS [PIXELS]]
  mouse_gpl_ctl.py button                      show the 8 button actions (0..7)
  mouse_gpl_ctl.py button IDX ACTION           e.g. mouse:left  key:ctrl+c  media:volup  dpi:shift
                                               dpi:cycle  dpi:sniper  dpi:set:2  macro:0:once|hold|toggle
                                               led:toggle  keepawake  poll  none
  mouse_gpl_ctl.py macro show SLOT | macro play SLOT | macro clear SLOT
  mouse_gpl_ctl.py macro set SLOT "kd:a 20, ku:a 20, bd:left 15, bu:left 0, wait:100, media:mute"
  mouse_gpl_ctl.py led                          show LED settings
  mouse_gpl_ctl.py led mode NAME                all-off (or off) dpi breathe spectrum wave custom
                                                custom-breathe reactive comet spectrum-breathe
  mouse_gpl_ctl.py led brightness 0..100 | led speed 1..10 | led color RRGGBB
  mouse_gpl_ctl.py led test rows|red|green|blue|N|all|off   (hardware check patterns, N = 1..7)
  mouse_gpl_ctl.py led set LEDS RRGGBB [steady|blink|breathe]   notification light on single LEDs
                                                LEDS = 1..7, a list like 1,3 or "all"; stays on top
                                                of the effect until cleared or unplugged
  mouse_gpl_ctl.py led frame RRGGBB [x7]|off    set all 7 LEDs in one 0x11 Direct HID packet
  mouse_gpl_ctl.py led clear [LEDS]             back to the effect (default: all)
  mouse_gpl_ctl.py led status                   which LEDs are overridden
  mouse_gpl_ctl.py save | defaults [--save] [--macros] | reload | isp
  mouse_gpl_ctl.py sensor read REG [N] | sensor write REG VAL | sensor dump
  mouse_gpl_ctl.py sensor burst WREG WVAL RREG N [--no-write] [--raw]
Changes apply live; run 'save' to keep them across unplugging.
"""
import fcntl
import glob
import os
import sys
import time

VID, PID = 0x3402, 0x0200
CFG_SIZE = 64
CFGO = dict(DPI_COUNT=2, DPI_IDX=3, DPI=4, DPI_COLOR=12, SNIPER=20, POLL_DIV=21, DEBOUNCE=22,
            FLAGS=23, KA_INTERVAL=24, KA_DIST=26, LED_BRIGHT=27, BUTTONS=28,
            LED_MODE=53, LED_SPEED=54, LED_RGB=55)
FLAGS = {"invert-x": 0x01, "invert-y": 0x02, "swap-xy": 0x04, "wheel-invert": 0x08,
         "led-off": 0x10, "keepawake": 0x20}
COLORS = ["off", "red", "green", "yellow", "blue", "magenta", "cyan", "white"]
BUTTON_NAMES = ["Left (P0.5)", "Right (P0.7)", "Middle (P4.2)", "Back (P4.3)",
                "Forward (P7.0)", "DPI (P6.1)", "LED mode (P7.6)", "Profile (P7.7)"]
MOUSE_BTN = {"left": 1, "right": 2, "middle": 4, "back": 8, "forward": 16}
MODS = {"ctrl": 0x01, "shift": 0x02, "alt": 0x04, "gui": 0x08, "win": 0x08, "super": 0x08,
        "rctrl": 0x10, "rshift": 0x20, "ralt": 0x40, "rgui": 0x80, "rwin": 0x80}
MEDIA = {"volup": 0xE9, "voldown": 0xEA, "mute": 0xE2, "play": 0xCD, "next": 0xB5, "prev": 0xB6,
         "stop": 0xB7, "calc": 0x192, "mail": 0x18A, "browser": 0x196, "home": 0x223,
         "back": 0x224, "forward": 0x225, "refresh": 0x227}
ACT = dict(none=0, mouse=1, key=2, media=3, dpi=4, macro=5, keepawake=6, poll=7, led=8)
LED_OPS = ["mode", "toggle", "brightness", "speed", "set"]
LED_MODES = ["dpi", "breathe", "spectrum", "wave", "custom", "custom-breathe", "reactive",
             "comet", "spectrum-breathe", "all-off"]


def parse_led_mode(name):
    if name == "off":
        return 9
    if name not in LED_MODES:
        raise SystemExit(f"unknown LED mode '{name}' ({', '.join(LED_MODES)}, off)")
    return LED_MODES.index(name)
DPI_OPS = ["cycle", "up", "down", "sniper", "set", "shift"]
MACRO_MODES = ["once", "hold", "toggle"]
MSTEP = {"kd": 1, "ku": 2, "bd": 3, "bu": 4, "wait": 5, "media": 6}
COMMANDS = {"info", "live", "config", "dpi", "sniper", "poll", "debounce", "flag", "keepawake",
            "button", "led", "macro", "save", "defaults", "reload", "isp", "sensor"}

SPECIAL_KEYS = {
    "0": 0x27, "enter": 0x28, "esc": 0x29, "backspace": 0x2A, "tab": 0x2B,
    "space": 0x2C, "minus": 0x2D, "equal": 0x2E, "lbracket": 0x2F, "rbracket": 0x30,
    "backslash": 0x31, "semicolon": 0x33, "quote": 0x34, "grave": 0x35, "comma": 0x36,
    "dot": 0x37, "slash": 0x38, "capslock": 0x39, "printscreen": 0x46, "scrolllock": 0x47,
    "pause": 0x48, "insert": 0x49, "home": 0x4A, "pageup": 0x4B, "delete": 0x4C, "end": 0x4D,
    "pagedown": 0x4E, "right": 0x4F, "left": 0x50, "down": 0x51, "up": 0x52,
    "ctrl": 0xE0, "shift": 0xE1, "alt": 0xE2, "gui": 0xE3, "win": 0xE3, "super": 0xE3,
    "rctrl": 0xE4, "rshift": 0xE5, "ralt": 0xE6, "rgui": 0xE7, "rwin": 0xE7,
}


def check_range(val, lo, hi, label):
    v = int(val, 0) if isinstance(val, str) else int(val)
    if not lo <= v <= hi:
        raise SystemExit(f"{label} must be {lo}..{hi} (got {v})")
    return v


def keycode(name):
    name = name.lower()
    if len(name) == 1 and "a" <= name <= "z":
        return 0x04 + ord(name) - ord("a")
    if len(name) == 1 and "1" <= name <= "9":
        return 0x1E + ord(name) - ord("1")
    if name in SPECIAL_KEYS:
        return SPECIAL_KEYS[name]
    if name.startswith("f") and name[1:].isdigit() and 1 <= int(name[1:]) <= 12:
        return 0x3A + int(name[1:]) - 1
    if name.startswith("0x"):
        return check_range(name, 0, 0xFF, "key usage")
    raise SystemExit(f"unknown key '{name}'")


def keyname(code):
    if 0x04 <= code <= 0x1D:
        return chr(ord("a") + code - 0x04)
    if 0x1E <= code <= 0x26:
        return chr(ord("1") + code - 0x1E)
    if 0x3A <= code <= 0x45:
        return f"f{code - 0x3A + 1}"
    for k, v in SPECIAL_KEYS.items():
        if v == code:
            return k
    return f"0x{code:02X}"


def cpi_to_reg(cpi):
    return max(1, min(0x3F, round(int(cpi) / 38)))


def reg_to_cpi(reg):
    return reg * 38


def ioc(nr, size):
    return (3 << 30) | (size << 16) | (ord("H") << 8) | nr


class Mouse:
    def __init__(self):
        self.path = self.find()
        self.fd = os.open(self.path, os.O_RDWR)

    def close(self):
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    @staticmethod
    def find():
        for hid in sorted(glob.glob("/sys/class/hidraw/hidraw*")):
            dev = os.path.realpath(os.path.join(hid, "device"))
            try:
                with open(os.path.join(dev, "uevent"), encoding="utf-8") as fp:
                    uevent = fp.read()
                with open(os.path.join(dev, "report_descriptor"), "rb") as fp:
                    desc = fp.read()
            except OSError:
                continue
            if f"HID_ID=0003:0000{VID:04X}:0000{PID:04X}" not in uevent:
                continue
            if bytes([0x85, 0x08]) in desc and bytes([0x95, 0x20, 0xB1]) in desc:
                return "/dev/" + os.path.basename(hid)
        raise SystemExit("Mouse GPL firmware not found (3402:0200 with vendor report 8). "
                         "Is the GPL firmware flashed and the udev rule installed?")

    def request(self, cmd, args=(), retries=200):
        buf = bytearray(33)
        buf[0], buf[1] = 0x08, cmd
        for i, a in enumerate(args):
            buf[2 + i] = a & 0xFF
        fcntl.ioctl(self.fd, ioc(0x06, 33), buf)
        for _ in range(retries):
            r = bytearray(33)
            r[0] = 0x08
            fcntl.ioctl(self.fd, ioc(0x07, 33), r)
            if r[1] == cmd and r[2] != 1:
                if r[2] == 2:
                    raise SystemExit(f"firmware rejected command 0x{cmd:02X}")
                return bytes(r[3:])
            time.sleep(0.002)
        raise SystemExit(f"timeout waiting for command 0x{cmd:02X}")

    def isp(self):
        buf = bytearray([0x05, 0x75, 0, 0, 0, 0])
        try:
            fcntl.ioctl(self.fd, ioc(0x06, 6), buf)
        except OSError:
            pass

    def get_cfg(self):
        cfg = bytearray()
        off = 0
        while off < CFG_SIZE:
            r = self.request(0x02, [off])
            n = r[1]
            if not n:
                raise SystemExit("empty config read")
            cfg += r[2:2 + n]
            off += n
        return cfg

    def set_cfg(self, off, data):
        data = bytes(data)
        while data:
            chunk = data[:24]
            self.request(0x03, [off, len(chunk)] + list(chunk))
            off += len(chunk)
            data = data[24:]

    def get_macro(self, slot):
        m = bytearray()
        off = 0
        while off < 64:
            r = self.request(0x07, [slot, off])
            if not r[2]:
                raise SystemExit("empty macro read")
            m += r[3:3 + r[2]]
            off += r[2]
        return m

    def set_macro(self, slot, data):
        data = bytes(data) + bytes(64 - len(data))
        for off in range(0, 64, 24):
            chunk = data[off:off + 24]
            self.request(0x08, [slot, off, len(chunk)] + list(chunk))


def describe_action(a):
    t, p1, p2 = a
    if t == 1:
        names = [k for k, v in MOUSE_BTN.items() if p1 & v]
        return "mouse:" + "+".join(names or ["?"])
    if t == 2:
        mods = [k for k, v in MODS.items() if (p1 & v) and k not in ("win", "super", "rwin")]
        return "key:" + "+".join(mods + ([keyname(p2)] if p2 else []))
    if t == 3:
        u = p1 | (p2 << 8)
        names = [k for k, v in MEDIA.items() if v == u]
        return "media:" + (names[0] if names else f"0x{u:03X}")
    if t == 4:
        op = DPI_OPS[p1] if p1 < len(DPI_OPS) else "?"
        return f"dpi:{op}" + (f":{p2}" if p1 == 4 else "")
    if t == 5:
        return f"macro:{p1}:{MACRO_MODES[p2] if p2 < 3 else '?'}"
    if t == 8:
        op = LED_OPS[p1] if p1 < len(LED_OPS) else "?"
        return f"led:{op}" + (f":{LED_MODES[p2] if p2 < len(LED_MODES) else '?'}" if p1 == 4 else "")
    return {0: "none", 6: "keepawake", 7: "poll"}.get(t, f"type{t}")


def parse_action(spec):
    parts = spec.lower().split(":")
    kind = parts[0]
    if kind == "none":
        return [0, 0, 0]
    if kind == "mouse":
        if len(parts) < 2 or not parts[1]:
            raise SystemExit("mouse action needs button(s), e.g. mouse:left")
        mask = 0
        for b in parts[1].split("+"):
            if b not in MOUSE_BTN:
                raise SystemExit(f"unknown mouse button '{b}'")
            mask |= MOUSE_BTN[b]
        return [1, mask, 0]
    if kind == "key":
        if len(parts) < 2 or not parts[1]:
            raise SystemExit("key action needs a key or modifier, e.g. key:ctrl+c")
        mods, key = 0, 0
        for t in parts[1].split("+"):
            if t in MODS:
                mods |= MODS[t]
            else:
                key = keycode(t)
        return [2, mods, key]
    if kind == "media":
        u = MEDIA[parts[1]] if parts[1] in MEDIA else check_range(parts[1], 0, 0x3FF, "media usage")
        return [3, u & 0xFF, u >> 8]
    if kind == "dpi":
        if len(parts) < 2 or parts[1] not in DPI_OPS:
            raise SystemExit(f"unknown dpi op (choose from {', '.join(DPI_OPS)})")
        op = DPI_OPS.index(parts[1])
        st = check_range(parts[2], 0, 7, "DPI stage") if op == 4 else 0
        return [4, op, st]
    if kind == "macro":
        slot = check_range(parts[1], 0, 7, "macro slot")
        if len(parts) > 2 and parts[2] not in MACRO_MODES:
            raise SystemExit(f"unknown macro mode '{parts[2]}' (once, hold, toggle)")
        mode = MACRO_MODES.index(parts[2]) if len(parts) > 2 else 0
        return [5, slot, mode]
    if kind == "led":
        if len(parts) > 1 and parts[1] not in LED_OPS:
            raise SystemExit(f"unknown led op '{parts[1]}' ({', '.join(LED_OPS)})")
        op = LED_OPS.index(parts[1]) if len(parts) > 1 else 0
        if op == 4:
            if len(parts) < 3:
                raise SystemExit(f"led:set:<mode> needs one of {', '.join(LED_MODES)}")
            return [8, op, parse_led_mode(parts[2])]
        return [8, op, 0]
    if kind in ("keepawake", "poll"):
        return [ACT[kind], 0, 0]
    raise SystemExit(f"unknown action '{spec}'")


def led_mask(spec):
    if spec == "all":
        return 0x7F
    mask = 0
    for t in spec.split(","):
        n = check_range(t, 1, 7, "LED number")
        mask |= 1 << (n - 1)
    return mask


def parse_macro(text):
    steps = []
    for item in [s.strip() for s in text.split(",") if s.strip()]:
        tok = item.split()
        op_code = tok[0].split(":")
        op = op_code[0].lower()
        delay = check_range(tok[1], 0, 255, "step delay ms") if len(tok) > 1 else 0
        if op == "wait":
            wait_ms = check_range(op_code[1], 0, 255, "wait delay ms") if len(op_code) > 1 else delay
            steps.append((5, 0, wait_ms))
            continue
        if len(op_code) < 2 or not op_code[1]:
            raise SystemExit(f"macro step '{item}' is missing its target")
        arg = op_code[1].lower()
        if op in ("kd", "ku"):
            code = keycode(arg)
        elif op in ("bd", "bu"):
            if arg not in MOUSE_BTN:
                raise SystemExit(f"unknown mouse button '{arg}'")
            code = MOUSE_BTN[arg]
        elif op == "media":
            code = MEDIA[arg] if arg in MEDIA else int(arg, 0)
            if not 0 <= code <= 0xFF:
                raise SystemExit(
                    f"macro media step '{arg}' (0x{code:X}) exceeds 8-bit macro encoding; "
                    "bind 16-bit consumer usages directly to a button with 'button IDX media:...'"
                )
        else:
            raise SystemExit(f"unknown macro step '{item}'")
        steps.append((MSTEP[op], code, delay))
    if len(steps) > 21:
        raise SystemExit("a macro holds at most 21 steps")
    out = [len(steps)]
    for s in steps:
        out += list(s)
    return out


def describe_macro(m):
    n = m[0]
    names = {v: k for k, v in MSTEP.items()}
    btn_names = {v: k for k, v in MOUSE_BTN.items()}
    media_names = {v: k for k, v in MEDIA.items() if v <= 0xFF}
    out = []
    for i in range(min(n, 21)):
        op, code, d = m[1 + 3 * i:4 + 3 * i]
        op_s = names.get(op, str(op))
        if op == 5:
            out.append(f"wait:{d}")
            continue
        if op in (1, 2):
            arg = keyname(code)
        elif op in (3, 4):
            arg = btn_names.get(code, f"{code:#04x}")
        elif op == 6:
            arg = media_names.get(code, f"{code:#04x}")
        else:
            arg = f"{code:#04x}"
        out.append(f"{op_s}:{arg} {d}ms")
    return ", ".join(out) or "(empty)"


def main(argv):
    if not argv or argv[0] in ("-h", "--help", "help") or argv[0] not in COMMANDS:
        print(__doc__)
        if argv and argv[0] not in ("-h", "--help", "help") and argv[0] not in COMMANDS:
            raise SystemExit(f"unknown command '{argv[0]}'")
        return

    cmd = argv[0]
    with Mouse() as m:
        if cmd == "info":
            r = m.request(0x01)
            cfg = m.get_cfg()
            ka_s = cfg[CFGO["KA_INTERVAL"]] | (cfg[CFGO["KA_INTERVAL"] + 1] << 8)
            ka_px = cfg[CFGO["KA_DIST"]]
            flags = r[5]
            print(f"device      {m.path}  firmware {chr(r[0])}{chr(r[1])} v{r[2]}.{r[3]}")
            print(f"sensor      product id 0x{r[4]:02X} ({'OK' if flags & 1 else 'NOT DETECTED'})")
            print(f"dpi         stage {r[7]}  {reg_to_cpi(r[8])} CPI (reg 0x{r[8]:02X}){'  [sniper]' if flags & 8 else ''}")
            print(f"polling     {1000 // r[9]} Hz")
            print(f"keep-awake  {'on' if flags & 4 else 'off'} (every {ka_s} s, {ka_px} px)")
            print(f"settings    {'unsaved changes' if flags & 2 else 'saved'} (save generation {r[10]})")
            print(f"buttons     raw 0b{r[6]:08b}")
        elif cmd == "live":
            watch = "-w" in argv
            while True:
                r = m.request(0x0C)
                dx = int.from_bytes(r[2:4], "little", signed=True)
                dy = int.from_bytes(r[4:6], "little", signed=True)
                wheel = int.from_bytes(r[6:7], "little", signed=True)
                idle = r[7] | (r[8] << 8)
                load = (r[10] | (r[11] << 8)) * 0.5
                print(f"buttons raw 0b{r[0]:08b} stable 0b{r[9]:08b}  motion 0x{r[1]:02X}  "
                      f"dx {dx:6d} dy {dy:6d} wheel {wheel:4d}  idle {idle:5d}s  worst tick {load:6.1f} us")
                if not watch:
                    break
                time.sleep(0.2)
        elif cmd == "config":
            cfg = m.get_cfg()
            print(" ".join(f"{b:02x}" for b in cfg))
        elif cmd == "dpi":
            if len(argv) == 1:
                cfg = m.get_cfg()
                n = cfg[CFGO["DPI_COUNT"]]
                for i in range(8):
                    reg = cfg[CFGO["DPI"] + i]
                    col = COLORS[cfg[CFGO["DPI_COLOR"] + i] & 7]
                    mark = "*" if i == cfg[CFGO["DPI_IDX"]] else " "
                    print(f"{mark} stage {i}: {reg_to_cpi(reg):5d} CPI  {col:8s}{'' if i < n else '  (unused)'}")
                print(f"  sniper : {reg_to_cpi(cfg[CFGO['SNIPER']]):5d} CPI")
            elif argv[1] == "set":
                st = check_range(argv[2], 0, 7, "DPI stage")
                m.set_cfg(CFGO["DPI"] + st, [cpi_to_reg(argv[3])])
                if len(argv) > 4:
                    col = argv[4].lower()
                    if col not in COLORS:
                        raise SystemExit(f"unknown color '{col}' ({', '.join(COLORS)})")
                    m.set_cfg(CFGO["DPI_COLOR"] + st, [COLORS.index(col)])
                print("ok")
            elif argv[1] == "count":
                m.set_cfg(CFGO["DPI_COUNT"], [check_range(argv[2], 1, 8, "DPI stage count")])
                print("ok")
            elif argv[1] == "active":
                m.set_cfg(CFGO["DPI_IDX"], [check_range(argv[2], 0, 7, "DPI stage")])
                print("ok")
            else:
                raise SystemExit(f"unknown dpi subcommand '{argv[1]}'")
        elif cmd == "sniper":
            m.set_cfg(CFGO["SNIPER"], [cpi_to_reg(argv[1])])
        elif cmd == "poll":
            hz = int(argv[1])
            if hz not in (1000, 500, 250, 125):
                raise SystemExit("polling rate must be 1000, 500, 250 or 125")
            m.set_cfg(CFGO["POLL_DIV"], [{1000: 1, 500: 2, 250: 4, 125: 8}[hz]])
        elif cmd == "debounce":
            m.set_cfg(CFGO["DEBOUNCE"], [check_range(argv[1], 0, 30, "debounce ms")])
        elif cmd == "flag":
            if argv[1] not in FLAGS or argv[2] not in ("on", "off"):
                raise SystemExit(f"usage: flag <{'|'.join(FLAGS)}> <on|off>")
            cfg = m.get_cfg()
            f = cfg[CFGO["FLAGS"]]
            bit = FLAGS[argv[1]]
            f = (f | bit) if argv[2] == "on" else (f & ~bit)
            m.set_cfg(CFGO["FLAGS"], [f])
        elif cmd == "keepawake":
            cfg = m.get_cfg()
            if len(argv) == 1:
                ka_s = cfg[CFGO["KA_INTERVAL"]] | (cfg[CFGO["KA_INTERVAL"] + 1] << 8)
                print(f"keep-awake: {'on' if cfg[CFGO['FLAGS']] & 0x20 else 'off'} "
                      f"(every {ka_s} s, {cfg[CFGO['KA_DIST']]} px)")
            else:
                if argv[1] not in ("on", "off"):
                    raise SystemExit("usage: keepawake [on|off [SECONDS [PIXELS]]]")
                f = cfg[CFGO["FLAGS"]]
                f = (f | 0x20) if argv[1] == "on" else (f & ~0x20)
                m.set_cfg(CFGO["FLAGS"], [f])
                if len(argv) > 2:
                    s = check_range(argv[2], 5, 3600, "keep-awake idle seconds")
                    m.set_cfg(CFGO["KA_INTERVAL"], [s & 0xFF, s >> 8])
                if len(argv) > 3:
                    m.set_cfg(CFGO["KA_DIST"], [check_range(argv[3], 1, 50, "keep-awake pixels")])
        elif cmd == "button":
            if len(argv) == 1:
                cfg = m.get_cfg()
                for i in range(8):
                    a = cfg[CFGO["BUTTONS"] + 3 * i:CFGO["BUTTONS"] + 3 * i + 3]
                    print(f"  {i}: {BUTTON_NAMES[i]:16s} {describe_action(a)}")
            else:
                i = check_range(argv[1], 0, 7, "button index")
                m.set_cfg(CFGO["BUTTONS"] + 3 * i, parse_action(argv[2]))
        elif cmd == "led":
            if len(argv) == 1:
                cfg = m.get_cfg()
                mode = cfg[CFGO["LED_MODE"]]
                rgb = cfg[CFGO["LED_RGB"]:CFGO["LED_RGB"] + 3]
                print(f"  mode       : {LED_MODES[mode] if mode < len(LED_MODES) else mode}"
                      f"{'  (LEDs switched off)' if cfg[CFGO['FLAGS']] & 0x10 else ''}")
                print(f"  brightness : {round(cfg[CFGO['LED_BRIGHT']] * 100 / 255)} %")
                print(f"  speed      : {cfg[CFGO['LED_SPEED']]}")
                print(f"  color      : {rgb[0]:02X}{rgb[1]:02X}{rgb[2]:02X}")
            elif argv[1] == "mode":
                m.set_cfg(CFGO["LED_MODE"], [parse_led_mode(argv[2])])
            elif argv[1] == "brightness":
                pct = check_range(argv[2], 0, 100, "brightness %")
                m.set_cfg(CFGO["LED_BRIGHT"], [round(pct * 255 / 100)])
            elif argv[1] == "speed":
                m.set_cfg(CFGO["LED_SPEED"], [check_range(argv[2], 1, 10, "LED speed")])
            elif argv[1] == "color":
                v = int(argv[2].lstrip("#"), 16)
                m.set_cfg(CFGO["LED_RGB"], [(v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF])
            elif argv[1] == "test":
                t = argv[2]
                pat = {"off": 0, "red": 1, "green": 2, "blue": 3, "all": 0x20}.get(t)
                if t == "rows":
                    for name, p in (("row 1 (expected red)", 1), ("row 2 (expected green)", 2),
                                    ("row 3 (expected blue)", 3)):
                        print(name)
                        m.request(0x0F, [p])
                        time.sleep(2)
                    pat = 0
                elif pat is None:
                    pat = 0x10 + check_range(t, 1, 7, "LED number") - 1
                m.request(0x0F, [pat])
            elif argv[1] == "set":
                v = int(argv[3].lstrip("#"), 16)
                styles = ["clear", "steady", "blink", "breathe"]
                if len(argv) > 4 and argv[4] not in styles:
                    raise SystemExit(f"unknown style '{argv[4]}' (steady, blink, breathe)")
                style = styles.index(argv[4]) if len(argv) > 4 else 1
                m.request(0x10, [led_mask(argv[2]), (v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF, style])
            elif argv[1] == "frame":
                cols = argv[2:]
                if len(cols) == 1 and cols[0].lower() in ("off", "clear"):
                    m.request(0x11, [0])
                else:
                    if len(cols) == 1:
                        cols = cols * 7
                    if len(cols) != 7:
                        raise SystemExit("led frame needs 1 or 7 RRGGBB hex colours (or 'off')")
                    payload = [0x7F]
                    for hx in cols:
                        v = int(hx.lstrip("#"), 16)
                        payload.extend([(v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF])
                    m.request(0x11, payload)
            elif argv[1] == "clear":
                m.request(0x10, [led_mask(argv[2] if len(argv) > 2 else "all"), 0, 0, 0, 0])
            elif argv[1] == "status":
                act = m.request(0x10, [0])[0]
                print("overridden LEDs:", " ".join(str(i + 1) for i in range(7) if (act >> i) & 1) or "none")
            else:
                raise SystemExit(f"unknown led subcommand '{argv[1]}'")
        elif cmd == "macro":
            slot = check_range(argv[2], 0, 7, "macro slot")
            if argv[1] == "show":
                print(describe_macro(m.get_macro(slot)))
            elif argv[1] == "set":
                m.set_macro(slot, parse_macro(argv[3]))
            elif argv[1] == "clear":
                m.set_macro(slot, [0])
            elif argv[1] == "play":
                m.request(0x0D, [slot])
            else:
                raise SystemExit(f"unknown macro subcommand '{argv[1]}'")
        elif cmd == "save":
            m.request(0x04)
            print("saved to flash")
        elif cmd == "defaults":
            m.request(0x05, [1 if "--save" in argv else 0, 1 if "--macros" in argv else 0])
        elif cmd == "reload":
            m.request(0x06)
        elif cmd == "isp":
            m.isp()
            print("mouse switched to the ISP bootloader (0603:1020/1021)")
        elif cmd == "sensor":
            sub = argv[1]
            if sub == "read":
                reg = check_range(argv[2], 0, 0x7F, "sensor register")
                n = check_range(argv[3], 1, 0x80 - reg, "register count") if len(argv) > 3 else 1
                vals = []
                off = 0
                while off < n:
                    r = m.request(0x09, [reg + off, min(24, n - off)])
                    vals += r[2:2 + r[1]]
                    off += r[1]
                print(" ".join(f"{reg + i:02X}={b:02X}" for i, b in enumerate(vals)))
            elif sub == "write":
                m.request(0x0A, [check_range(argv[2], 0, 0x7F, "sensor register"),
                                 check_range(argv[3], 0, 0xFF, "register value")])
            elif sub == "dump":
                vals = []
                for base in range(0, 0x80, 24):
                    r = m.request(0x09, [base, min(24, 0x80 - base)])
                    vals += r[2:2 + r[1]]
                for row in range(0, 0x80, 16):
                    print(f"{row:02X}: " + " ".join(f"{v:02X}" for v in vals[row:row + 16]))
            elif sub == "burst":
                wreg = check_range(argv[2], 0, 0x7F, "write register")
                wval = check_range(argv[3], 0, 0xFF, "write value")
                rreg = check_range(argv[4], 0, 0x7F, "read register")
                n = check_range(argv[5], 1, 24, "burst count")
                flags = (0 if "--no-write" in argv else 1) | (2 if "--raw" in argv else 0)
                r = m.request(0x0B, [wreg, wval, rreg, n, flags])
                print(" ".join(f"{b:02X}" for b in r[2:2 + r[1]]))
            else:
                raise SystemExit(f"unknown sensor subcommand '{sub}'")


if __name__ == "__main__":
    main(sys.argv[1:])
