#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Build and verify the 28 KiB ISP firmware image (0x0000..0x6FFF) for the Mouse GPL
firmware from SDCC Intel HEX output, plus a 32 KiB simulator image.

usage: make_image.py <in.ihx> <bootloader.bin|-> <out_prefix>
"""
import os
import sys

FIRMWARE_SIZE = 0x7000
CODE_LIMIT    = 0x6000   # code must stay below the NVM window
NVM_START     = 0x6000   # 0x6000 macros, 0x6200..0x65FF config journal, 0x6600 boot marker
NVM_END       = 0x6800
RELOC_VEC     = 0x6FFB   # the bootloader jumps here (LJMP <reset target>)


def parse_ihx(path):
    mem = {}
    upper = 0
    with open(path, "r", encoding="utf-8") as fp:
        for raw in fp:
            line = raw.strip()
            if not line.startswith(":"):
                continue
            b = bytes.fromhex(line[1:])
            cnt, addr, rectype = b[0], (b[1] << 8) | b[2], b[3]
            payload = b[4:4 + cnt]
            if rectype == 0x00:
                for i, val in enumerate(payload):
                    mem[upper + addr + i] = val
            elif rectype == 0x01:
                break
            elif rectype == 0x04:
                upper = ((payload[0] << 8) | payload[1]) << 16
    return mem


def sim_bootloader_stub():
    """Open stub used when no local bootloader dump exists (simulation only)."""
    bl = bytearray([0xFF] * 0x1000)
    bl[0x0000:0x0003] = bytes([0x02, 0x6F, 0xFB])          # 7000: LJMP 6FFB
    bl[0x0B00:0x0B0F] = bytes([
        0xB4, 0x5A, 0x09,       # 7B00: CJNE A,#5A,7B0C
        0xE5, 0xF0,             # 7B03: MOV A,B
        0xB4, 0xA5, 0x04,       # 7B05: CJNE A,#A5,7B0C
        0x00, 0x00,             # 7B08
        0x80, 0xFE,             # 7B0A: SJMP 7B0A  (ISP reached)
        0x02, 0x70, 0x00,       # 7B0C: LJMP 7000
    ])
    return bytes(bl)


def write_ihx(path, data):
    lines = []
    for addr in range(0, len(data), 16):
        chunk = data[addr:addr + 16]
        rec = bytearray([len(chunk), (addr >> 8) & 0xFF, addr & 0xFF, 0x00]) + chunk
        lines.append(":" + (rec + bytes([(-sum(rec)) & 0xFF])).hex().upper())
    lines.append(":00000001FF")
    with open(path, "w", encoding="utf-8") as fp:
        fp.write("\n".join(lines) + "\n")


def main():
    if len(sys.argv) != 4:
        print(__doc__, file=sys.stderr)
        sys.exit(1)
    ihx_path, bl_path, out_prefix = sys.argv[1:4]
    mem = parse_ihx(ihx_path)
    if not mem:
        raise SystemExit("empty Intel HEX input")

    top = max(mem)
    print(f"[image] code: {len(mem)} bytes, highest address 0x{top:04X} (limit < 0x{CODE_LIMIT:04X})")
    if top >= CODE_LIMIT:
        raise SystemExit(f"code at 0x{top:04X} overlaps the NVM window at 0x{CODE_LIMIT:04X}")

    img = bytearray(FIRMWARE_SIZE)          # erased flash reads 0x00 on this MCU
    for addr, val in mem.items():
        img[addr] = val

    # --- safety checks -----------------------------------------------------------
    assert img[0] == 0x02, "0x0000 must be LJMP"
    reset = (img[1] << 8) | img[2]
    assert 0x0040 <= reset < CODE_LIMIT, f"bad reset target 0x{reset:04X}"
    assert img[0x0003] == 0x02, "Timer2 vector 0x0003 must be LJMP"
    assert img[0x003B] == 0x02, "USB vector 0x003B must be LJMP"

    isp_seq = bytes([0x75, 0xF0, 0xA5, 0x74, 0x5A, 0x02, 0x7B, 0x00])   # MOV B,#A5; MOV A,#5A; LJMP 7B00
    pos = img.find(isp_seq, 0, CODE_LIMIT)
    assert pos != -1, "ISP jump sequence (A=5A, B=A5, LJMP 7B00) missing"
    print(f"[image] ISP jump sequence at 0x{pos:04X}")

    for name, sig in (("feature report 5 (ISP)", "0600FF0901A1018505"),
                      ("feature report 8 (vendor)", "0600FF0901A1018508"),
                      ("boot mouse descriptor", "05010902A101")):
        assert img.find(bytes.fromhex(sig), 0, CODE_LIMIT) != -1, f"{name} missing"
    print("[image] HID descriptors: mouse, feature 5 (ISP), feature 8 (vendor) present")

    assert all(b == 0 for b in img[NVM_START:FIRMWARE_SIZE]), "NVM window / tail must be erased (0x00)"
    print("[image] NVM 0x6000..0x6FFF erased; boot-verified marker at 0x6600 cleared (first-boot failsafe armed)")

    open(f"{out_prefix}_isp.bin", "wb").write(img)
    write_ihx(f"{out_prefix}_isp.hex", img)

    if bl_path != "-" and os.path.exists(bl_path):
        bl = open(bl_path, "rb").read()
        src = bl_path
    else:
        bl = sim_bootloader_stub()
        src = "open stub"
    assert len(bl) == 0x1000
    sim = bytearray(img) + bytearray(bl)
    sim[0:3] = bytes([0x02, 0x70, 0x00])
    sim[RELOC_VEC:RELOC_VEC + 3] = bytes([0x02, img[1], img[2]])
    # ucsim models a stock 8052, whose Timer2 vector is 0x002B (enabled by IE.5) instead of the
    # SH68F90x vector 0x0003 (IEN0.0). Route 0x002B to the same handler in the simulator image only.
    assert sim[0x2B] == 0x32, "vector 0x002B expected to be an unused RETI"
    sim[0x2B:0x2E] = bytes([0x02, img[4], img[5]])
    open(f"{out_prefix}_sim_32k.bin", "wb").write(sim)
    write_ihx(f"{out_prefix}_sim_32k.hex", sim)
    print(f"[image] wrote {out_prefix}_isp.bin ({len(img)} B) and {out_prefix}_sim_32k.hex (bootloader: {src})")


if __name__ == "__main__":
    main()
