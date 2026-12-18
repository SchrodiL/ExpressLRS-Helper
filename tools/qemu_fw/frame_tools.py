#!/usr/bin/env python3
"""Stats + PNG conversion for ELRS Helper QEMU framebuffer dumps.

Input formats:
  *.rgb565   raw 240x135 RGB565 little-endian (HMP/QMP `pmemsave 0x20000000 64800`)
  *.ppm      binary P6 PPM (QEMU `screendump`, when the QEMU build has PIXMAN)

Pure standard library (no Pillow needed). Prints one JSON line per file plus
optional pairwise diffs, and writes PNG next to each input.
"""
import argparse
import collections
import hashlib
import json
import struct
import sys
import zlib


def read_rgb565(path, width, height):
    raw = open(path, "rb").read()
    need = width * height * 2
    if len(raw) < need:
        raise SystemExit(f"{path}: short RGB565 dump ({len(raw)} < {need})")
    px = struct.unpack("<%dH" % (width * height), raw[:need])
    rgb = []
    for c in px:
        r = (c >> 11) & 0x1F
        g = (c >> 5) & 0x3F
        b = c & 0x1F
        rgb.append(((r * 255 + 15) // 31, (g * 255 + 31) // 63, (b * 255 + 15) // 31))
    return rgb, raw[:need]


def read_ppm(path):
    data = open(path, "rb").read()
    # P6 header: magic, width, height, maxval, separated by whitespace/comments
    tokens = []
    i = 0
    while len(tokens) < 4 and i < len(data):
        c = data[i:i + 1]
        if c in b" \t\r\n":
            i += 1
            continue
        if c == b"#":
            while i < len(data) and data[i:i + 1] != b"\n":
                i += 1
            continue
        j = i
        while j < len(data) and data[j:j + 1] not in b" \t\r\n":
            j += 1
        tokens.append(data[i:j])
        i = j
    if tokens[0] != b"P6":
        raise SystemExit(f"{path}: not a binary P6 PPM")
    w, h, maxv = int(tokens[1]), int(tokens[2]), int(tokens[3])
    i += 1  # exactly one whitespace byte after maxval
    pix = data[i:i + w * h * 3]
    if len(pix) < w * h * 3:
        raise SystemExit(f"{path}: short PPM payload")
    rgb = [(pix[k], pix[k + 1], pix[k + 2]) for k in range(0, w * h * 3, 3)]
    return w, h, rgb, pix


def write_png(path, width, height, rgb, scale=1):
    rows = []
    for y in range(height):
        row = bytearray()
        for x in range(width):
            r, g, b = rgb[y * width + x]
            if scale == 1:
                row += bytes((r, g, b))
            else:
                row += bytes((r, g, b)) * scale
        for _ in range(scale):
            rows.append(b"\x00" + bytes(row))

    def chunk(tag, payload):
        c = struct.pack(">I", len(payload)) + tag + payload
        return c + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width * scale, height * scale, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(b"".join(rows), 9))
    png += chunk(b"IEND", b"")
    open(path, "wb").write(png)


def stats(path, width, height, png_path=None, scale=1):
    if path.lower().endswith(".ppm"):
        w, h, rgb, payload = read_ppm(path)
    else:
        w, h = width, height
        rgb, payload = read_rgb565(path, width, height)
    counts = collections.Counter(rgb)
    sha = hashlib.sha256(payload).hexdigest()
    top_rgb, top_count = counts.most_common(1)[0]
    stats = {
        "file": path,
        "width": w,
        "height": h,
        "bytes": len(payload),
        "sha256": sha,
        "unique_rgb": len(counts),
        "nonblack_pixels": sum(1 for p in rgb if p != (0, 0, 0)),
        "top_color": f"#{top_rgb[0]:02x}{top_rgb[1]:02x}{top_rgb[2]:02x}",
        "top_color_light": sum(top_rgb) >= 450,
        "top_colors": [[f"#{r:02x}{g:02x}{b:02x}", n] for (r, g, b), n in counts.most_common(6)],
    }
    if png_path:
        write_png(png_path, w, h, rgb, scale=scale)
        stats["png"] = png_path
    stats["_rgb"] = rgb
    return stats


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("files", nargs="+")
    ap.add_argument("--width", type=int, default=240)
    ap.add_argument("--height", type=int, default=135)
    ap.add_argument("--png-dir", default=None)
    ap.add_argument("--scale", type=int, default=2)
    ap.add_argument("--no-png", action="store_true")
    ap.add_argument("--require-nonblank", action="store_true",
                    help="exit 1 if any frame has < 200 non-black pixels or < 3 colours")
    args = ap.parse_args(argv)

    results = []
    for f in args.files:
        png = None
        if not args.no_png and args.png_dir:
            import os
            os.makedirs(args.png_dir, exist_ok=True)
            png = os.path.join(args.png_dir, os.path.splitext(os.path.basename(f))[0] + ".png")
        s = stats(f, args.width, args.height, png, args.scale)
        results.append(s)

    # pairwise pixel diffs against the first frame
    if len(results) > 1:
        base = results[0]["_rgb"]
        for s in results[1:]:
            cur = s["_rgb"]
            s["diff_pixels_vs_first"] = sum(1 for a, b in zip(base, cur) if a != b)

    for s in results:
        s.pop("_rgb", None)
        print(json.dumps(s, separators=(",", ":")))

    if args.require_nonblank:
        for s in results:
            if s["nonblack_pixels"] < 200 or s["unique_rgb"] < 3:
                print(f"BLANK/TINY FRAME: {s['file']}", file=sys.stderr)
                return 1
        if len(results) > 1 and all(s["sha256"] == results[0]["sha256"] for s in results[1:]):
            print("ALL FRAMES IDENTICAL", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
