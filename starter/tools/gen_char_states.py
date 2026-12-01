#!/usr/bin/env python3
"""Slice Fubuki weather / unknown and Gura state sheets to RGB565 LE frames.

Panel background #0e0e18. Edge-flood near-white paper only so white hair/kimono
stays. All frames share one canvas so LVGL can swap src at the same size.
"""

from __future__ import annotations

import hashlib
import pathlib
import struct
from collections import deque

from PIL import Image

BG = (0x0E, 0x0E, 0x18)
WHITE_THR = 20
OUT_H = 240
CROP_PAD = 8

ROOT = pathlib.Path(__file__).resolve().parents[1]
ASSET_DIR = ROOT / "assets" / "rough_doodle"
OUT_DIR = ROOT / "main" / "assets" / "chars"

# Row-major from top-left: 晴晝, 晴夜, 雨, 陰／多雲.
FUBUKI_WEATHER_STEMS = (
    "fubuki_wx_day",
    "fubuki_wx_night",
    "fubuki_wx_rain",
    "fubuki_wx_cloud",
)
# Left to right: 抽濕開, 輕鬆, 休息.
GURA_STEMS = (
    "gura_dehum",
    "gura_relax",
    "gura_rest",
)


def rgb565_le(r: int, g: int, b: int) -> bytes:
    v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return struct.pack("<H", v)


def is_near_white(rgb: tuple[int, int, int], thr: int) -> bool:
    r, g, b = rgb
    return (255 - r) <= thr and (255 - g) <= thr and (255 - b) <= thr


def flood_key_white(
    im: Image.Image,
    bg: tuple[int, int, int],
    thr: int,
    seed_bottom: bool = True,
) -> Image.Image:
    im = im.convert("RGB")
    w, h = im.size
    pix = im.load()
    vis = bytearray(w * h)
    q: deque[tuple[int, int]] = deque()

    def push(x: int, y: int) -> None:
        if x < 0 or y < 0 or x >= w or y >= h:
            return
        i = y * w + x
        if vis[i]:
            return
        if not is_near_white(pix[x, y], thr):
            return
        vis[i] = 1
        q.append((x, y))

    for x in range(w):
        push(x, 0)
        if seed_bottom:
            push(x, h - 1)
    for y in range(h):
        push(0, y)
        push(w - 1, y)
    while q:
        x, y = q.popleft()
        pix[x, y] = bg
        push(x + 1, y)
        push(x - 1, y)
        push(x, y + 1)
        push(x, y - 1)
    return im


def content_bbox(im: Image.Image, bg: tuple[int, int, int], pad: int) -> tuple[int, int, int, int]:
    w, h = im.size
    pix = im.load()
    min_x, min_y, max_x, max_y = w, h, -1, -1
    for y in range(h):
        for x in range(w):
            if pix[x, y] != bg:
                if x < min_x:
                    min_x = x
                if y < min_y:
                    min_y = y
                if x > max_x:
                    max_x = x
                if y > max_y:
                    max_y = y
    if max_x < 0:
        return (0, 0, w, h)
    min_x = max(0, min_x - pad)
    min_y = max(0, min_y - pad)
    max_x = min(w - 1, max_x + pad)
    max_y = min(h - 1, max_y + pad)
    return (min_x, min_y, max_x + 1, max_y + 1)


def fit_keep_aspect(src: Image.Image, box_w: int, box_h: int, bg: tuple[int, int, int]) -> Image.Image:
    sw, sh = src.size
    scale = min(box_w / sw, box_h / sh)
    dw = max(1, int(round(sw * scale)))
    dh = max(1, int(round(sh * scale)))
    fitted = src.resize((dw, dh), Image.Resampling.LANCZOS)
    canvas = Image.new("RGB", (box_w, box_h), bg)
    canvas.paste(fitted, ((box_w - dw) // 2, (box_h - dh) // 2))
    return canvas


def split_grid(im: Image.Image, rows: int, cols: int) -> list[Image.Image]:
    w, h = im.size
    cells: list[Image.Image] = []
    for r in range(rows):
        for c in range(cols):
            x0 = c * w // cols
            y0 = r * h // rows
            x1 = (c + 1) * w // cols
            y1 = (r + 1) * h // rows
            cells.append(im.crop((x0, y0, x1, y1)))
    return cells


def split_horizontal_blobs(im: Image.Image, bg: tuple[int, int, int], expected: int) -> list[Image.Image]:
    w, h = im.size
    pix = im.load()
    col_has = [False] * w
    for x in range(w):
        for y in range(h):
            if pix[x, y] != bg:
                col_has[x] = True
                break
    runs: list[tuple[int, int]] = []
    i = 0
    while i < w:
        if not col_has[i]:
            i += 1
            continue
        j = i
        while j < w and col_has[j]:
            j += 1
        runs.append((i, j))
        i = j
    if len(runs) != expected:
        print(f"blob split found {len(runs)} runs, falling back to equal {expected}")
        return split_grid(im, 1, expected)
    cells: list[Image.Image] = []
    for x0, x1 in runs:
        pad = max(4, (x1 - x0) // 30)
        xa = max(0, x0 - pad)
        xb = min(w, x1 + pad)
        cells.append(im.crop((xa, 0, xb, h)))
    return cells


def key_and_crop(
    im: Image.Image,
    label: str,
    seed_bottom: bool = True,
    thr: int = WHITE_THR,
) -> Image.Image:
    keyed = flood_key_white(im, BG, thr, seed_bottom=seed_bottom)
    box = content_bbox(keyed, BG, CROP_PAD)
    crop = keyed.crop(box)
    print(f"  {label}: {im.size} -> crop {crop.size} box={box} seed_bottom={seed_bottom} thr={thr}")
    return crop


def write_rgb565(im: Image.Image, dest: pathlib.Path) -> bytes:
    px = im.tobytes()
    raw = bytearray(im.width * im.height * 2)
    o = 0
    for p in range(0, len(px), 3):
        raw[o : o + 2] = rgb565_le(px[p], px[p + 1], px[p + 2])
        o += 2
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(raw)
    return bytes(raw)


def write_wrappers(stems: list[str], out_w: int, out_h: int) -> None:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    header = OUT_DIR / "char_states.h"
    c_file = OUT_DIR / "char_states.c"
    decls = []
    bodies = [
        '#include "char_states.h"',
        "",
        "#include <stdint.h>",
        "",
    ]
    for stem in stems:
        bin_name = f"{stem}_{out_w}x{out_h}.bin"
        bin_sym = bin_name.replace(".", "_") + "_start"
        decls.append(f"extern const lv_image_dsc_t {stem};")
        bodies.append(f'extern const uint8_t {bin_sym}[] asm("_binary_{bin_sym}");')
    bodies.append("")
    bodies.append("#define FRAME_BYTES (CHAR_FRAME_W * CHAR_FRAME_H * 2)")
    bodies.append("")
    for stem in stems:
        bin_name = f"{stem}_{out_w}x{out_h}.bin"
        bin_sym = bin_name.replace(".", "_") + "_start"
        bodies.extend(
            [
                f"const lv_image_dsc_t {stem} = {{",
                "    .header.magic = LV_IMAGE_HEADER_MAGIC,",
                "    .header.cf = LV_COLOR_FORMAT_RGB565,",
                "    .header.flags = 0,",
                "    .header.w = CHAR_FRAME_W,",
                "    .header.h = CHAR_FRAME_H,",
                "    .header.stride = CHAR_FRAME_W * 2,",
                "    .data_size = FRAME_BYTES,",
                f"    .data = {bin_sym},",
                "};",
                "",
            ]
        )
    header.write_text(
        "#pragma once\n"
        "\n"
        '#include "lvgl.h"\n'
        "\n"
        "#ifdef __cplusplus\n"
        'extern "C" {\n'
        "#endif\n"
        "\n"
        f"#define CHAR_FRAME_W {out_w}\n"
        f"#define CHAR_FRAME_H {out_h}\n"
        "\n"
        + "\n".join(decls)
        + "\n"
        "\n"
        "#ifdef __cplusplus\n"
        "}\n"
        "#endif\n",
        encoding="utf-8",
        newline="\n",
    )
    c_file.write_text("\n".join(bodies), encoding="utf-8", newline="\n")
    print(f"wrote {header.relative_to(ROOT)} and {c_file.relative_to(ROOT)}")


def main() -> None:
    wx_src = ASSET_DIR / "fubuki_weather.jpg"
    unk_src = ASSET_DIR / "fubuki_unknow.jpg"
    gura_src = ASSET_DIR / "gura_state.jpg"
    for p in (wx_src, unk_src, gura_src):
        if not p.is_file():
            raise SystemExit(f"missing {p}")

    jobs: list[tuple[str, Image.Image]] = []

    print("fubuki_weather.jpg 2x2")
    wx = Image.open(wx_src).convert("RGB")
    for stem, cell in zip(FUBUKI_WEATHER_STEMS, split_grid(wx, 2, 2)):
        jobs.append((stem, key_and_crop(cell, stem)))

    print("fubuki_unknow.jpg")
    unk = Image.open(unk_src).convert("RGB")
    # Bust is cropped through the kimono: white cloth meets paper along the
    # bottom with no outline, so edge-flood would eat hair/kimono. Seal the
    # cut with panel BG before keying; paper still floods from top/sides.
    seal = 32
    pix = unk.load()
    for y in range(unk.height - seal, unk.height):
        for x in range(unk.width):
            pix[x, y] = BG
    jobs.append(("fubuki_wx_unk", key_and_crop(unk, "fubuki_wx_unk", seed_bottom=False, thr=8)))

    print("gura_state.jpg")
    gura = flood_key_white(Image.open(gura_src).convert("RGB"), BG, WHITE_THR)
    for stem, cell in zip(GURA_STEMS, split_horizontal_blobs(gura, BG, 3)):
        box = content_bbox(cell, BG, CROP_PAD)
        crop = cell.crop(box)
        print(f"  {stem}: {cell.size} -> crop {crop.size} box={box}")
        jobs.append((stem, crop))

    max_ratio = max(im.width / im.height for _, im in jobs)
    out_w = max(1, int(round(OUT_H * max_ratio)))
    out_h = OUT_H
    print(f"shared canvas {out_w}x{out_h} pad=#{BG[0]:02x}{BG[1]:02x}{BG[2]:02x}")

    stems = [stem for stem, _ in jobs]
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    for stem, crop in jobs:
        frame = fit_keep_aspect(crop, out_w, out_h, BG)
        bin_name = f"{stem}_{out_w}x{out_h}.bin"
        dest = OUT_DIR / bin_name
        raw = write_rgb565(frame, dest)
        sha = hashlib.sha256(raw).hexdigest()
        print(f"wrote {dest.relative_to(ROOT)} {frame.width}x{frame.height} {len(raw)} bytes sha256={sha[:12]}")

    write_wrappers(stems, out_w, out_h)


if __name__ == "__main__":
    main()
