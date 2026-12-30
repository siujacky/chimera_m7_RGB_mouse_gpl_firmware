#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Embed the checked ISP image into the WebHID studio page so one HTML file can flash and configure.

usage: embed_firmware_html.py <mouse_gpl_isp.bin> <protocol.h> <template.html> <out.html>
"""
import base64, hashlib, re, sys

BEGIN, END = "/* __BEGIN_EMBEDDED_FW__ */", "/* __END_EMBEDDED_FW__ */"

def main():
    bin_path, proto, template, out = sys.argv[1:5]
    fw = open(bin_path, "rb").read()
    if len(fw) != 0x7000 or fw[0] != 0x02 or any(fw[0x6FFB:0x6FFE]):
        sys.exit(f"{bin_path}: not a valid 28 KiB ISP image")
    p = open(proto).read()
    ver = "%s.%s" % tuple(re.search(rf"#define FW_VER_{k}\s+(\d+)u", p).group(1) for k in ("MAJOR", "MINOR"))
    sha = hashlib.sha256(fw).hexdigest()
    block = (f'{BEGIN}\nconst FW_VER = "{ver}";\nconst FW_SHA256 = "{sha}";\n'
             f'const FW_B64 = "{base64.b64encode(fw).decode()}";\n{END}')
    html = open(template, encoding="utf-8").read()
    pat = re.compile(re.escape(BEGIN) + ".*?" + re.escape(END), re.S)
    if not pat.search(html):
        sys.exit("embed markers not found")
    open(out, "w", encoding="utf-8").write(pat.sub(lambda _: block, html, count=1))
    print(f"[web] {out}: Mouse GPL v{ver}, {len(fw)} B, SHA-256 {sha[:16]}...")

if __name__ == "__main__":
    main()
