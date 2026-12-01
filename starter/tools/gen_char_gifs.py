#!/usr/bin/env python3
"""Crop motion_set GIFs 640x360 -> 244x240 and emit LVGL-embeddable files.

Center-crop 16:9 to the 244:240 canvas, edge-flood near-navy paper to exact
panel #0e0e18, subsample to ~10 frames, 64-color shared palette. Originals
are ~2MB x 8 and will not fit the 4MB app partition.
"""

from __future__ import annotations

import hashlib
import pathlib
import tempfile
from collections import deque

from PIL import Image, ImageSequence

BG = (0x0E, 0x0E, 0x18)
BG_THR = 18
OUT_W = 244
OUT_H = 240
TARGET_FRAMES = 10
PALETTE_COLORS = 64
FRAME_MS = 300

ROOT = pathlib.Path(__file__).resolve().parents[1]
SRC_DIR = ROOT / "assets" / "rough_doodle" / "motion_set" / "gif"
OUT_DIR = ROOT / "main" / "assets" / "chars"
PREVIEW_DIR = pathlib.Path(tempfile.gettempdir()) / "char_preview"

POSE_JOBS: tuple[tuple[str, str], ...] = (
    ("fubuki_wx_day", "fubuki_sunny.gif"),
    ("fubuki_wx_night", "fubuki_night.gif"),
    ("fubuki_wx_rain", "fubuki_rain.gif"),
    ("fubuki_wx_cloud", "fubuki_cloudy.gif"),
    ("fubuki_wx_unk", "fubuki_unknow.gif"),
    ("gura_dehum", "gura_work.gif"),
    ("gura_relax", "gura_normal.gif"),
    ("gura_rest", "gura_reset.gif"),
)


def is_near_bg(rgb: tuple[int, int, int], thr: int) -> bool:
    r, g, b = rgb
    return abs(r - BG[0]) <= thr and abs(g - BG[1]) <= thr and abs(b - BG[2]) <= thr


def flood_bg(im: Image.Image, thr: int = BG_THR) -> Image.Image:
    im = im.copy()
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
        if not is_near_bg(pix[x, y], thr):
            return
        vis[i] = 1
        q.append((x, y))

    for x in range(w):
        push(x, 0)
        push(x, h - 1)
    for y in range(h):
        push(0, y)
        push(w - 1, y)
    while q:
        x, y = q.popleft()
        pix[x, y] = BG
        push(x + 1, y)
        push(x - 1, y)
        push(x, y + 1)
        push(x, y - 1)
    return im


def crop_box(sw: int, sh: int) -> tuple[int, int, int, int]:
    target_aspect = OUT_W / OUT_H
    src_aspect = sw / sh
    if src_aspect > target_aspect:
        cw = int(round(sh * target_aspect))
        ch = sh
        x0 = (sw - cw) // 2
        y0 = 0
    else:
        cw = sw
        ch = int(round(sw / target_aspect))
        x0 = 0
        y0 = (sh - ch) // 2
    return (x0, y0, x0 + cw, y0 + ch)


def pick_indices(n: int, target: int) -> list[int]:
    if n <= target:
        return list(range(n))
    return [round(i * (n - 1) / (target - 1)) for i in range(target)]


def process_gif(src: pathlib.Path) -> list[Image.Image]:
    im = Image.open(src)
    box = crop_box(*im.size)
    frames: list[Image.Image] = []
    for fr in ImageSequence.Iterator(im):
        rgb = fr.convert("RGB").crop(box).resize((OUT_W, OUT_H), Image.Resampling.LANCZOS)
        frames.append(flood_bg(rgb))
    idxs = pick_indices(len(frames), TARGET_FRAMES)
    pick = [frames[i] for i in idxs]
    n = len(pick)
    mont = Image.new("RGB", (OUT_W, OUT_H * n))
    for i, f in enumerate(pick):
        mont.paste(f, (0, i * OUT_H))
    pal = mont.quantize(colors=PALETTE_COLORS, method=Image.Quantize.MEDIANCUT)
    return [f.quantize(palette=pal) for f in pick]


def write_wrappers(entries: list[tuple[str, int]]) -> None:
    decls = [f"extern const lv_image_dsc_t {stem};" for stem, _ in entries]
    bodies = [
        '#include "char_states.h"',
        "",
        "#include <stdint.h>",
        "",
    ]
    for stem, size in entries:
        gif_name = f"{stem}_{OUT_W}x{OUT_H}.gif"
        bin_sym = gif_name.replace(".", "_")
        bodies.append(f'extern const uint8_t {bin_sym}_start[] asm("_binary_{bin_sym}_start");')
    bodies.append("")
    for stem, size in entries:
        gif_name = f"{stem}_{OUT_W}x{OUT_H}.gif"
        bin_sym = gif_name.replace(".", "_")
        bodies.extend(
            [
                f"const lv_image_dsc_t {stem} = {{",
                "    .header.magic = LV_IMAGE_HEADER_MAGIC,",
                "    .header.cf = LV_COLOR_FORMAT_RAW,",
                "    .header.flags = 0,",
                "    .header.w = CHAR_FRAME_W,",
                "    .header.h = CHAR_FRAME_H,",
                "    .header.stride = 0,",
                f"    .data_size = {size},",
                f"    .data = {bin_sym}_start,",
                "};",
                "",
            ]
        )
    header = OUT_DIR / "char_states.h"
    c_file = OUT_DIR / "char_states.c"
    header.write_text(
        "#pragma once\n"
        "\n"
        '#include "lvgl.h"\n'
        "\n"
        "#ifdef __cplusplus\n"
        'extern "C" {\n'
        "#endif\n"
        "\n"
        f"#define CHAR_FRAME_W {OUT_W}\n"
        f"#define CHAR_FRAME_H {OUT_H}\n"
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
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    PREVIEW_DIR.mkdir(parents=True, exist_ok=True)
    for old in list(OUT_DIR.glob("*.bin")) + list(OUT_DIR.glob("*_244x240.gif")):
        old.unlink()
        print(f"removed stale {old.name}")

    entries: list[tuple[str, int]] = []
    total = 0
    for stem, fname in POSE_JOBS:
        src = SRC_DIR / fname
        if not src.is_file():
            raise SystemExit(f"missing {src}")
        print(f"{src.relative_to(ROOT)} -> {stem}")
        frames = process_gif(src)
        dest = OUT_DIR / f"{stem}_{OUT_W}x{OUT_H}.gif"
        frames[0].save(
            dest,
            save_all=True,
            append_images=frames[1:],
            duration=FRAME_MS,
            loop=0,
            optimize=True,
            disposal=1,
        )
        size = dest.stat().st_size
        sha = hashlib.sha256(dest.read_bytes()).hexdigest()
        frames[0].convert("RGB").save(PREVIEW_DIR / f"{stem}.png")
        print(f"  {dest.relative_to(ROOT)} {len(frames)}f {size} bytes sha256={sha[:12]}")
        entries.append((stem, size))
        total += size

    write_wrappers(entries)
    print(f"total gif payload {total} bytes ({total / 1024:.0f} KiB)")
    print("CMake EMBED_FILES:")
    for stem, _ in entries:
        print(f'        "assets/chars/{stem}_{OUT_W}x{OUT_H}.gif"')


if __name__ == "__main__":
    main()
