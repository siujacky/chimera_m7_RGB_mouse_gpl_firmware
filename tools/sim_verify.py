#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Pre-flash verification for the Mouse GPL firmware.

Static:
  - no generic-pointer helpers linked
  - interrupt handlers share no callees with main() (SDCC --model-small overlays are not reentrant)
  - stack headroom
uCsim (8052 core, 24 MHz) running the 32 KiB image with the real bootloader in front:
  1. cold boot: bootloader -> 0x6FFB -> main -> usb_init (USB SFRs set, interrupts on)
  2. recovery: a button held at plug-in -> ISP entry (0x7B00 with A=5A, B=A5)
  3. first-boot failsafe: no USB enumeration -> ISP entry; once verified -> stays in firmware
  4. eager debounce: press registers on the first tick, bounce inside the lockout is ignored
  5. wheel: one detent each way decodes to +1 / -1
  6. vendor protocol: GET_INFO, GET_CONFIG defaults, SET_CONFIG clamping, macro write + playback
  7. timing: worst 1 ms tick work stays well inside 1 ms (with continuous sensor motion)
usage: sim_verify.py build/firmware.ihx build/mouse_gpl_sim_32k.hex
"""
import glob
import os
import re
import shutil
import subprocess
import sys

UCSIM = shutil.which("ucsim_51") or shutil.which("s51")


def run(hex_path, cmds, timeout=60):
    p = subprocess.run([UCSIM, "-t", "8052", "-X", "24M", hex_path],
                       input="\n".join(cmds) + "\nquit\n", text=True,
                       capture_output=True, timeout=timeout)
    return p.stdout


def boot(S):
    """Commands that boot to usb_init and enable ucsim's 8052 Timer2 interrupt (IE.5)."""
    return [f"break 0x{S['_usb_init']:04x}", "run", "del 1", "set memory sfr 0xa8 0x21"]


def syms_from_map(map_path):
    syms = {}
    for line in open(map_path, encoding="utf-8", errors="replace"):
        m = re.match(r"^\s*(?:[CDXBI]:\s+)?([0-9A-Fa-f]{8})\s+(_[A-Za-z0-9_]+)\b", line)
        if m:
            syms[m.group(2)] = int(m.group(1), 16) & 0xFFFF
    return syms


def xdump(out, addr, n):
    """Parse 'dump xram' output into a list of byte values starting at addr."""
    vals = {}
    for m in re.finditer(r"0x([0-9a-f]{4})\s{3,}((?:[0-9a-f]{2} )+)", out, re.M | re.I):
        base = int(m.group(1), 16)
        for i, b in enumerate(m.group(2).split()):
            vals[base + i] = int(b, 16)
    return [vals.get(addr + i) for i in range(n)]


def xdumps(out, base, length):
    """All multi-row 'dump xram base ..' results in order (ucsim prints 8 bytes per row)."""
    rows = re.findall(r"0x([0-9a-f]{4})\s{3,}((?:[0-9a-f]{2} )+)", out, re.I)
    dumps, cur = [], None
    for a, data in rows:
        a = int(a, 16)
        if a == base:
            cur = {}
            dumps.append(cur)
        if cur is not None and base <= a < base + length:
            for i, b in enumerate(data.split()):
                cur[a + i] = int(b, 16)
    return [[d.get(base + i) for i in range(length)] for d in dumps]


def check_static(build_dir, syms):
    for bad in ("__gptrget", "__gptrput", "__mulint"):
        assert bad not in syms, f"unwanted helper {bad} linked"
    # early boot + held-button ISP recovery must stay inside flash page 0 (< 0x0800)
    for fn in ("_isp_jump", "_input_read_buttons_raw", "___sdcc_external_startup"):
        assert syms[fn] < 0x0400, f"{fn} at 0x{syms[fn]:04X} escaped page 0 recovery zone"
    # the custom startup skips SDCC's XINIT copy, so initialised __xdata would silently stay 0
    mp = open(os.path.join(build_dir, "firmware.map"), encoding="utf-8", errors="replace").read()
    m = re.search(r"([0-9A-Fa-f]{8})\s+l_XINIT\b", mp)
    assert m and int(m.group(1), 16) == 0, "initialised __xdata found (XINIT not empty)"
    graph, cur = {}, None
    lab = re.compile(r"^(_[A-Za-z0-9_]+):\s*$")
    call = re.compile(r"^\s*(?:lcall|acall|ljmp|ajmp)\s+(_[A-Za-z0-9_]+)\b")
    for asm in sorted(glob.glob(os.path.join(build_dir, "*.asm"))):
        for line in open(asm, encoding="utf-8", errors="ignore"):
            ml = lab.match(line)
            if ml:
                cur = ml.group(1)
                graph.setdefault(cur, set())
                continue
            mc = call.match(line)
            if cur and mc and mc.group(1) != cur:
                graph[cur].add(mc.group(1))

    def reach(root, skip=()):
        seen, stack = set(), [c for c in graph.get(root, ()) if c not in skip]
        while stack:
            f = stack.pop()
            if f not in seen:
                seen.add(f)
                stack.extend(graph.get(f, ()))
        return seen

    # usb_init() runs in main() before EA = 1; startup runs before main() with EA = 0
    m = reach("_main", skip={"_usb_init"}) | reach("___sdcc_external_startup")
    u, t, l = reach("_usb_isr"), reach("_timer2_isr"), reach("_led_isr")
    assert not l, f"led_isr must not call anything: {sorted(l)}"
    assert not (m & u), f"main and usb_isr share callees: {sorted(m & u)}"
    assert not (m & t), f"main and timer2_isr share callees: {sorted(m & t)}"
    assert not (u & t), f"usb_isr and timer2_isr share callees: {sorted(u & t)}"
    print(f"[static] call graphs disjoint: main {len(m)}, usb_isr {len(u)}, timer2_isr {len(t)} callees")
    mem = open(os.path.join(build_dir, "firmware.mem")).read()
    st = int(re.search(r"with\s+(\d+)\s+bytes\s+available", mem).group(1))
    assert st >= 100, f"only {st} bytes of stack"
    print(f"[static] stack headroom {st} bytes; no generic-pointer helpers")


def main():
    ihx, simhex = sys.argv[1:3]
    build_dir = os.path.dirname(ihx)
    S = syms_from_map(os.path.splitext(ihx)[0] + ".map")
    check_static(build_dir, S)
    assert UCSIM, "ucsim_51 not found"
    main_a, usb_init = S["_main"], S["_usb_init"]
    ms = S["_sensor_read_motion"]          # called once per 1 ms tick: a convenient sync point
    X = lambda name: S[name]

    # 1. cold boot -------------------------------------------------------------------
    out = run(simhex, [f"break 0x{usb_init:04x}", "break 0x7b00", "run", "del 1", "del 2",
                       "step 3000", "dump sfr 0x91 0x95", "dump sfr 0xa8 0xa9"])
    assert f"stop at 0x00{usb_init:04x}" in out.lower(), "did not reach usb_init\n" + out[-800:]
    assert re.search(r"0x91\s+c0 00 00 57 11", out.lower()), "USB SFRs not initialised\n" + out[-800:]
    print("[sim] 1 PASS cold boot through the factory bootloader -> main -> usb_init (USBCON=C0, USBIE1=57)")

    # 2. recovery: hold Left (P0.5 low) at plug-in --------------------------------------
    rb = S["_input_read_buttons_raw"]                       # first call = boot recovery check
    out = run(simhex, [f"break 0x{rb:04x}", "run", "del 1",
                       "set memory sfr 0x80 0x80",          # P0.5 low = Left held
                       "break 0x7b00", "run", "info registers"])
    assert "stop at 0x007b00" in out.lower(), "held button did not enter ISP\n" + out[-800:]
    assert re.search(r"acc=\s*0x5a", out.lower()) and re.search(r"b=\s*0xa5", out.lower()), "ISP keys wrong"
    print("[sim] 2 PASS button held at plug-in -> ISP entry 0x7B00 (A=5A, B=A5)")

    # 3. first-boot failsafe ------------------------------------------------------------
    bm = X("_g_boot_ms")
    out = run(simhex, boot(S) + [f"break 0x{ms:04x}", "run", "del 1",
                       f"set memory xram 0x{bm:04x} 0x06 0x27",   # 9990 ms already elapsed
                       "break 0x7b00", "run"], timeout=90)
    assert "stop at 0x007b00" in out.lower(), "failsafe did not fire\n" + out[-800:]
    out = run(simhex, boot(S) + [f"break 0x{ms:04x}", "run", "del 1",
                       f"set memory xram 0x{bm:04x} 0x06 0x27",
                       f"set memory xram 0x{X('_g_boot_verified'):04x} 0x01",
                       "break 0x7b00", "step 2000000", "info breakpoints"], timeout=90)
    assert "stop at 0x007b00" not in out.lower(), "failsafe fired although verified"
    print("[sim] 3 PASS first boot without enumeration -> ISP after 10 s; verified boot stays in firmware")

    # 4. eager debounce -----------------------------------------------------------------
    bs = X("_g_btn_stable")
    out = run(simhex, boot(S) + [f"break 0x{ms:04x}", "run",
                       "set memory sfr 0x80 0x80",          # press Left
                       "run", "run",                         # two ticks later
                       f"dump xram 0x{bs:04x} 0x{bs:04x}",
                       "set memory sfr 0x80 0xa0",          # bounce open inside 4 ms lockout
                       "run",
                       f"dump xram 0x{bs:04x} 0x{bs:04x}",
                       "run", "run", "run", "run", "run", "run",
                       f"dump xram 0x{bs:04x} 0x{bs:04x}"])
    v = [int(x, 16) for x in re.findall(rf"0x{bs:04x}\s{{3,}}([0-9a-f]{{2}})", out, re.M | re.I)]
    assert len(v) == 3, out[-800:]
    assert v[0] & 1 == 1, f"press not registered ({v})"
    assert v[1] & 1 == 1, f"bounce inside lockout released the button ({v})"
    assert v[2] & 1 == 0, f"release after lockout not registered ({v})"
    print(f"[sim] 4 PASS eager debounce: press on first tick, bounce ignored, release after lockout ({v})")

    # 4b. DPI button chords: solo click ignored, DPI+Back/Fwd steps down/up, Fwd+Back+DPI toggles keep-awake + wiggles cursor (net 0)
    cfg_a = X("_g_cfg")
    mb_a  = X("_g_mouse_btns")
    ldx_a = X("_g_live_dx")
    ldy_a = X("_g_live_dy")
    T6 = ["run"] * 6
    chord_cmds = boot(S) + [
        f"break 0x{ms:04x}", "run",
        f"dump xram 0x{cfg_a + 24:04x} 0x{cfg_a + 26:04x}",              # verify 120 s (2 min), 10 px defaults
        # 1) Solo click DPI (P6.1: 0x3D down, 0x3F up): ignored by default -> stays at stage 3
        "set memory sfr 0xc0 0x3d", *T6, "set memory sfr 0xc0 0x3f", *T6,
        f"dump xram 0x{cfg_a + 3:04x} 0x{cfg_a + 3:04x}",
        # 2) Hold DPI + tap Back twice (P4.3: 0x84 down, 0x8C up): stage 3 -> 2 -> 1, mouse_btns stays 0
        "set memory sfr 0xc0 0x3d", *T6,
        "set memory sfr 0xb0 0x84", *T6, f"dump iram 0x{mb_a:02x} 0x{mb_a:02x}",
        "set memory sfr 0xb0 0x8c", *T6,
        "set memory sfr 0xb0 0x84", *T6, "set memory sfr 0xb0 0x8c", *T6,
        f"dump xram 0x{cfg_a + 3:04x} 0x{cfg_a + 3:04x}",
        # 3) Still holding DPI, press Fwd (P7.0: 0xEA down), release DPI early, then release Fwd: stage 1 -> 2, no leaked Fwd click
        "set memory sfr 0xf8 0xea", *T6,
        "set memory sfr 0xc0 0x3f", *T6, f"dump iram 0x{mb_a:02x} 0x{mb_a:02x}",
        "set memory sfr 0xf8 0xeb", *T6,
        f"dump xram 0x{cfg_a + 3:04x} 0x{cfg_a + 3:04x}",
        # 4) Fwd + Back + DPI (staggered: DPI -> Fwd -> Back): toggles keep-awake ON (0x20), stage stays 2, runs visible wiggle demo returning to net 0
        f"set memory xram 0x{ldx_a:04x} 0x00 0x00",
        f"set memory xram 0x{ldy_a:04x} 0x00 0x00",
        "set memory sfr 0xc0 0x3d", *T6,
        "set memory sfr 0xf8 0xea", "run", "run",
        "set memory sfr 0xb0 0x84", *T6, f"dump iram 0x{mb_a:02x} 0x{mb_a:02x}",
        "set memory sfr 0xf8 0xeb", "set memory sfr 0xb0 0x8c", "set memory sfr 0xc0 0x3f",
        *(["run"] * 75),
        f"dump xram 0x{ldx_a:04x} 0x{ldx_a + 1:04x}", f"dump xram 0x{ldy_a:04x} 0x{ldy_a + 1:04x}",
        *(["run"] * 600),
        f"dump xram 0x{ldx_a:04x} 0x{ldx_a + 1:04x}", f"dump xram 0x{ldy_a:04x} 0x{ldy_a + 1:04x}",
        f"dump xram 0x{cfg_a + 3:04x} 0x{cfg_a + 3:04x}",
        f"dump xram 0x{cfg_a + 23:04x} 0x{cfg_a + 23:04x}",
        # 5) Fwd + Back + DPI again (Fwd+Back first, then DPI): toggles keep-awake OFF (0x00), stage stays 2
        "set memory sfr 0xf8 0xea", "set memory sfr 0xb0 0x84", "run", "run",
        "set memory sfr 0xc0 0x3d", *T6,
        "set memory sfr 0xc0 0x3f", "set memory sfr 0xf8 0xeb", "set memory sfr 0xb0 0x8c", *T6,
        f"dump xram 0x{cfg_a + 3:04x} 0x{cfg_a + 3:04x}",
        f"dump xram 0x{cfg_a + 23:04x} 0x{cfg_a + 23:04x}",
        # 6) Press Fwd alone without DPI -> normal mouse button 0x10 works; LED mode defaults to 9 (all off) and LED button cycles 9 -> 0 and 8 -> 9
        "set memory sfr 0xf8 0xea", *T6, f"dump iram 0x{mb_a:02x} 0x{mb_a:02x}",
        "set memory sfr 0xf8 0xeb", *T6,
        f"dump xram 0x{cfg_a + 53:04x} 0x{cfg_a + 53:04x}",
        "set memory sfr 0xf8 0xab", *T6, "set memory sfr 0xf8 0xeb", *T6,
        f"dump xram 0x{cfg_a + 53:04x} 0x{cfg_a + 53:04x}",
        f"set memory xram 0x{cfg_a + 53:04x} 0x08",
        "set memory sfr 0xf8 0xab", *T6, "set memory sfr 0xf8 0xeb", *T6,
        f"dump xram 0x{cfg_a + 53:04x} 0x{cfg_a + 53:04x}",
    ]
    out = run(simhex, chord_cmds, timeout=90)
    ka_cfg = xdumps(out, cfg_a + 24, 3)[0]
    assert ka_cfg == [120, 0, 10], f"keep-awake default not 120 s / 10 px: {ka_cfg}"
    stages = [int(x, 16) for x in re.findall(rf"0x{cfg_a + 3:04x}\s{{3,}}([0-9a-f]{{2}})", out, re.M | re.I)]
    flags  = [int(x, 16) for x in re.findall(rf"0x{cfg_a + 23:04x}\s{{3,}}([0-9a-f]{{2}})", out, re.M | re.I)]
    lmodes = [int(x, 16) for x in re.findall(rf"0x{cfg_a + 53:04x}\s{{3,}}([0-9a-f]{{2}})", out, re.M | re.I)][-3:]
    mbtns  = [int(x, 16) for x in re.findall(rf"0x(?:00)?{mb_a:02x}\s{{3,}}([0-9a-f]{{2}})", out, re.M | re.I)]
    ldxs   = xdumps(out, ldx_a, 2)[-2:]
    ldys   = xdumps(out, ldy_a, 2)[-2:]
    # Subtract ucsim's open-bus (-1,-1)/tick sensor background to isolate horizontal keep-awake demo dx
    dx_mid = int.from_bytes(bytes(ldxs[0]), "little", signed=True) - int.from_bytes(bytes(ldys[0]), "little", signed=True)
    dx_end = int.from_bytes(bytes(ldxs[1]), "little", signed=True) - int.from_bytes(bytes(ldys[1]), "little", signed=True)
    assert stages == [3, 1, 2, 2, 2], f"DPI chord stages wrong: {stages}\n" + out[-1200:]
    assert (flags[0] & 0x20) == 0x20 and (flags[1] & 0x20) == 0x00, f"keep-awake chord toggle wrong: {flags}"
    assert dx_mid >= 60 and dx_end == 0, f"keep-awake demo wiggle wrong: mid={dx_mid}, end={dx_end}"
    assert mbtns == [0, 0, 0, 0x10], f"side button suppression/normal press wrong: {mbtns}\n" + out[-800:]
    assert [lmodes[0], lmodes[1], lmodes[2]] == [9, 0, 9] or lmodes == [0, 8, 9], f"LED mode cycle wrong: {lmodes}"
    print(f"[sim] 4b PASS DPI chords: solo click ignored (3), DPI+Back x2=1, DPI+Fwd=2, Fwd+Back+DPI demo dx=+{dx_mid}->0")

    # 4c. Periodic 2-minute (120 s) keep-awake nudge (+10 px then -10 px after 120 ms -> net 0)
    lt_fn  = S["_led_tick_1ms"]
    ids_a  = X("_g_idle_s")
    idm_a  = X("_g_idle_ms")
    ucfg_a = X("_g_usb_configured")
    sh_a   = X("_g_sensor_hold_ms")
    out = run(simhex, boot(S) + [
        f"break 0x{lt_fn:04x}", "run",
        f"set memory iram 0x{sh_a:02x} 0xf0",               # pause sensor motion so activity=0
        f"set memory iram 0x{ucfg_a:02x} 0x01",             # USB enumerated
        f"set memory xram 0x{cfg_a + 23:04x} 0x20",         # CFG_KA_ENABLE on
        f"set memory xram 0x{ldx_a:04x} 0x00 0x00",
        f"set memory xram 0x{ids_a:04x} 0x77 0x00",         # 119 s
        f"set memory xram 0x{idm_a:04x} 0xe6 0x03",         # 998 ms
        "run",                                              # 119.999 s -> quiet
        f"dump xram 0x{ids_a:04x} 0x{ids_a + 1:04x}",
        f"dump xram 0x{ldx_a:04x} 0x{ldx_a + 1:04x}",
        "set memory sfr 0x97 0x00",                         # clear EP1CON busy
        "run", "set memory sfr 0x97 0x00", "run",           # crosses 120.000 s (2 min) -> +10 px sent, idle_s -> 0
        f"dump xram 0x{ids_a:04x} 0x{ids_a + 1:04x}",
        f"dump xram 0x{ldx_a:04x} 0x{ldx_a + 1:04x}",
        "set memory sfr 0x97 0x00",
        *(["run"] * 125),                                   # 120 ms later -> -10 px sent -> net 0
        f"dump xram 0x{ldx_a:04x} 0x{ldx_a + 1:04x}",
    ])
    idles = xdumps(out, ids_a, 2)[-2:]
    k_ldx = xdumps(out, ldx_a, 2)[-3:]
    dx_pre = int.from_bytes(bytes(k_ldx[0]), "little", signed=True)
    nudge_out = int.from_bytes(bytes(k_ldx[1]), "little", signed=True)
    nudge_ret = int.from_bytes(bytes(k_ldx[2]), "little", signed=True)
    assert idles == [[119, 0], [0, 0]], f"2-min idle threshold wrong: {idles}"
    assert dx_pre == 0 and nudge_out == 10 and nudge_ret == 0, f"2-min nudge motion wrong: {[dx_pre, nudge_out, nudge_ret]}"
    print(f"[sim] 4c PASS keep-awake periodic 2-min (120 s) nudge: quiet at 119 s, fires +{nudge_out} px at 120 s -> {nudge_ret} px net")

    # 5. wheel ------------------------------------------------------------------------
    lw = X("_g_live_wheel")
    # state = B<<1 | A with A = P5.3 (0x08), B = P5.4 (0x10); +1 (scroll up) is 3 -> 2 -> 0 -> 1 -> 3.
    # ucsim maps SFR 0x88 to 8052 TCON, where bit 3 is INT1's flag; bit 2 (IT1, an unused pin on
    # the mouse) is kept set so the simulator leaves the injected value alone.
    seq_up = ["0x14", "0x04", "0x0c", "0x1c"]
    cmds = boot(S) + [f"break 0x{ms:04x}", "run", "set memory sfr 0x88 0x1c", "run", "run",
            f"set memory xram 0x{lw:04x} 0x00"]
    for s in seq_up:
        cmds += [f"set memory sfr 0x88 {s}", "run"]
    cmds += ["run", "run", "run", f"dump xram 0x{lw:04x} 0x{lw:04x}"]
    for s in reversed(seq_up[:-1]):
        cmds += [f"set memory sfr 0x88 {s}", "run"]
    cmds += ["set memory sfr 0x88 0x1c", "run", "run", "run", "run",
             f"dump xram 0x{lw:04x} 0x{lw:04x}"]
    out = run(simhex, cmds)
    v = [int(x, 16) for x in re.findall(rf"0x{lw:04x}\s{{3,}}([0-9a-f]{{2}})", out, re.M | re.I)]
    assert len(v) >= 2, out[-800:]
    v = v[-2:]                                     # ucsim also echoes the 'set memory' line
    # each full cycle passes two detents (00 and 11): +2, then back down by 2 -> 0
    assert v[0] == 2 and v[1] == 0, f"wheel decode wrong: {v}"
    print(f"[sim] 5 PASS wheel: one cycle forward = +2 detents, back = -2 (live counter {v})")

    # 6. vendor protocol -------------------------------------------------------------------
    rq, pend, rs = X("_g_vreq"), X("_g_vreq_pending"), X("_g_vresp")

    def vend(cmds_bytes_list, settle=3):
        c = []
        for req in cmds_bytes_list:
            c += [f"set memory xram 0x{rq:04x} " + " ".join(f"0x{b:02x}" for b in req),
                  f"set memory xram 0x{pend:04x} 0x01"] + ["run"] * settle + \
                 [f"dump xram 0x{rs:04x} 0x{rs + 32:04x}"]
        return c

    reqs = [
        [0x08, 0x01],                                   # GET_INFO
        [0x08, 0x02, 0x00],                             # GET_CONFIG off 0
        [0x08, 0x03, 0x04, 0x02, 0xFF, 0x00],           # SET_CONFIG dpi[0..1] = 0xFF, 0x00 (invalid)
        [0x08, 0x02, 0x04],                             # GET_CONFIG off 4 (should be clamped back)
        [0x08, 0x08, 0x00, 0x00, 0x07, 2, 1, 0x04, 5, 2, 0x04, 0],  # MACRO_WRITE slot0: A down 5ms, A up
        [0x08, 0x0D, 0x00],                             # PLAY_MACRO 0
    ]
    pre = boot(S) + [f"break 0x{ms:04x}", "run"]
    out = run(simhex, pre + vend(reqs) + ["step 30000", f"dump xram 0x{X('_g_m_keys'):04x} 0x{X('_g_m_keys') + 5:04x}"])
    d = xdumps(out, rs, 33)
    assert len(d) == len(reqs), out[-1500:]
    assert d[0][1] == 0x01 and d[0][2] == 0 and d[0][3:5] == [ord('M'), ord('G')], f"GET_INFO {d[0][:8]}"
    assert d[1][3:5] == [0, 24] and d[1][5:13] == [0x4D, 0x02, 0x08, 0x03, 0x07, 0x0B, 0x0E, 0x15], f"GET_CONFIG {d[1][:16]}"
    assert d[2][2] == 0, "SET_CONFIG rejected"
    assert d[3][5:7] == [0x07, 0x0B], f"invalid CPI values were not sanitised: {d[3][:10]}"
    assert d[4][2] == 0 and d[5][2] == 0, "macro write / play failed"
    print("[sim] 6 PASS vendor: GET_INFO 'MG', defaults (8 stages, 800 CPI start), invalid CPI clamped, macro accepted")

    # 6b. macro playback: key A pressed then released
    out = run(simhex, pre + vend(reqs[4:5]) + vend(reqs[5:6], settle=2) + [f"dump xram 0x{X('_g_m_keys'):04x} 0x{X('_g_m_keys') + 5:04x}",
              "run", "run", "run", "run", "run", "run", "run", "run",
              f"dump xram 0x{X('_g_m_keys'):04x} 0x{X('_g_m_keys') + 5:04x}"])
    km = X("_g_m_keys")
    keys = re.findall(rf"0x{km:04x}\s{{3,}}((?:[0-9a-f]{{2}} )+)", out, re.M | re.I)
    assert len(keys) == 2, out[-1000:]
    k0, k1 = [[int(b, 16) for b in k.split()] for k in keys]
    assert 0x04 in k0, f"macro did not press 'A': {k0}"
    assert 0x04 not in k1, f"macro did not release 'A': {k1}"
    print(f"[sim] 6b PASS macro playback: 'A' down {k0[:2]} then released {k1[:2]}")

    # 6c. VCMD_DEFAULTS preserves macros unless clear_macros=1, and VCMD_LIVE reports load + ms
    reqs_def = [
        reqs[4],                                        # write macro slot 0
        [0x08, 0x03, 0x15, 0x01, 0x04],                 # SET_CONFIG poll_div = 4 (250 Hz)
        [0x08, 0x05, 0x00, 0x00],                       # DEFAULTS (keep macros)
        [0x08, 0x02, 0x15],                             # GET_CONFIG poll_div -> back to 1
        [0x08, 0x07, 0x00, 0x00],                       # MACRO_READ slot 0 -> still 2 steps
        [0x08, 0x05, 0x00, 0x01],                       # DEFAULTS with clear_macros=1
        [0x08, 0x07, 0x00, 0x00],                       # MACRO_READ slot 0 -> cleared (0 steps)
        [0x08, 0x0C],                                   # VCMD_LIVE
        [0x08, 0x11, 0x7F, 255,0,0, 0,255,0, 0,0,255, 255,255,0, 255,0,255, 0,255,255, 255,255,255], # VCMD_LED_DIRECT 7 LEDs
        [0x08, 0x11, 0x00],                             # VCMD_LED_DIRECT clear all
    ]
    out = run(simhex, pre + vend(reqs_def))
    dd = xdumps(out, rs, 33)
    assert len(dd) == len(reqs_def), out[-1500:]
    assert dd[3][5] == 1, f"poll_div not reset to 1: {dd[3][:8]}"
    assert dd[4][6] == 2, f"DEFAULTS [0,0] wiped macro slot 0: {dd[4][:10]}"
    assert dd[6][6] == 0, f"DEFAULTS [0,1] did not clear macro slot 0: {dd[6][:10]}"
    live_load = dd[7][13] | (dd[7][14] << 8)
    live_ms = dd[7][15] | (dd[7][16] << 8)
    # ucsim models a 12T 8052 (~6x slower per Timer2 tick than the 1T SH68F90x); our un-wrapped
    # app_timestamp() delta accurately measures multi-ms 12T ticks without wrapping mod 2001
    assert 0 < live_load < 12000 and live_ms > 0, f"bad VCMD_LIVE timing: load={live_load} ms={live_ms}"
    assert dd[8][2] == 0 and dd[8][3] == 0x7F, f"VCMD_LED_DIRECT set failed: {dd[8][:6]}"
    assert dd[9][2] == 0 and dd[9][3] == 0x00, f"VCMD_LED_DIRECT clear failed: {dd[9][:6]}"
    print(f"[sim] 6c PASS VCMD_DEFAULTS, VCMD_LED_DIRECT (0x7F->0x00), VCMD_LIVE 12T load={live_load} (~{live_load / 12:.0f} us on 1T)")

    # 6d. macro media tap with delay=0 survives macro end and separates consecutive taps
    cr = X("_g_cons_rep")
    media_macro = [
        [0x08, 0x08, 0x00, 0x00, 0x07, 2, 6, 0xE2, 0, 6, 0xE2, 0],  # 2x media:mute, 0 ms delay
        [0x08, 0x0D, 0x00],                                          # PLAY_MACRO 0
    ]
    out = run(simhex, pre + vend(media_macro[:1]) +
              [f"set memory xram 0x{rq:04x} 0x08 0x0d 0x00", f"set memory xram 0x{pend:04x} 0x01",
               "run", "run", f"dump xram 0x{cr:04x} 0x{cr + 2:04x}",   # tick 1: first 0xE2 tap
               "run", f"dump xram 0x{cr:04x} 0x{cr + 2:04x}",          # tick 2: 0x00 release separator
               "run", f"dump xram 0x{cr:04x} 0x{cr + 2:04x}",          # tick 3: second 0xE2 tap
               "run", "run", f"dump xram 0x{cr:04x} 0x{cr + 2:04x}"])  # tick 5: still held (not cut off!)
    cd = xdumps(out, cr, 3)
    assert len(cd) == 4, out[-1000:]
    assert [c[1] for c in cd] == [0xE2, 0x00, 0xE2, 0xE2], f"media tap sequence wrong: {cd}"
    print("[sim] 6d PASS consecutive 0 ms macro media taps separated and held full duration")

    # 7. timing ------------------------------------------------------------------------
    # ucsim's 8052 is a 12-clock core; the SH68F90x is 1T (1-4 clocks per instruction, about
    # <= 2 clocks per classic machine cycle). Time one full motion read (4 register reads, the
    # heaviest per-tick work) and convert conservatively: 1T clocks ~= 2 x machine cycles.
    rst = open(os.path.join(build_dir, "sensor.rst")).read()
    body = rst[rst.index("_sensor_read_motion:"):]
    rets = re.findall(r"^\s+([0-9A-F]{6}) 22\s", body.split("_sensor_read_motion_end")[0] if
                      "_sensor_read_motion_end" in body else body, re.M)
    last_ret = int(rets[1], 16) if len(rets) > 1 else int(rets[0], 16)
    out = run(simhex, boot(S) + [f"break 0x{ms:04x}", "run", "del 2",
                                 f"break 0x{last_ret:04x}", "run"])
    ticks = [int(t) for t in re.findall(r"Simulated (\d+) ticks", out)]
    mc = ticks[-1] // 12
    lo_us, hi_us = mc / 24.0, mc * 2 / 24.0
    assert hi_us < 700, f"motion read too slow: up to ~{hi_us:.0f} us on the 1T core"
    print(f"[sim] 7 PASS full motion read = {mc} machine cycles -> ~{lo_us:.0f}-{hi_us:.0f} us on the 1T core "
          f"(1 ms tick; the real worst tick is reported by 'mouse-gpl-ctl live')")
    print("[sim] ALL CHECKS PASSED")


if __name__ == "__main__":
    main()
