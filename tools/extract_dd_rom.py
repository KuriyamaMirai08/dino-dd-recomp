#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Pure-Python Neo Geo Double Dragon (1995, NGH-082, `doubledr.zip`) asset extractor.

Reads ONLY the user's own legally obtained `doubledr.zip` (never ships or embeds any ROM
bytes, graphics, palettes, or audio) and extracts the character animation sheets, shared
effect frames, character select portraits/icons, and select-screen UI sprites needed by
`tools/build_dd_roster.py` and `tools/pack_dd_select.py`.

Usage:
    python tools/extract_dd_rom.py --dd-rom path/to/doubledr.zip --out work/dd_art
"""

from __future__ import annotations

import argparse
import json
import struct
import zipfile
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import numpy as np
from PIL import Image

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_OUT = REPO_ROOT / "work" / "dd_art"

# 14 playable/transform fighter animation banks (0..13) and their default palette slots in 0x01C000
CHARACTERS: List[Tuple[int, str, str, int]] = [
    (0,  "billy",        "Billy",        0x12),
    (1,  "dragon_billy", "Dragon Billy", 0x10),
    (2,  "jimmy",        "Jimmy",        0x13),
    (3,  "dragon_jimmy", "Dragon Jimmy", 0x11),
    (4,  "marian",       "Marian",       0x14),
    (5,  "abobo",        "Abobo",        0x15),
    (6,  "amon",         "Amon",         0x17),
    (7,  "eddie",        "Eddie",        0x1B),
    (8,  "rebecca",      "Rebecca",      0x16),
    (9,  "dulton",       "Dulton",       0x1C),
    (10, "cheng_fu",     "Cheng-Fu",     0x18),
    (11, "burnov",       "Burnov",       0x1D),
    (12, "duke",         "Duke",         0x19),
    (13, "shuko",        "Shuko",        0x1A),
]

# 12 selectable fighters in Neo Geo 6x2 roster order: (roster_idx, character_id, slug)
SELECT_ROSTER: List[Tuple[int, int, str]] = [
    (0,  0,  "billy"),
    (1,  2,  "jimmy"),
    (2,  4,  "marian"),
    (3,  5,  "abobo"),
    (4,  6,  "amon"),
    (5,  7,  "eddie"),
    (6,  8,  "rebecca"),
    (7,  9,  "dulton"),
    (8,  10, "cheng_fu"),
    (9,  11, "burnov"),
    (10, 12, "duke"),
    (11, 13, "shuko"),
]

# Select screen UI metasprite IDs (native palettes from 0x01C000)
UI_METASPRITES: List[Tuple[str, int]] = [
    ("ui_player_select_banner", 918),
    ("ui_cursor_1p",            957),
    ("ui_cursor_1p_alt",        958),
    ("ui_name_billy",           943),
    ("ui_name_jimmy",           944),
    ("ui_name_marian",          945),
    ("ui_name_abobo",           946),
    ("ui_name_amon",            947),
    ("ui_name_eddie",           948),
    ("ui_name_rebecca",         949),
    ("ui_name_dulton",          950),
    ("ui_name_cheng_fu",        951),
    ("ui_name_burnov",          952),
    ("ui_name_duke",            953),
    ("ui_name_shuko",           954),
]

CROM_PAIRS: List[Tuple[str, str]] = [
    ("082-c1.c1", "082-c2.c2"),
    ("082-c3.c3", "082-c4.c4"),
    ("082-c5.c5", "082-c6.c6"),
    ("082-c7.c7", "082-c8.c8"),
]


def swap16(data: bytes) -> bytes:
    arr = np.frombuffer(data, dtype=np.uint8).reshape(-1, 2)
    return arr[:, ::-1].tobytes()


def read_zip_member(zf: zipfile.ZipFile, name: str) -> bytes:
    """Case-insensitive / basename-tolerant lookup inside doubledr.zip."""
    names = zf.namelist()
    low = name.lower()
    for n in names:
        if n.lower() == low or Path(n).name.lower() == low:
            return zf.read(n)
    raise FileNotFoundError(f"Missing required ROM file '{name}' inside {zf.filename}")


def load_program_memory(zf: zipfile.ZipFile) -> bytes:
    p1 = read_zip_member(zf, "082-p1.p1")
    if len(p1) < 0x200000:
        raise ValueError(f"082-p1.p1 too small ({len(p1)} bytes, expected 2097152)")
    mem = bytearray(0x300000)
    mem[0x000000:0x100000] = swap16(p1[0x100000:0x200000])
    mem[0x200000:0x300000] = swap16(p1[0x000000:0x100000])
    if mem[0x200010:0x200018] != b"MSG-D.D.":
        raise ValueError("082-p1.p1 failed header check ('MSG-D.D.' not found at 0x200010)")
    return bytes(mem)


class NeoGeoTiles:
    """On-demand decoder for interleaved Neo Geo C-ROM 16x16 4bpp sprite tiles."""

    def __init__(self, zf: zipfile.ZipFile):
        chunks: List[bytes] = []
        for odd_name, even_name in CROM_PAIRS:
            c_odd = np.frombuffer(read_zip_member(zf, odd_name), dtype=np.uint8)
            c_even = np.frombuffer(read_zip_member(zf, even_name), dtype=np.uint8)
            if len(c_odd) != len(c_even):
                raise ValueError(f"Mismatched C-ROM pair sizes: {odd_name} ({len(c_odd)}) vs {even_name} ({len(c_even)})")
            # Neo Geo C-ROM pairs are 16-bit word-interleaved:
            #   odd C-ROM holds (bp0, bp1), even C-ROM holds (bp2, bp3) for each 8-pixel row!
            o16 = c_odd.reshape(-1, 2)
            e16 = c_even.reshape(-1, 2)
            interleaved = np.empty((len(o16), 4), dtype=np.uint8)
            interleaved[:, 0:2] = o16
            interleaved[:, 2:4] = e16
            chunks.append(interleaved.tobytes())
        self.raw = b"".join(chunks)
        self.num_tiles = len(self.raw) // 128
        self._cache: Dict[int, np.ndarray] = {}

    def decode_tile(self, tile_idx: int) -> np.ndarray:
        """Decode one 16x16 Neo Geo sprite tile to a uint8 (16, 16) palette-index array (0..15)."""
        cached = self._cache.get(tile_idx)
        if cached is not None:
            return cached
        if tile_idx < 0 or tile_idx >= self.num_tiles:
            out = np.zeros((16, 16), dtype=np.uint8)
            self._cache[tile_idx] = out
            return out

        off = tile_idx * 128
        tb = np.frombuffer(self.raw, dtype=np.uint8, count=128, offset=off).reshape(4, 8, 4)
        # Neo Geo 16x16 tile consists of four 8x8 blocks (32 bytes each):
        #   block 0: top-right (x=8..15, y=0..7)
        #   block 1: bottom-right (x=8..15, y=8..15)
        #   block 2: top-left (x=0..7, y=0..7)
        #   block 3: bottom-left (x=0..7, y=8..15)
        # Each row of an 8x8 block is 4 interleaved bytes: [bp0, bp1, bp2, bp3], bit 0 = leftmost pixel!
        shifts = np.arange(8, dtype=np.uint8)  # bit 0..7 -> col 0..7
        bp0 = (tb[:, :, 0:1] >> shifts) & 1
        bp1 = (tb[:, :, 1:2] >> shifts) & 1
        bp2 = (tb[:, :, 2:3] >> shifts) & 1
        bp3 = (tb[:, :, 3:4] >> shifts) & 1
        blocks = bp0 | (bp1 << 1) | (bp2 << 2) | (bp3 << 3)  # (4, 8, 8)

        tile = np.empty((16, 16), dtype=np.uint8)
        tile[0:8, 8:16] = blocks[0]
        tile[8:16, 8:16] = blocks[1]
        tile[0:8, 0:8] = blocks[2]
        tile[8:16, 0:8] = blocks[3]
        self._cache[tile_idx] = tile
        return tile


def decode_palette(mem: bytes, rom_offset: int) -> np.ndarray:
    """Decode one 16-color Neo Geo RGB555+dark palette at 68k `rom_offset` to (16, 4) RGBA uint8."""
    pal = np.zeros((16, 4), dtype=np.uint8)
    for i in range(1, 16):
        w = struct.unpack_from(">H", mem, rom_offset + i * 2)[0]
        dark = (w >> 15) & 1
        r5 = (((w >> 8) & 0xF) << 1) | ((w >> 14) & 1)
        g5 = (((w >> 4) & 0xF) << 1) | ((w >> 13) & 1)
        b5 = ((w & 0xF) << 1) | ((w >> 12) & 1)
        r6 = ((r5 << 1) | (1 - dark)) if r5 else 0
        g6 = ((g5 << 1) | (1 - dark)) if g5 else 0
        b6 = ((b5 << 1) | (1 - dark)) if b5 else 0
        pal[i, 0] = int(round(r6 * 255 / 63))
        pal[i, 1] = int(round(g6 * 255 / 63))
        pal[i, 2] = int(round(b6 * 255 / 63))
        pal[i, 3] = 255
    return pal


def render_metasprite(
    mem: bytes,
    tiles: NeoGeoTiles,
    main_pals: Dict[int, np.ndarray],
    meta_id: int,
    chunk0_pal_override: Optional[np.ndarray] = None,
    all_chunks_pal_override: Optional[np.ndarray] = None,
    crop: bool = True,
) -> Optional[Tuple[Image.Image, int, int]]:
    """Decode and render one metasprite from table 0x200020; returns (cropped RGBA image, anchor_x, anchor_y)."""
    meta_count = struct.unpack_from(">I", mem, 0x200004)[0]
    if meta_id <= 0 or meta_id >= meta_count:
        return None
    ptr = struct.unpack_from(">I", mem, 0x200020 + meta_id * 4)[0]
    if ptr < 0x200000 or ptr >= len(mem) - 4:
        return None

    pos = ptr
    hdr = struct.unpack_from(">H", mem, pos)[0]
    pos += 2
    total_cols = hdr & 0xFF
    if total_cols == 0:
        return None

    placements: List[Tuple[int, int, int, int, int, int]] = []  # (x, y, tile_idx, pal_id, attr, chunk_idx)
    chunk_idx = -1
    cur_x = 0
    cur_y = 0

    for _ in range(total_cols):
        if pos + 2 > len(mem):
            break
        w = struct.unpack_from(">H", mem, pos)[0]
        pos += 2
        sticky = bool(w & 0x40)
        rows = w & 0x3F
        col_tiles = []
        for _ in range(rows):
            if pos + 4 > len(mem):
                break
            t_lo, pal_id, attr = struct.unpack_from(">HBB", mem, pos)
            pos += 4
            col_tiles.append((t_lo, pal_id, attr))
        if not sticky:
            if pos + 4 > len(mem):
                break
            yoff, xoff = struct.unpack_from(">hh", mem, pos)
            pos += 4
            chunk_idx += 1
            cur_x = xoff
            cur_y = yoff
        else:
            cur_x += 16

        for r_idx, (t_lo, pal_id, attr) in enumerate(col_tiles):
            tile_idx = t_lo | ((attr & 0xF0) << 12)
            if tile_idx == 0x00FF and (attr & 0xF0) == 0:
                continue
            ty = cur_y + r_idx * 16
            placements.append((cur_x, ty, tile_idx, pal_id, attr, chunk_idx))

    if not placements:
        return None

    min_x = min(p[0] for p in placements)
    min_y = min(p[1] for p in placements)
    max_x = max(p[0] + 16 for p in placements)
    max_y = max(p[1] + 16 for p in placements)
    canvas = np.zeros((max_y - min_y, max_x - min_x, 4), dtype=np.uint8)

    for px, py, tile_idx, pal_id, attr, c_idx in placements:
        if all_chunks_pal_override is not None:
            pal = all_chunks_pal_override
        elif chunk0_pal_override is not None and c_idx == 0:
            pal = chunk0_pal_override
        else:
            pal = main_pals.get(pal_id)
            if pal is None:
                pal = decode_palette(mem, 0x01C000 + pal_id * 0x20)
                main_pals[pal_id] = pal

        t_px = tiles.decode_tile(tile_idx)
        if attr & 0x01:
            t_px = t_px[:, ::-1]
        if attr & 0x02:
            t_px = t_px[::-1, :]

        mask = t_px != 0
        if not np.any(mask):
            continue
        dx = px - min_x
        dy = py - min_y
        dst = canvas[dy : dy + 16, dx : dx + 16]
        dst[mask] = pal[t_px[mask]]

    if not crop:
        return Image.fromarray(canvas, "RGBA"), -min_x, -min_y

    ys, xs = np.where(canvas[:, :, 3] > 0)
    if len(ys) == 0:
        return None
    x0, x1 = int(xs.min()), int(xs.max()) + 1
    y0, y1 = int(ys.min()), int(ys.max()) + 1
    cropped = Image.fromarray(canvas[y0:y1, x0:x1], "RGBA")
    anchor_x = -min_x - x0
    anchor_y = -min_y - y0
    return cropped, anchor_x, anchor_y


def decode_hitboxes(mem: bytes, hitbox_id: int) -> List[dict]:
    """Decode hitbox records from 68k table 0x2E0000 for one animation frame."""
    if hitbox_id == 0:
        return []
    off_ptr = 0x2E0002 + hitbox_id * 2
    if off_ptr + 2 > len(mem):
        return []
    word_off = struct.unpack_from(">H", mem, off_ptr)[0]
    addr = 0x2E0002 + word_off * 2
    out: List[dict] = []
    for _ in range(16):
        if addr + 10 > len(mem):
            break
        rem, flags, cx, cy, hw, hh = struct.unpack_from(">BBhhhh", mem, addr)
        addr += 10
        if hw != 0 or hh != 0:
            if flags & 0x80:
                kind = "attack_hitbox"
            elif flags & 0x40:
                kind = "hurtbox"
            elif flags & 0x20:
                kind = "special_box"
            else:
                kind = "other_box"
            out.append({
                "kind": kind,
                "flags_hex": f"0x{flags:02X}",
                "cx": cx,
                "cy": cy,
                "hw": hw,
                "hh": hh,
            })
        if rem == 0:
            break
    return out


def extract_anim_bank(
    mem: bytes,
    tiles: NeoGeoTiles,
    main_pals: Dict[int, np.ndarray],
    bank_id: int,
    out_dir: Path,
    slug: str,
    chunk0_pal: Optional[np.ndarray],
    include_hitboxes: bool,
) -> Tuple[int, int]:
    """Extract all animations and unique metasprite frames from animation bank `bank_id` (0..14)."""
    bank_word_off = struct.unpack_from(">H", mem, 0x2C0000 + bank_id * 2)[0]
    bank_addr = 0x2C0000 + bank_word_off * 2
    first_off = struct.unpack_from(">H", mem, bank_addr + 2)[0]
    num_actions = first_off // 2

    frames_dir = out_dir / "frames"
    frames_dir.mkdir(parents=True, exist_ok=True)

    animations: List[dict] = []
    frames_meta: Dict[str, dict] = {}

    for aid in range(num_actions):
        rel = struct.unpack_from(">H", mem, bank_addr + 2 + aid * 2)[0]
        act_addr = bank_addr + 2 + rel
        if act_addr + 8 > len(mem):
            continue
        move_type, flags = struct.unpack_from(">BB", mem, act_addr)
        loop = bool(flags & 0x01)
        pos = act_addr + 8
        act_frames: List[dict] = []
        for fidx in range(64):
            if pos + 8 > len(mem):
                break
            rem, st_flags, meta_id, dur_m1, sfx_id, hb_id = struct.unpack_from(">BBHBBH", mem, pos)
            pos += 8
            frame_file = ""
            if meta_id != 0:
                mid_key = str(meta_id)
                if mid_key not in frames_meta:
                    rendered = render_metasprite(mem, tiles, main_pals, meta_id, chunk0_pal_override=chunk0_pal)
                    if rendered is not None:
                        im, ax, ay = rendered
                        rel_file = f"frames/meta_{meta_id:04d}.png"
                        im.save(out_dir / rel_file)
                        frames_meta[mid_key] = {
                            "meta_id": meta_id,
                            "width": im.width,
                            "height": im.height,
                            "anchor_x": ax,
                            "anchor_y": ay,
                            "file": rel_file,
                        }
                if mid_key in frames_meta:
                    frame_file = frames_meta[mid_key]["file"]

            fr_entry: dict = {
                "frame_index": fidx,
                "remaining_after": rem,
                "meta_id": meta_id,
                "duration_ticks": dur_m1 + 1,
                "sfx_id": sfx_id,
                "hitbox_id": hb_id,
                "frame_file": frame_file,
            }
            if include_hitboxes:
                fr_entry["hitboxes"] = decode_hitboxes(mem, hb_id)
            act_frames.append(fr_entry)
            if rem == 0:
                break

        animations.append({
            "action_id": aid,
            "move_type": move_type,
            "flags_hex": f"0x{flags:02X}",
            "loop": loop,
            "frame_count": len(act_frames),
            "frames": act_frames,
        })

    anim_doc = {
        "bank_id": bank_id,
        "slug": slug,
        "animations": animations,
        "frames": frames_meta,
    }
    (out_dir / "animation.json").write_text(json.dumps(anim_doc, indent=2), encoding="utf-8")
    return len(animations), len(frames_meta)


def extract_all(dd_rom: Path, out_dir: Path) -> None:
    if not dd_rom.exists():
        raise FileNotFoundError(f"Double Dragon Neo Geo ROM zip not found: {dd_rom}")

    print(f"[extract_dd_rom] Reading {dd_rom} -> {out_dir}")
    with zipfile.ZipFile(dd_rom, "r") as zf:
        mem = load_program_memory(zf)
        tiles = NeoGeoTiles(zf)

    main_pals: Dict[int, np.ndarray] = {}

    # 1. Extract all 14 character forms (banks 0..13)
    total_char_frames = 0
    for cid, slug, _disp, pal_slot in CHARACTERS:
        pal = decode_palette(mem, 0x01C000 + pal_slot * 0x20)
        n_anims, n_frames = extract_anim_bank(
            mem, tiles, main_pals, cid, out_dir / "characters" / slug, slug, chunk0_pal=pal, include_hitboxes=True
        )
        total_char_frames += n_frames
        print(f"  [char {cid:2d}] {slug:14s}: {n_anims:3d} anims, {n_frames:3d} unique frames")

    # 2. Extract shared effects bank (bank 14)
    n_eff_anims, n_eff_frames = extract_anim_bank(
        mem, tiles, main_pals, 14, out_dir / "effects_ui" / "effects_shared", "effects_shared", chunk0_pal=None, include_hitboxes=False
    )
    print(f"  [eff  14] effects_shared: {n_eff_anims:3d} anims, {n_eff_frames:3d} unique frames")

    # 3. Extract select-screen UI sprites (banner, cursors, 12 fighter nameplates)
    ui_dir = out_dir / "effects_ui" / "logos_ui"
    ui_dir.mkdir(parents=True, exist_ok=True)
    for label, meta_id in UI_METASPRITES:
        rendered = render_metasprite(mem, tiles, main_pals, meta_id)
        if rendered is None:
            raise RuntimeError(f"Failed to render UI metasprite {label} (meta_id={meta_id})")
        rendered[0].save(ui_dir / f"{label}.png")
    print(f"  [ui     ] logos_ui      : {len(UI_METASPRITES)} UI sprites")

    # 4. Extract select portraits (919..930) & select icons (931..942), variants A and C
    p_dir = out_dir / "portraits" / "select_portraits"
    i_dir = out_dir / "portraits" / "select_icons"
    p_dir.mkdir(parents=True, exist_ok=True)
    i_dir.mkdir(parents=True, exist_ok=True)
    for roster_idx, cid, slug in SELECT_ROSTER:
        pal_slot = mem[0x00FFFE + cid]
        for variant_name, v_idx in (("A", 0), ("C", 2)):
            pal_off = 0x010BD0 + pal_slot * 0x20 + v_idx * 0x180
            pal = decode_palette(mem, pal_off)
            if variant_name == "A":
                bust = render_metasprite(mem, tiles, main_pals, 919 + roster_idx, all_chunks_pal_override=pal, crop=False)
                if bust is None:
                    raise RuntimeError(f"Failed to render select portrait for {slug}")
                bust[0].save(p_dir / f"{slug}_select_A.png")
            icon = render_metasprite(mem, tiles, main_pals, 931 + roster_idx, all_chunks_pal_override=pal, crop=False)
            if icon is None:
                raise RuntimeError(f"Failed to render select icon {variant_name} for {slug}")
            icon[0].save(i_dir / f"{slug}_icon_{variant_name}.png")
    print(f"  [port   ] portraits     : 12 select portraits + 24 select icons (A/C)")
    print(f"[extract_dd_rom] Done ({total_char_frames} character frames + {n_eff_frames} effect frames).")


def main() -> None:
    ap = argparse.ArgumentParser(description="Extract Neo Geo Double Dragon (doubledr.zip) art into work/dd_art.")
    ap.add_argument("--dd-rom", type=Path, required=True, help="Path to your legally obtained doubledr.zip")
    ap.add_argument("--out", type=Path, default=DEFAULT_OUT, help="Output directory (default: work/dd_art)")
    args = ap.parse_args()
    extract_all(args.dd_rom, args.out)


if __name__ == "__main__":
    main()
