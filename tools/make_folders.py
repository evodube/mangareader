#!/usr/bin/env python3
"""Makes Data\\MangaReader\\<Series>\\ for every series in Manga Collector, named exactly as its books are in the game.

    python tools/make_folders.py <path to MangaCollector.esp>

Each folder gets a short text file (so the folder survives zipping) listing the volumes Manga Collector has.
"""
import collections
import os
import re
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "dist", "Data", "MangaReader")
NOTE = "Put your files here.txt"


def records(b, off, end):
    while off < end:
        tag = b[off:off + 4]
        if tag == b"GRUP":
            size = struct.unpack_from("<I", b, off + 4)[0]
            yield from records(b, off + 24, off + size)
            off += size
        else:
            size, flags = struct.unpack_from("<II", b, off + 4)
            data = b[off + 24:off + 24 + size]
            if flags & 0x40000:
                data = zlib.decompress(data[4:])
            yield tag, data
            off += 24 + size


def subrecords(d):
    i = 0
    while i + 6 <= len(d):
        tag = d[i:i + 4]
        n = struct.unpack_from("<H", d, i + 4)[0]
        yield tag, d[i + 6:i + 6 + n]
        i += 6 + n


def main(esp):
    b = open(esp, "rb").read()
    hsize = struct.unpack_from("<I", b, 4)[0]
    series = collections.OrderedDict()
    for tag, data in records(b, 24 + hsize, len(b)):
        if tag != b"BOOK":
            continue
        name = dict(subrecords(data)).get(b"FULL", b"").rstrip(b"\0").decode("utf-8", "replace")
        m = re.match(r"^(.*?)\s+Vol\.\s*(\d+)(?:\s*-\s*(\d+))?\s*$", name)
        if m:
            label = m.group(2) + (f"-{m.group(3)}" if m.group(3) else "")
            series.setdefault(m.group(1), []).append((int(m.group(2)), label))
    bad = '<>:"/\\|?*'
    for name, vols in series.items():
        folder = "".join(c for c in name if c not in bad).rstrip(" .")
        path = os.path.join(OUT, folder)
        os.makedirs(path, exist_ok=True)
        vols.sort()
        omnibus = any("-" in label for _, label in vols)
        with open(os.path.join(path, NOTE), "w", encoding="utf-8", newline="\r\n") as f:
            f.write(f"{name}\n")
            if omnibus:
                f.write("Manga Collector has " + ", ".join(f"Vol. {label}" for _, label in vols) + " (two volumes in one book).\n")
                f.write("Name each file after the book's first volume: " + ", ".join(f'"Vol. {label}.cbz"' for _, label in vols) + " work.\n\n")
            else:
                f.write(f"Manga Collector has volumes {vols[0][0]} to {vols[-1][0]}.\n\n")
            f.write("Put your CBZ files (or a folder of pictures per volume) in this folder.\n")
            f.write('Any file name works, as long as it has the volume in it: "v01", "Vol. 1", "Vol 1" or "Volume 1".\n')
            if omnibus:
                for _, label in vols:
                    f.write(f"    Vol. {label}.cbz\n")
            else:
                f.write(f"    {name} v01.cbz\n")
                f.write("    Vol 02.cbz\n")
        print(f"{folder}: {len(vols)} volumes")
    print(len(series), "series")


if __name__ == "__main__":
    main(sys.argv[1])
