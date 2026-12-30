#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Smallest complete example of lighting single LEDs on the Mouse GPL firmware (Linux, no
dependencies). Protocol: docs/HID_PROTOCOL.md.

  led_notify_example.py 1 ff0000            LED 1 red (new mail)
  led_notify_example.py 2 0000ff blink      LED 2 blue, blinking (new message)
  led_notify_example.py 1 off               LED 1 back to the normal effect
"""
import fcntl
import glob
import os
import sys

STYLES = {"off": 0, "steady": 1, "blink": 2, "breathe": 3}


def find_mouse():
    """The hidraw node of the vendor interface: 3402:0200 whose descriptor has report ID 8."""
    for hid in glob.glob("/sys/class/hidraw/hidraw*"):
        dev = os.path.realpath(os.path.join(hid, "device"))
        try:
            uevent = open(os.path.join(dev, "uevent")).read()
            desc = open(os.path.join(dev, "report_descriptor"), "rb").read()
        except OSError:
            continue
        if "HID_ID=0003:00003402:00000200" in uevent and bytes([0x85, 0x08]) in desc:
            return "/dev/" + os.path.basename(hid)
    raise SystemExit("mouse not found (is the GPL firmware flashed and the udev rule installed?)")


def hidioc(nr, size):                       # HIDIOCSFEATURE = nr 6, HIDIOCGFEATURE = nr 7
    return (3 << 30) | (size << 16) | (ord("H") << 8) | nr


def led_override(fd, mask, r, g, b, style):
    """Returns the mask of LEDs that are overridden after the command."""
    req = bytearray(33)
    req[0:7] = bytes([0x08, 0x10, mask, r, g, b, style])
    fcntl.ioctl(fd, hidioc(6, 33), req)     # send feature report 8
    for _ in range(200):
        resp = bytearray(33)
        resp[0] = 0x08
        fcntl.ioctl(fd, hidioc(7, 33), resp)  # read feature report 8
        if resp[1] == 0x10 and resp[2] != 1:  # our command, no longer "busy"
            if resp[2] != 0:
                raise SystemExit("the firmware rejected the command (older than v1.3?)")
            return resp[3]
    raise SystemExit("no answer from the mouse")


def main(argv):
    if len(argv) < 2:
        raise SystemExit(__doc__)
    led = int(argv[0])
    if not 1 <= led <= 7:
        raise SystemExit("LED number 1..7")
    if argv[1] == "off":
        r = g = b = style = 0
    else:
        rgb = int(argv[1].lstrip("#"), 16)
        r, g, b = rgb >> 16, (rgb >> 8) & 0xFF, rgb & 0xFF
        style = STYLES[argv[2]] if len(argv) > 2 else 1
    fd = os.open(find_mouse(), os.O_RDWR)
    active = led_override(fd, 1 << (led - 1), r, g, b, style)
    print("LEDs overridden now:", " ".join(str(i + 1) for i in range(7) if active >> i & 1) or "none")


if __name__ == "__main__":
    main(sys.argv[1:])
