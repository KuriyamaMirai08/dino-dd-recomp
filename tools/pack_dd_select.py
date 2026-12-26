#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Pack Double Dragon (Neo Geo 1995) Character Select Screen assets
into a compact standalone binary pack (`assets/dd_select.pack`, magic `DDS1`).

Reads ONLY from the locally extracted art directory produced by `tools/extract_dd_rom.py`
from the user's own `doubledr.zip` (default: `work/dd_art`).

Writes:
  - assets/dd_select.pack
  - reports/dd_select_pack_preview.png  (contact sheet verifying all 12 fighters)
"""

from __future__ import annotations

import argparse
import json
import os
import struct
from pathlib import Path
from typing import List, Tuple

import numpy as np
from PIL import Image, ImageDraw

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_DD_ART = REPO_ROOT / "work" / "dd_art"
OUT_PACK = REPO_ROOT / "assets" / "dd_select.pack"
OUT_PREVIEW = REPO_ROOT / "reports" / "dd_select_pack_preview.png"

FIGHTERS_DIR = REPO_ROOT / "fighters"

# Exact Neo Geo 1995 Double Dragon 6x2 roster order (matches portraits_overview.png)
ROSTER = [
    (cid, disp, (FIGHTERS_DIR / f"{cid}.json").exists())
    for cid, disp in [
        ("billy",    "BILLY"),
        ("jimmy",    "JIMMY"),
        ("marian",   "MARIAN"),
        ("abobo",    "ABOBO"),
        ("amon",     "AMON"),
        ("eddie",    "EDDIE"),
        ("rebecca",  "REBECCA"),
        ("dulton",   "DULTON"),
        ("cheng_fu", "CHENG-FU"),
        ("burnov",   "BURNOV"),
        ("duke",     "DUKE"),
        ("shuko",    "SHUKO"),
    ]
]

IDLE_SCALE = 0.72  # Fits every fighter (even 152px Abobo -> 109px) cleanly inside right showcase pedestal!


def make_black_silhouette(im: Image.Image, fill_rgb=(12, 14, 22), rim_rgb=(34, 38, 54)) -> Image.Image:
    """Create an authentic arcade 'blacked-out locked fighter' portrait/sprite silhouette
    preserving exact alpha silhouette with subtle moody rim highlight along interior edges."""
    arr = np.array(im.convert("RGBA"), dtype=np.uint8)
    alpha = arr[..., 3] > 20
    out = np.zeros_like(arr)
    if not np.any(alpha):
        return Image.fromarray(out, "RGBA")

    # Detect edge pixels (alpha true, at least one 4-neighbor alpha false) for subtle rim contour
    padded = np.pad(alpha, 1, mode="constant", constant_values=False)
    interior = (
        padded[1:-1, 1:-1]
        & padded[:-2, 1:-1]
        & padded[2:, 1:-1]
        & padded[1:-1, :-2]
        & padded[1:-1, 2:]
    )
    rim = alpha & (~interior)

    # Slight luminance hint (very dark 8% of original luma) so facial silhouette stays readable like Neo Geo locked portraits
    luma = (0.299 * arr[..., 0] + 0.587 * arr[..., 1] + 0.114 * arr[..., 2]).astype(np.float32)
    hint = np.clip((luma * 0.08).astype(np.int32), 0, 18)

    out[alpha, 0] = np.clip(fill_rgb[0] + hint[alpha], 0, 255)
    out[alpha, 1] = np.clip(fill_rgb[1] + hint[alpha], 0, 255)
    out[alpha, 2] = np.clip(fill_rgb[2] + hint[alpha], 0, 255)
    out[alpha, 3] = 255

    out[rim, 0] = rim_rgb[0]
    out[rim, 1] = rim_rgb[1]
    out[rim, 2] = rim_rgb[2]
    out[rim, 3] = 255
    return Image.fromarray(out, "RGBA")


def make_dim_logo(im: Image.Image) -> Image.Image:
    """Dimmed steel-gray variant of name logo for locked characters."""
    arr = np.array(im.convert("RGBA"), dtype=np.float32)
    luma = 0.299 * arr[..., 0] + 0.587 * arr[..., 1] + 0.114 * arr[..., 2]
    out = np.zeros_like(arr, dtype=np.uint8)
    out[..., 0] = np.clip(luma * 0.38, 0, 255).astype(np.uint8)
    out[..., 1] = np.clip(luma * 0.40, 0, 255).astype(np.uint8)
    out[..., 2] = np.clip(luma * 0.48, 0, 255).astype(np.uint8)
    out[..., 3] = arr[..., 3].astype(np.uint8)
    return Image.fromarray(out, "RGBA")


def load_idle_frame0(dd_root: Path, char_id: str) -> Tuple[Image.Image, int, int]:
    """Load action 0 frame 0 scaled to IDLE_SCALE, facing LEFT (original Neo Geo orientation, toward center)."""
    cdir = dd_root / "characters" / char_id
    anim_data = json.loads((cdir / "animation.json").read_text(encoding="utf-8"))
    by_id = {a["action_id"]: a for a in anim_data["animations"]}
    fr = by_id[0]["frames"][0]
    meta = anim_data["frames"][str(fr["meta_id"])]
    im = Image.open(cdir / fr["frame_file"]).convert("RGBA")
    # Original extracted sprites face left; keep facing left toward the showcase center!
    ax = int(meta["anchor_x"])
    ay = int(meta["anchor_y"])
    nw = max(1, int(round(im.width * IDLE_SCALE)))
    nh = max(1, int(round(im.height * IDLE_SCALE)))
    nax = int(round(ax * IDLE_SCALE))
    nay = int(round(ay * IDLE_SCALE))
    return im.resize((nw, nh), Image.Resampling.NEAREST), nax, nay


def pack_image(im: Image.Image, ax: int, ay: int, images: List[tuple], pix_chunks: List[bytes], pix_offset: List[int]) -> int:
    rgba = im.convert("RGBA")
    raw = rgba.tobytes("raw", "RGBA")
    idx = len(images)
    images.append((rgba.width, rgba.height, ax, ay, pix_offset[0]))
    pix_chunks.append(raw)
    pix_offset[0] += len(raw)
    return idx


def build_select_pack(dd_root: Path, out_pack: Path = OUT_PACK, out_preview: Path = OUT_PREVIEW) -> None:
    images: List[tuple] = []
    pix_chunks: List[bytes] = []
    pix_offset = [0]

    def add(path: Path, ax: int = 0, ay: int = 0) -> int:
        im = Image.open(path).convert("RGBA")
        return pack_image(im, ax, ay, images, pix_chunks, pix_offset)

    # Fixed UI sprite indices 0..2:
    # 0: PLAYER SELECT banner (254x23)
    # 1: 1P cursor frame A (48x32)
    # 2: 1P cursor frame B (48x32)
    banner_idx = add(dd_root / "effects_ui/logos_ui/ui_player_select_banner.png")
    cursor0_idx = add(dd_root / "effects_ui/logos_ui/ui_cursor_1p.png")
    cursor1_idx = add(dd_root / "effects_ui/logos_ui/ui_cursor_1p_alt.png")
    assert (banner_idx, cursor0_idx, cursor1_idx) == (0, 1, 2)

    # Per-fighter entries (12 fighters, 7 sprites each -> starting at index 3):
    #   +0: icon_color (32x32)
    #   +1: icon_locked (32x32 black silhouette)
    #   +2: bust_color (96x112)
    #   +3: bust_locked (96x112 black silhouette)
    #   +4: name_color
    #   +5: name_locked (dimmed steel)
    #   +6: idle_silhouette (for right pedestal preview of locked fighters)
    preview = Image.new("RGBA", (6 * 124 + 20, 2 * 165 + 48), (12, 16, 28, 255))
    draw = ImageDraw.Draw(preview)
    banner_im = Image.open(dd_root / "effects_ui/logos_ui/ui_player_select_banner.png").convert("RGBA")
    preview.alpha_composite(banner_im, ((preview.width - banner_im.width) // 2, 8))

    for idx, (cid, label, unlocked) in enumerate(ROSTER):
        icon_im = Image.open(dd_root / f"portraits/select_icons/{cid}_icon_A.png").convert("RGBA")
        bust_im = Image.open(dd_root / f"portraits/select_portraits/{cid}_select_A.png").convert("RGBA")
        name_im = Image.open(dd_root / f"effects_ui/logos_ui/ui_name_{cid}.png").convert("RGBA")
        idle_im, idle_ax, idle_ay = load_idle_frame0(dd_root, cid)

        icon_blk = make_black_silhouette(icon_im, fill_rgb=(10, 12, 20), rim_rgb=(36, 42, 60))
        bust_blk = make_black_silhouette(bust_im, fill_rgb=(9, 11, 19), rim_rgb=(38, 44, 66))
        name_dim = make_dim_logo(name_im)
        idle_blk = make_black_silhouette(idle_im, fill_rgb=(8, 10, 18), rim_rgb=(42, 50, 74))

        pack_image(icon_im, 0, 0, images, pix_chunks, pix_offset)
        pack_image(icon_blk, 0, 0, images, pix_chunks, pix_offset)
        pack_image(bust_im, 0, 0, images, pix_chunks, pix_offset)
        pack_image(bust_blk, 0, 0, images, pix_chunks, pix_offset)
        pack_image(name_im, 0, 0, images, pix_chunks, pix_offset)
        pack_image(name_dim, 0, 0, images, pix_chunks, pix_offset)
        pack_image(idle_blk, idle_ax, idle_ay, images, pix_chunks, pix_offset)

        # Draw preview tile showing exact live state (Jimmy bright, 11 others blacked out)
        col, row = idx % 6, idx // 6
        px = 14 + col * 124
        py = 42 + row * 165
        draw.rectangle([px, py, px + 116, py + 156], fill=(18, 22, 38, 255),
                       outline=(255, 210, 70, 255) if unlocked else (58, 64, 88, 255), width=2)
        preview.alpha_composite(bust_im if unlocked else bust_blk, (px + 10, py + 4))
        preview.alpha_composite(icon_im if unlocked else icon_blk, (px + 4, py + 120))
        nm = name_im if unlocked else name_dim
        preview.alpha_composite(nm, (px + 38, py + 126))

    all_pixels = b"".join(pix_chunks)
    out_pack.parent.mkdir(parents=True, exist_ok=True)
    with out_pack.open("wb") as f:
        # Header: magic(4s) ver(I) imgCount(I) rosterCount(I) pixBytes(I)
        f.write(struct.pack("<4sIIII", b"DDS1", 1, len(images), len(ROSTER), len(all_pixels)))
        for w, h, ax, ay, poff in images:
            f.write(struct.pack("<HHhhI", w, h, ax, ay, poff))
        f.write(all_pixels)

    if out_preview is not None:
        out_preview.parent.mkdir(parents=True, exist_ok=True)
        preview.save(out_preview)
        print(f"Wrote {out_preview}")
    print(f"Wrote {out_pack} ({len(images)} images, {len(ROSTER)} fighters, {out_pack.stat().st_size / 1024:.1f} KB)")


def main() -> None:
    ap = argparse.ArgumentParser(description="Pack Double Dragon select screen assets into assets/dd_select.pack.")
    ap.add_argument("--dd-art", type=Path, default=Path(os.environ.get("DD_ART", str(DEFAULT_DD_ART))),
                    help="Extracted Double Dragon art directory (default: work/dd_art or $DD_ART)")
    ap.add_argument("--out-pack", type=Path, default=OUT_PACK, help="Output pack path (default: assets/dd_select.pack)")
    ap.add_argument("--no-preview", action="store_true", help="Skip writing reports/dd_select_pack_preview.png")
    args = ap.parse_args()
    build_select_pack(args.dd_art, args.out_pack, None if args.no_preview else OUT_PREVIEW)


if __name__ == "__main__":
    main()
