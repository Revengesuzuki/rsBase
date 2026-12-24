#!/usr/bin/env python3
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
"""Takes the pictures out of icon.ico for the packages: icons.py <icon.ico> <out.png | out.icns>

A .png gets the picture of 256 pixels (Linux menu). An .icns gets 128 and 256 pixels, plus 128 at double size (macOS).
The .ico holds PNG pictures, and so does an .icns, so nothing is drawn again.
"""
import struct
import sys


def pictures(ico):
    count = struct.unpack("<HHH", ico[:6])[2]
    out = {}
    for k in range(count):
        width, _, _, _, _, _, size, at = struct.unpack("<BBBBHHII", ico[6 + 16 * k:22 + 16 * k])
        png = ico[at:at + size]
        if not png.startswith(b"\x89PNG"):
            sys.exit("icons.py: the .ico holds a picture that is not a PNG")
        out[width or 256] = png
    return out


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    with open(sys.argv[1], "rb") as f:
        pics = pictures(f.read())
    if sys.argv[2].endswith(".png"):
        data = pics[256]
    else:
        parts = b"".join(kind + struct.pack(">I", 8 + len(pics[size])) + pics[size]
                         for kind, size in ((b"ic07", 128), (b"ic13", 256), (b"ic08", 256)))
        data = b"icns" + struct.pack(">I", 8 + len(parts)) + parts
    with open(sys.argv[2], "wb") as f:
        f.write(data)


main()
