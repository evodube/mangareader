#!/usr/bin/env python3
"""Test data for tests/names_test.cpp: a small Data\\MangaReader folder.

    python tests/make_data.py <folder>
"""
import os
import struct
import sys
import zipfile
import zlib


def tiny_jpeg():
    # smallest valid-looking JPEG header plus padding: enough for the archive tests (they don't decode)
    return b"\xff\xd8\xff\xe0" + b"\x00" * 200 + b"\xff\xd9"


def tiny_png():
    raw = b"\x00\xff\xff\xff"
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


def main(root):
    fr = os.path.join(root, "Frieren Beyond Journey's End")
    os.makedirs(fr, exist_ok=True)
    for vol, store in ((1, zipfile.ZIP_DEFLATED), (2, zipfile.ZIP_STORED)):
        with zipfile.ZipFile(os.path.join(fr, f"Vol {vol:02}.cbz"), "w", store) as z:
            for i in range(12, 0, -1):  # written out of order on purpose
                z.writestr(f"{i:03}.jpg", tiny_jpeg())
            z.writestr("ComicInfo.xml", "<ComicInfo/>")
            z.writestr("__MACOSX/._001.jpg", b"junk")
    db = os.path.join(root, "Dragon Ball", "Volume 2")
    os.makedirs(db, exist_ok=True)
    for i in (10, 2, 1):
        name = {1: "p1.png", 2: "p2.png", 10: "p10.png"}[i]
        open(os.path.join(db, name), "wb").write(tiny_png())
    br = os.path.join(root, "Broken")
    os.makedirs(br, exist_ok=True)
    open(os.path.join(br, "Vol 1.cbz"), "wb").write(b"not a zip")
    open(os.path.join(br, "Vol 2.cbr"), "wb").write(b"Rar!")
    open(os.path.join(root, "Loose v1.cbz"), "wb").write(b"x")


if __name__ == "__main__":
    main(sys.argv[1])
