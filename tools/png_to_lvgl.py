#!/usr/bin/env python3
"""
Convert a PNG into an LVGL 9 image (C source file, RGB565 colour format).

The PNG's transparent areas are filled with a background colour (black by default),
so the result needs no alpha channel: smaller in flash and faster to draw.

Usage:
    python3 tools/png_to_lvgl.py assets/scion_logo.png main/scion_logo.c --name scion_logo --height 135 --brightness 40

--brightness darkens the image in advance (percent). Drawing a pre-darkened image is a plain
copy, much faster than letting LVGL blend it with an opacity on every frame.

Requires Pillow (pip install pillow).
"""
import argparse
from PIL import Image


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("png", help="input PNG file")
    p.add_argument("out", help="output .c file")
    p.add_argument("--name", required=True, help="C variable name (lv_image_dsc_t)")
    p.add_argument("--height", type=int, help="scale to this height in pixels (keeps aspect ratio)")
    p.add_argument("--background", default="000000", help="hex RGB colour for transparent areas")
    p.add_argument("--brightness", type=int, default=100, help="percent, 100 = unchanged (scales towards black)")
    a = p.parse_args()

    img = Image.open(a.png).convert("RGBA")
    if a.height:
        w = round(img.width * a.height / img.height)
        img = img.resize((w, a.height), Image.LANCZOS)   # Pillow resamples RGBA with premultiplied alpha

    bg = Image.new("RGBA", img.size, "#" + a.background)
    bg.alpha_composite(img)
    rgb = bg.convert("RGB")
    if a.brightness != 100:
        rgb = rgb.point(lambda v: v * a.brightness // 100)
    w, h = rgb.size

    # RGB565, little-endian (the ESP32's native byte order; LVGL swaps bytes when sending to the display)
    data = bytearray()
    raw = rgb.tobytes()                      # R, G, B, R, G, B, ...
    for i in range(0, len(raw), 3):
        r, g, b = raw[i], raw[i + 1], raw[i + 2]
        v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
        data += bytes((v & 0xFF, v >> 8))

    lines = []
    for i in range(0, len(data), 24):
        lines.append("    " + ", ".join(f"0x{x:02x}" for x in data[i:i + 24]) + ",")

    with open(a.out, "w") as f:
        f.write(f"""/*
 * {a.name}: {w} x {h} RGB565 image, brightness {a.brightness} %, generated from {a.png}
 * by tools/png_to_lvgl.py. Do not edit by hand; re-run the script instead.
 */
#include "lvgl.h"

static const uint8_t {a.name}_data[] = {{
{chr(10).join(lines)}
}};

const lv_image_dsc_t {a.name} = {{
    .header = {{
        .magic = LV_IMAGE_HEADER_MAGIC,
        .cf = LV_COLOR_FORMAT_RGB565,
        .w = {w},
        .h = {h},
        .stride = {w * 2},
    }},
    .data_size = sizeof({a.name}_data),
    .data = {a.name}_data,
}};
""")
    print(f"{a.out}: {w} x {h}, {len(data)} bytes")


if __name__ == "__main__":
    main()
