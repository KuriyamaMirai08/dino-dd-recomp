#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""One-command builder for Double Dragon (Neo Geo 1995) 12-fighter roster in cps2recomp (dino).

Reads:
  - fighters/<id>.json (declarative per-fighter move & voice configs)
  - User's own legally obtained Neo Geo `doubledr.zip` (via `--dd-rom`, `$DD_ROM`, or `rom/doubledr.zip`)
  - Extracted art cache in `work/dd_art` (auto-extracted from `--dd-rom` via `tools/extract_dd_rom.py` if missing)

Generates locally (ignored by git):
  - assets/fighters/<id>.pack        (DDF2 binary: 76 canonical anim slots, 0.80x 32-bit RGBA)
  - assets/fighters/<id>_voice.pack  (JVX1 binary: 19 canonical 18518Hz PCM voice clips)
  - assets/dd_select.pack            (DDS1 select screen pack matching all 12 fighters)
  - games/dino/src/dd_roster_generated.h (auto-generated C++ FighterDef kRoster[12])
  - reports/roster_build_overview.png (visual sanity-check contact sheet across built fighters)
"""

from __future__ import annotations

import argparse
import json
import math
import os
import struct
import sys
import zipfile
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import numpy as np
from PIL import Image, ImageDraw

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_DD_ART = REPO_ROOT / "work" / "dd_art"
DEFAULT_DD_ZIP = REPO_ROOT / "rom" / "doubledr.zip"
DD_ROOT = DEFAULT_DD_ART
DD_ZIP = DEFAULT_DD_ZIP
FIGHTERS_DIR = REPO_ROOT / "fighters"
OUT_FIGHTERS_DIR = REPO_ROOT / "assets" / "fighters"
OUT_HEADER = REPO_ROOT / "games" / "dino" / "src" / "dd_roster_generated.h"
OUT_SELECT_PACK = REPO_ROOT / "assets" / "dd_select.pack"
OUT_OVERVIEW = REPO_ROOT / "reports" / "roster_build_overview.png"

SCALE = 0.80  # Preserves authentic Neo Geo height proportions (Marian 85px .. Abobo 122px) on 384x224!

# Canonical 12-fighter roster grid order (6x2 matching Neo Geo portraits_overview.png)
ROSTER_META = [
    ("billy",    "BILLY",    "BILLY",   "D-BILLY", "SOUSETSUKEN / DRAGON", True),
    ("jimmy",    "JIMMY",    "JIMMY",   "DRAGON",  "SOUSETSUKEN / DRAGON", True),
    ("marian",   "MARIAN",   "MARIAN",  "",        "STREET FIGHTER",       False),
    ("abobo",    "ABOBO",    "ABOBO",   "",        "POWERHOUSE",           False),
    ("amon",     "AMON",     "AMON",    "",        "NINJUTSU",             False),
    ("eddie",    "EDDIE",    "EDDIE",   "",        "KICKBOXING",           False),
    ("rebecca",  "REBECCA",  "REBECCA", "",        "TONFA ARTS",           False),
    ("dulton",   "DULTON",   "DULTON",  "",        "STREET BRAWLER",       False),
    ("cheng_fu", "CHENG-FU", "CHENGFU", "",        "DRUNKEN FIST",         False),
    ("burnov",   "BURNOV",   "BURNOV",  "",        "PRO WRESTLING",        False),
    ("duke",     "DUKE",     "DUKE",    "",        "BLACK SHADOW",         False),
    ("shuko",    "SHUKO",    "SHUKO",   "",        "FINAL BOSS",           False),
]

# Fixed 19 base slots (0..18): locomotion, hurt, and authentic Neo Geo Double Dragon A/B/C/D normals!
# Authentic Neo Geo 1995 action table:
#   Button A (J - Weak):   Close=A15, Far=A16, Air=A31
#   Button B (K - Medium): Close=A17 (slot 63), Far=A18 (slot 9), Air=A32
#   Button C (L - Strong): Close=A19, Far=A20, Air=A33
#   Button D (I - Heavy):  Close=A21 (multi-hit!), Far=A22, Sweep=A26, Air=A34
BASE_CORE_SPEC = [
    (0,  "IDLE",      0,  True),
    (1,  "WALK",      1,  True),
    (2,  "JUMP",      5,  False),
    (3,  "PAIN",      52, False),
    (4,  "FALL",      68, False),
    (5,  "RISE",      75, False),
    (6,  "DEATH",     73, False),
    (7,  "LP_FAR",    16, False),
    (8,  "LP_CLOSE",  15, False),
    (9,  "LK_FAR",    18, False),
    (10, "HP_FAR",    20, False),
    (11, "HP_CLOSE",  19, False),
    (12, "HK_FAR",    22, False),
    (13, "HK_CLOSE",  21, False),
    (14, "LOW_SWEEP", 26, False),
    (15, "AIR_LP",    31, False),
    (16, "AIR_LK",    32, False),
    (17, "AIR_HP",    33, False),
    (18, "AIR_HK",    34, False),
]

# Fixed 16 Dragon form core slots (36..51) - matched to authentic Neo Geo A/B/C/D normals!
DRAGON_CORE_SPEC = [
    (36, "D_IDLE",     0,  True),
    (37, "D_WALK",     1,  True),
    (38, "D_JUMP",     5,  False),
    (39, "D_PAIN",     52, False),
    (40, "D_FALL",     68, False),
    (41, "D_RISE",     75, False),
    (42, "D_DEATH",    73, False),
    (43, "D_LP",       16, False),
    (44, "D_LK",       18, False),
    (45, "D_HP",       20, False),
    (46, "D_HK",       22, False),
    (47, "D_HK_CLOSE", 21, False),
    (48, "D_AIR_LP",   31, False),
    (49, "D_AIR_LK",   32, False),
    (50, "D_AIR_HP",   33, False),
    (51, "D_AIR_HK",   34, False),
]

# 16 normal combat defaults: LpFar(0), LpClose(1), LkFar(2), LkClose(3), HpFar(4), HpClose(5),
# HkFar(6), HkClose(7), LowSweep(8), AirLp(9), AirLk(10), AirHp(11), AirHk(12),
# CrouchLp(13), CrouchLk(14), CrouchHp(15)
NORMAL_DEFAULTS = [
    # (dmg, stun, reaction, enemyHs, selfHs, sfxId, isLow, isAir)
    # Low poise stun on A/B/C (3/4/5) keeps enemies standing through full A->A->B->C->D chains before D/Special launches!
    (8,  3,  0x00, 5,  2, 0x39, False, False), # 0: LP_FAR    (A16 - Weak Far)
    (9,  3,  0x00, 5,  2, 0x39, False, False), # 1: LP_CLOSE  (A15 - Weak Close)
    (11, 4,  0x00, 6,  2, 0x3A, False, False), # 2: LK_FAR    (A18 - Medium Far)
    (12, 4,  0x00, 6,  2, 0x3A, False, False), # 3: LK_CLOSE  (A17 - Medium Close)
    (16, 5,  0x02, 7,  3, 0x3A, False, False), # 4: HP_FAR    (A20 - Strong Far)
    (17, 5,  0x02, 7,  3, 0x3A, False, False), # 5: HP_CLOSE  (A19 - Strong Close)
    (20, 18, 0x04, 8,  3, 0x3B, False, False), # 6: HK_FAR    (A22 - Heavy Far)
    (22, 22, 0x06, 9,  3, 0x3B, False, False), # 7: HK_CLOSE  (A21 - Heavy Close / Multi-hit)
    (16, 24, 0x04, 8,  3, 0x3B, True,  False), # 8: LOW_SWEEP (A26 - Crouch D Sweep)
    (10, 4,  0x00, 5,  2, 0x39, False, True),  # 9: AIR_LP    (A31 - Air Weak)
    (13, 5,  0x02, 6,  2, 0x3A, False, True),  # 10: AIR_LK   (A32 - Air Medium)
    (16, 6,  0x02, 7,  3, 0x3A, False, True),  # 11: AIR_HP   (A33 - Air Strong)
    (19, 20, 0x04, 8,  3, 0x3B, False, True),  # 12: AIR_HK   (A34 - Air Heavy)
    (8,  3,  0x00, 5,  2, 0x39, True,  False), # 13: CROUCH_LP(A23 - Crouch Weak)
    (11, 4,  0x00, 6,  2, 0x3A, True,  False), # 14: CROUCH_LK(A24 - Crouch Medium)
    (17, 6,  0x04, 8,  3, 0x3B, False, False), # 15: CROUCH_HP(A25 - Crouch Anti-Air Uppercut)
]

TEMPLATE_ENUM = {
    "PROJECTILE":  "kTmplProjectile",
    "DASH_RUSH":   "kTmplDashRush",
    "DP_RISING":   "kTmplRisingUpper",
    "SPIN_AIR":    "kTmplSpinKick",
    "GROUND_SLAM": "kTmplGroundSlam",
    "TRANSFORM":   "kTmplTransform",
    "CMD_GRAB":    "kTmplCommandGrab",
    "TELEPORT":    "kTmplTeleportStrike",
}

MOTION_ENUM = {
    "NONE":     "kMotNone",
    "236+P":    "kMot236P",
    "214+P":    "kMot214P",
    "623+P":    "kMot623P",
    "236+K":    "kMot236K",
    "214+K":    "kMot214K",
    "623+K":    "kMot623K",
    "63214+P":  "kMot63214P",
    "22+P":     "kMot22P",
    "236+PP":   "kMot236PP",
    "214+PP":   "kMot214PP",
    "236+KK":   "kMot236KK",
    "214+KK":   "kMot214KK",
    "623+KK":   "kMot623KK",
    "ABCD":     "kMotABCD",
    "623+PP":   "kMot623PP",
}

# YM2610 ADPCM-A decoder
STEP_SIZE = [
    16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
    73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552,
]
STEP_ADJ = [-1, -1, -1, -1, 2, 5, 7, 9]
JEDI_TABLE = [[0] * 16 for _ in range(49)]
for _s in range(49):
    for _n in range(16):
        _v = (2 * (_n & 7) + 1) * STEP_SIZE[_s] // 8
        JEDI_TABLE[_s][_n] = -_v if (_n & 8) else _v


def decode_adpcma(data: bytes) -> List[int]:
    acc = 0
    step = 0
    out: List[int] = []
    for b in data:
        for nib in ((b >> 4) & 0xF, b & 0xF):
            acc += JEDI_TABLE[step][nib]
            acc = max(-2048, min(2047, acc))
            step = max(0, min(48, step + STEP_ADJ[nib & 7]))
            out.append(acc * 16)
    end = len(out)
    while end > 256 and abs(out[end - 1]) < 240:
        end -= 1
    return out[: min(len(out), end + 180)]


def scale_sprite(im: Image.Image, ax: int, ay: int, scale: float = SCALE) -> Tuple[Image.Image, int, int]:
    nw = max(1, int(round(im.width * scale)))
    nh = max(1, int(round(im.height * scale)))
    nax = int(round(ax * scale))
    nay = int(round(ay * scale))
    return im.resize((nw, nh), Image.Resampling.NEAREST), nax, nay


def load_action_frames(
    char_dir: Path,
    anim_data: dict,
    action_id: int,
    flip_right: bool = True,
    scale: float = SCALE,
    frame_slice: Optional[List[int]] = None,
) -> List[Tuple[Image.Image, int, int, int]]:
    frames_meta = anim_data["frames"]
    by_id = {a["action_id"]: a for a in anim_data["animations"]}
    if action_id not in by_id:
        return []
    raw_frames = by_id[action_id]["frames"]
    if frame_slice and len(frame_slice) == 2:
        raw_frames = raw_frames[frame_slice[0] : frame_slice[1]]
    out = []
    for fr in raw_frames:
        if not fr.get("frame_file") or int(fr.get("meta_id", 0)) == 0:
            continue
        mid = str(fr["meta_id"])
        if mid not in frames_meta:
            continue
        meta = frames_meta[mid]
        im = Image.open(char_dir / fr["frame_file"]).convert("RGBA")
        if im.getbbox() is None:
            continue
        ax = int(meta["anchor_x"])
        ay = int(meta["anchor_y"])
        if flip_right:
            im = im.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
            ax = im.width - ax
        im_s, nax, nay = scale_sprite(im, ax, ay, scale)
        dur = max(1, int(fr["duration_ticks"]))
        out.append((im_s, nax, nay, dur))
    return out


def load_raw_frame(char_dir: Path, anim_data: dict, action_id: int, frame_idx: int) -> Tuple[Image.Image, int, int]:
    by_id = {a["action_id"]: a for a in anim_data["animations"]}
    frames = [f for f in by_id[action_id]["frames"] if f.get("frame_file") and int(f.get("meta_id", 0)) != 0]
    fr = frames[min(frame_idx, len(frames) - 1)]
    meta = anim_data["frames"][str(fr["meta_id"])]
    im = Image.open(char_dir / fr["frame_file"]).convert("RGBA").transpose(Image.Transpose.FLIP_LEFT_RIGHT)
    ax = im.width - int(meta["anchor_x"])
    ay = int(meta["anchor_y"])
    return im, ax, ay


def head_center_x(arr: np.ndarray, ax: int) -> float:
    ys, xs = np.where(arr[:, :, 3] > 0)
    if len(ys) == 0:
        return 0.0
    top_cut = int(ys.min()) + max(1, (int(ys.max()) - int(ys.min())) // 5)
    return float(xs[ys <= top_cut].mean()) - ax


# --- Authentic Lee Brothers (Jimmy / Billy / Dragon forms) 6-frame Sprint Builder ---
def strip_dragon_aura(arr: np.ndarray) -> np.ndarray:
    out = arr.copy()
    a = out[:, :, 3] > 0
    r, g, b = out[:, :, 0].astype(int), out[:, :, 1].astype(int), out[:, :, 2].astype(int)
    yellow = a & (r > 215) & (g > 195) & (b < 95)
    for _ in range(3):
        trans = out[:, :, 3] == 0
        pad = np.pad(trans, 1, constant_values=True)
        near_t = pad[:-2, 1:-1] | pad[2:, 1:-1] | pad[1:-1, :-2] | pad[1:-1, 2:]
        peel = yellow & near_t
        if not peel.any():
            break
        out[peel] = 0
        yellow = yellow & (~peel)
    return out


def add_dragon_aura(arr: np.ndarray) -> np.ndarray:
    h, w, _ = arr.shape
    out = np.zeros((h + 4, w + 4, 4), dtype=np.uint8)
    out[2 : 2 + h, 2 : 2 + w] = arr
    solid = out[:, :, 3] > 0
    p = np.pad(solid, 1, constant_values=False)
    ring1 = (~solid) & (p[:-2, 1:-1] | p[2:, 1:-1] | p[1:-1, :-2] | p[1:-1, 2:])
    out[ring1] = (255, 244, 48, 255)
    solid2 = out[:, :, 3] > 0
    p2 = np.pad(solid2, 1, constant_values=False)
    ring2 = (~solid2) & (p2[:-2, 1:-1] | p2[1:-1, 2:] | p2[2:, 1:-1])
    ys, xs = np.where(ring2)
    for y, x in zip(ys, xs):
        if ((x * 7 + y * 13) % 3) != 0:
            out[y, x] = (248, 224, 32, 255)
    return out


def draw_unified_trouser_leg(canvas, p_hip, p_knee, p_ank, r_thigh, r_calf, pal_hi, pal_mid, pal_dark, pal_out, trim_col=None):
    ch, cw = canvas.shape[:2]
    mask = np.zeros((ch, cw), dtype=bool)
    shade = np.full((ch, cw), -9.0, dtype=np.float32)

    def paint_seg(p0, p1, r0, r_mid, r1, is_thigh: bool):
        x0, y0 = p0
        x1, y1 = p1
        dx, dy = x1 - x0, y1 - y0
        seg_len = max(1e-3, math.hypot(dx, dy))
        nx, ny = -dy / seg_len, dx / seg_len
        if nx < 0:
            nx, ny = -nx, -ny
        maxr = max(r0, r_mid, r1)
        minx = max(1, int(math.floor(min(x0, x1) - maxr - 2)))
        maxx = min(cw - 2, int(math.ceil(max(x0, x1) + maxr + 2)))
        miny = max(1, int(math.floor(min(y0, y1) - maxr - 2)))
        maxy = min(ch - 2, int(math.ceil(max(y0, y1) + maxr + 2)))
        for y in range(miny, maxy + 1):
            for x in range(minx, maxx + 1):
                t = ((x - x0) * dx + (y - y0) * dy) / (seg_len * seg_len)
                tc = max(0.0, min(1.0, t))
                cx, cy = x0 + tc * dx, y0 + tc * dy
                omt = 1.0 - tc
                rad = omt * omt * r0 + 2.0 * omt * tc * r_mid + tc * tc * r1 + 0.55 * math.sin(tc * math.pi * 3.0)
                if math.hypot(x - cx, y - cy) <= rad:
                    mask[y, x] = True
                    side = ((x - cx) * nx + (y - cy) * ny) / max(1.0, rad)
                    fold = 0.22 * math.sin((tc * 2.1 - side * 0.65) * math.pi)
                    if is_thigh and 0.78 <= tc <= 0.98 and side < -0.15:
                        fold -= 0.42
                    s_val = side + fold
                    if s_val > shade[y, x]:
                        shade[y, x] = s_val

    paint_seg(p_hip, p_knee, *r_thigh, is_thigh=True)
    paint_seg(p_knee, p_ank, *r_calf, is_thigh=False)
    p = np.pad(mask, 1, constant_values=False)
    outline = (~mask) & (p[:-2, 1:-1] | p[2:, 1:-1] | p[1:-1, :-2] | p[1:-1, 2:])
    canvas[outline] = pal_out
    ys, xs = np.where(mask)
    for y, x in zip(ys, xs):
        s = shade[y, x]
        canvas[y, x] = pal_hi if s > 0.30 else (pal_mid if s > -0.22 else pal_dark)
    if trim_col is not None:
        x0, y0 = p_hip[0] + 1, p_hip[1] + 2
        x1, y1 = p_knee[0] + 2, p_knee[1]
        steps = max(4, int(math.hypot(x1 - x0, y1 - y0)))
        for k in range(steps + 1):
            u = k / steps
            tx, ty = int(round(x0 + (x1 - x0) * u)), int(round(y0 + (y1 - y0) * u))
            for ox in (0, 1):
                if 0 <= tx + ox < cw and 0 <= ty < ch and mask[ty, tx + ox]:
                    canvas[ty, tx + ox] = trim_col


def stamp_boot_patch(canvas, patch, pax, pay, dst_x, dst_y, angle_deg=0.0, darken=1.0):
    im = Image.fromarray(patch, "RGBA")
    if abs(angle_deg) > 1.0:
        cx, cy = im.width / 2.0, im.height / 2.0
        dx, dy = pax - cx, pay - cy
        rot = im.rotate(-angle_deg, resample=Image.Resampling.NEAREST, expand=True)
        rad = math.radians(angle_deg)
        pax = int(round(rot.width / 2.0 + dx * math.cos(rad) - dy * math.sin(rad)))
        pay = int(round(rot.height / 2.0 + dx * math.sin(rad) + dy * math.cos(rad)))
        arr = np.array(rot)
    else:
        arr = patch.copy()
    if darken < 0.99:
        m = arr[:, :, 3] > 0
        for c in range(3):
            arr[m, c] = np.clip(arr[m, c].astype(np.float32) * darken, 0, 255).astype(np.uint8)
    ox, oy = int(round(dst_x)) - pax, int(round(dst_y)) - pay
    h, w, _ = arr.shape
    ch, cw, _ = canvas.shape
    for y in range(h):
        cy = oy + y
        if 0 <= cy < ch:
            for x in range(w):
                if arr[y, x, 3] > 0:
                    cx = ox + x
                    if 0 <= cx < cw:
                        canvas[cy, cx] = arr[y, x]


def build_lee_sprint_cycle(char_dir: Path, anim_data: dict, style: str):
    """Build pixel-art 6-frame Sprint for jimmy, dragon_jimmy, billy, or dragon_billy."""
    is_dragon = style.startswith("dragon_")
    is_billy = "billy" in style
    d0_im, d0_ax, d0_ay = load_raw_frame(char_dir, anim_data, 2, 0)
    d1_im, d1_ax, d1_ay = load_raw_frame(char_dir, anim_data, 2, 1)
    d0_arr, d1_arr = np.array(d0_im), np.array(d1_im)

    if is_dragon:
        d0_clean, d1_clean = strip_dragon_aura(d0_arr), strip_dragon_aura(d1_arr)
        belt_y = 48
        boot_plant = (d0_clean[83:115, 2:28].copy(), 17, 6)
        boot_lift = (d0_clean[80:105, 29:50].copy(), 10, 5)
        if is_billy:
            near_pal = ((101, 134, 255, 255), (53, 93, 215, 255), (36, 53, 150, 255), (20, 20, 24, 255))
            far_pal = ((76, 102, 204, 255), (42, 70, 168, 255), (26, 38, 112, 255), (20, 20, 24, 255))
        else:
            near_pal = ((248, 76, 56, 255), (214, 34, 28, 255), (138, 16, 20, 255), (24, 14, 14, 255))
            far_pal = ((204, 52, 40, 255), (164, 22, 22, 255), (100, 12, 16, 255), (24, 14, 14, 255))
        trim_col = (248, 218, 56, 255)
    else:
        d0_clean, d1_clean = d0_arr.copy(), d1_arr.copy()
        belt_y = 46
        boot_plant = (d0_clean[88:113, 0:17].copy(), 9, 4)
        boot_lift = (d0_clean[82:103, 31:50].copy(), 8, 5)
        if is_billy:
            near_pal = ((101, 134, 239, 255), (77, 101, 190, 255), (54, 58, 134, 255), (24, 18, 22, 255))
            far_pal = ((76, 102, 190, 255), (58, 76, 150, 255), (40, 44, 104, 255), (24, 18, 22, 255))
        else:
            near_pal = ((248, 168, 56, 255), (222, 118, 28, 255), (156, 68, 16, 255), (24, 16, 14, 255))
            far_pal = ((202, 130, 42, 255), (172, 86, 20, 255), (116, 48, 12, 255), (24, 16, 14, 255))
        trim_col = None

    d0_hcx = head_center_x(d0_clean, d0_ax)
    d1_hcx = head_center_x(d1_clean, d1_ax)
    target_hcx = d0_hcx + 1.5
    cw, ch, u_ax, u_ay = 160, 156, 74, 136

    def place_orig(src_arr, s_ax, s_ay, hcx_now, target_x, lift_y):
        c = np.zeros((ch, cw, 4), dtype=np.uint8)
        ox = u_ax - s_ax + int(round(target_x - hcx_now))
        oy = u_ay - s_ay - lift_y
        sh, sw, _ = src_arr.shape
        for y in range(sh):
            cy = oy + y
            if 0 <= cy < ch:
                for x in range(sw):
                    if src_arr[y, x, 3] > 0:
                        cx = ox + x
                        if 0 <= cx < cw:
                            c[cy, cx] = src_arr[y, x]
        return c

    def paste_torso(canvas, src_arr, s_ax, s_ay, hcx_now, target_x, lift_y):
        ox = u_ax - s_ax + int(round(target_x - hcx_now))
        oy = u_ay - s_ay - lift_y
        sh, sw, _ = src_arr.shape
        extra_h = 14 if is_dragon else 9
        for y in range(min(sh, belt_y + extra_h)):
            cy = oy + y
            if 0 <= cy < ch:
                for x in range(sw):
                    if src_arr[y, x, 3] == 0:
                        continue
                    if y > belt_y + 3:
                        hip_cx = u_ax + int(round(target_x)) - (7 if not is_dragon else 9)
                        max_half = (15 if is_dragon else 13) - int((y - (belt_y + 3)) * 0.9)
                        if abs((ox + x) - hip_cx) > max(4, max_half):
                            continue
                    cx = ox + x
                    if 0 <= cx < cw:
                        canvas[cy, cx] = src_arr[y, x]

    def build_posed(torso_src, t_ax, t_ay, t_hcx, target_x, lift_y, back_leg, front_leg, swap_depth=False, compact=False):
        c = np.zeros((ch, cw, 4), dtype=np.uint8)
        hx = u_ax + int(round(target_x)) - (7 if not is_dragon else 9)
        hy = u_ay - (t_ay - belt_y) - lift_y + 4
        r_th = ((8.8, 9.6, 8.0) if compact else (9.6, 10.6, 8.4)) if is_dragon else ((8.2, 9.0, 7.4) if compact else (9.0, 9.8, 7.8))
        r_cf = ((8.2, 8.8, 5.2) if compact else (8.6, 9.2, 5.2)) if is_dragon else ((7.4, 7.8, 5.0) if compact else (7.8, 8.2, 5.0))

        def draw_leg(spec, pal, is_dark):
            hdx, kdx, kdy, adx, ady, bkind, brot = spec
            draw_unified_trouser_leg(c, (hx + hdx, hy), (hx + kdx, hy + kdy), (hx + adx, hy + ady),
                                     r_th, r_cf, *pal, trim_col=(trim_col if (is_dragon and not is_dark) else None))
            bp, bax, bay = boot_plant if bkind == "plant" else boot_lift
            stamp_boot_patch(c, bp, bax, bay, hx + adx, hy + ady, angle_deg=brot, darken=0.80 if is_dark else 1.0)

        if not swap_depth:
            draw_leg(back_leg, far_pal, True)
            draw_leg(front_leg, near_pal, False)
        else:
            draw_leg(front_leg, far_pal, True)
            draw_leg(back_leg, near_pal, False)
        paste_torso(c, torso_src, t_ax, t_ay, t_hcx, target_x, lift_y)
        return c

    plant_ady = 44 if is_dragon else 50
    back_push_ady = 39 if is_dragon else 43
    bound_back_ady = 39 if is_dragon else 43

    c0 = place_orig(d0_clean, d0_ax, d0_ay, d0_hcx, target_hcx, lift_y=0)
    c1 = place_orig(d1_clean, d1_ax, d1_ay, d1_hcx, target_hcx + 2.0, lift_y=4)
    c2 = build_posed(d0_clean, d0_ax, d0_ay, d0_hcx, target_hcx, lift_y=-2,
                     back_leg=(-2, 7, 21, -10, 36, "lift", 14),
                     front_leg=(3, 13, 24, 5, plant_ady, "lift", -20), swap_depth=False, compact=True)
    c3 = build_posed(d1_clean, d1_ax, d1_ay, d1_hcx, target_hcx, lift_y=0,
                     back_leg=(-4, -13, 23, -24, back_push_ady, "plant", 0),
                     front_leg=(5, 22, 18, 12, 34, "lift", 4), swap_depth=True, compact=False)
    c4 = build_posed(d1_clean, d1_ax, d1_ay, d1_hcx, target_hcx + 2.0, lift_y=4,
                     back_leg=(-4, -18, 22, -32, bound_back_ady, "plant", 10),
                     front_leg=(6, 28, 13, 17, 29, "lift", 10), swap_depth=True, compact=False)
    c5 = build_posed(d0_clean, d0_ax, d0_ay, d0_hcx, target_hcx, lift_y=-2,
                     back_leg=(-2, 10, 20, -7, 35, "lift", 14),
                     front_leg=(2, 11, 24, 4, plant_ady, "lift", -20), swap_depth=True, compact=True)

    scaled = []
    for c in (c0, c1, c2, c3, c4, c5):
        c_fin = add_dragon_aura(c) if is_dragon else c
        ys, xs = np.where(c_fin[:, :, 3] > 0)
        x0, x1, y0, y1 = int(xs.min()), int(xs.max()) + 1, int(ys.min()), int(ys.max()) + 1
        pad_shift = 2 if is_dragon else 0
        im = Image.fromarray(c_fin[y0:y1, x0:x1], "RGBA")
        im_s, nax, nay = scale_sprite(im, (u_ax + pad_shift) - x0, (u_ay + pad_shift) - y0, SCALE)
        scaled.append((im_s, nax, nay, 4))
    return scaled


def shear_forward_sprite(im: Image.Image, ax: int, ay: int, shear: float, lift_y: int) -> Tuple[Image.Image, int, int]:
    """Nearest-neighbor forward sprint lean around foot anchor (ax, ay) + vertical bounce lift_y."""
    w, h = im.size
    extra = int(math.ceil(abs(shear) * h)) + 6
    nw = w + extra * 2
    nh = h + 10
    arr = np.array(im.convert("RGBA"), dtype=np.uint8)
    out = np.zeros((nh, nw, 4), dtype=np.uint8)
    new_ax = ax + extra
    new_ay = ay + 6 + lift_y  # positive lift_y raises sprite higher above foot baseline!
    for y in range(h):
        # Lean forward (positive x) proportionally to height above feet (ay - y)
        dx = int(round(shear * max(0, ay - y)))
        dy = y + 6
        if 0 <= dy < nh:
            for x in range(w):
                if arr[y, x, 3] > 0:
                    nx = x + extra + dx
                    if 0 <= nx < nw:
                        out[dy, nx] = arr[y, x]
    ys, xs = np.where(out[:, :, 3] > 0)
    if len(ys) == 0:
        return im, ax, ay
    x0, x1, y0, y1 = int(xs.min()), int(xs.max()) + 1, int(ys.min()), int(ys.max()) + 1
    return Image.fromarray(out[y0:y1, x0:x1], "RGBA"), new_ax - x0, new_ay - y0


def build_universal_sprint_cycle(char_dir: Path, anim_data: dict) -> List[Tuple[Image.Image, int, int, int]]:
    """Universal 100%-original-pixel-art 6-frame Sprint cycle for any non-Lee fighter.
    Combines authentic A002 Forward Dash frames + forward-sheared A001 Walk stride frames with
    smooth 2-step vertical bounce [0, +4, -1, 0, +4, -1] and zero head-whiplash!"""
    by_id = {a["action_id"]: a for a in anim_data["animations"]}
    a2_len = len([f for f in by_id[2]["frames"] if f.get("frame_file") and int(f.get("meta_id", 0)) != 0])
    a1_len = len([f for f in by_id[1]["frames"] if f.get("frame_file") and int(f.get("meta_id", 0)) != 0])

    # Cheng-Fu already has a rich 5-frame drunken dash on A002; others have 2f A002 + 4..8f A001 Walk!
    if a2_len >= 5:
        sources = [(2, i, 0.04, lift) for i, lift in zip([0, 1, 2, 3, 4, 2], [0, 3, -1, 0, 3, -1])]
    else:
        # Interleave authentic A002 Dash frames with fast opposite-stride Walk frames leaned forward!
        w_idx = [int(round(i * (a1_len - 1) / 5.0)) for i in range(6)]
        sources = [
            (2, 0, 0.03, 0),
            (2, min(1, a2_len - 1), 0.06, 4),
            (1, w_idx[2], 0.13, -1),
            (1, w_idx[3], 0.14, 0),
            (2, min(1, a2_len - 1), 0.07, 4),
            (1, w_idx[5], 0.12, -1),
        ]

    # Measure target head X from frame 0 to lock head alignment smoothly across all 6 frames
    raw_frames = []
    for act_id, fi, shear, lift in sources:
        im, ax, ay = load_raw_frame(char_dir, anim_data, act_id, fi)
        im_sh, sax, say = shear_forward_sprite(im, ax, ay, shear, lift)
        raw_frames.append((im_sh, sax, say))

    ref_hcx = head_center_x(np.array(raw_frames[0][0]), raw_frames[0][1])
    scaled = []
    for im_sh, sax, say in raw_frames:
        hcx = head_center_x(np.array(im_sh), sax)
        # Dampen horizontal head jitter by shifting anchor slightly toward ref_hcx (max +-6 px)
        delta = int(round(max(-6.0, min(6.0, hcx - ref_hcx))))
        im_s, nax, nay = scale_sprite(im_sh, sax + delta, say, SCALE)
        scaled.append((im_s, nax, nay, 4))
    return scaled


def extract_rom_attack_phases(anim_data: dict, action_id: int) -> Tuple[List[Tuple[int, int]], int]:
    """Read authentic Neo Geo ROM attack_hitbox frame phases and max forward reach directly from animation.json."""
    by_id = {a["action_id"]: a for a in anim_data["animations"]}
    if action_id not in by_id:
        return [], 0
    valid = [fr for fr in by_id[action_id]["frames"] if fr.get("frame_file") and int(fr.get("meta_id", 0)) != 0]
    atk_indices: List[int] = []
    max_reach_raw = 0
    for fi, fr in enumerate(valid):
        hbs = [hb for hb in fr.get("hitboxes", []) if hb.get("kind") == "attack_hitbox"]
        if hbs:
            atk_indices.append(fi)
            for hb in hbs:
                # Native sprites face left (negative cx); flipped right forward edge is (-cx + hw)
                fwd = int(-int(hb.get("cx", 0)) + int(hb.get("hw", 0)))
                if fwd > max_reach_raw:
                    max_reach_raw = fwd
    phases: List[Tuple[int, int]] = []
    for fi in atk_indices:
        if not phases or fi > phases[-1][1] + 1:
            phases.append((fi, fi))
        else:
            phases[-1] = (phases[-1][0], fi)
    return phases[:3], max_reach_raw


def calibrate_normal_hit(slot_idx: int, frames: List[Tuple[Image.Image, int, int, int]],
                         anim_data: Optional[dict] = None, action_id: int = -1) -> dict:
    """Calibrate multi-phase normal attack hitboxes directly from authentic Neo Geo ROM attack_hitbox data!"""
    dmg, stun, react, e_hs, s_hs, sfx, is_low, is_air = NORMAL_DEFAULTS[slot_idx]
    if not frames:
        return dict(hitCount=1, hitStart=[0, 0, 0], hitEnd=[0, 0, 0], reachFwd=48, hMin=16, hMax=80,
                    dmg=dmg, stun=stun, reaction=react, enemyHs=e_hs, selfHs=s_hs, sfxId=sfx)

    n = len(frames)
    rom_phases, rom_reach_raw = extract_rom_attack_phases(anim_data, action_id) if (anim_data and action_id >= 0) else ([], 0)
    exts = [max(10, im.width - ax) for im, ax, ay, _ in frames]
    peak = max(exts)

    if rom_phases:
        phases = [(max(0, min(n - 1, a)), max(0, min(n - 1, b))) for a, b in rom_phases]
    else:
        # Fallback for 2-part ROM actions whose lead-in action has no embedded hitbox (e.g. Duke A22, Dulton A26)
        best_i = exts.index(peak)
        end_i = min(n - 1, best_i + 1) if (best_i + 1 < n and exts[best_i + 1] >= peak * 0.85) else best_i
        phases = [(best_i, end_i)]

    h_start = [p[0] for p in phases] + [0] * (3 - len(phases))
    h_end = [p[1] for p in phases] + [0] * (3 - len(phases))

    max_h = max(ay for _, _, ay, _ in frames)
    rom_reach_scaled = int(round(rom_reach_raw * SCALE)) + 6 if rom_reach_raw > 0 else 0
    sprite_reach = int(round(peak * 1.04)) + 6
    reach_fwd = max(44, min(98, max(rom_reach_scaled, sprite_reach)))
    if is_low:
        h_min, h_max = 0, 58
    elif slot_idx == 15:
        # Crouch C (A25): authentic anti-air crouching uppercut reaching high above ground!
        h_min, h_max = 8, min(136, max(96, int(max_h * 1.08)))
    elif is_air:
        h_min, h_max = 4, min(80, max(58, int(max_h * 0.85)))
    else:
        h_min, h_max = 16, min(116, max(74, int(max_h * 1.02)))

    return dict(
        hitCount=len(phases), hitStart=h_start, hitEnd=h_end, reachFwd=reach_fwd, hMin=h_min, hMax=h_max,
        dmg=dmg, stun=stun, reaction=react, enemyHs=e_hs, selfHs=s_hs, sfxId=sfx,
    )


def auto_special_hit_frames(frames: List[Tuple[Image.Image, int, int, int]], tmpl: str, want_hits: int) -> List[int]:
    """Derive evenly spaced valid hit frame indices strictly within [0, len(frames)-1]."""
    n = len(frames)
    if n <= 1:
        return [0]
    if tmpl == "PROJECTILE":
        return [min(n - 1, max(1, n // 2))]
    if want_hits <= 1:
        exts = [max(10, im.width - ax) for im, ax, _, _ in frames]
        return [exts.index(max(exts))]
    lo = 1 if n >= 3 else 0
    hi = max(lo, n - 2 if n >= 4 else n - 1)
    if want_hits >= hi - lo + 1:
        return list(range(lo, min(n, lo + want_hits)))
    pts = [int(round(lo + i * (hi - lo) / max(1, want_hits - 1))) for i in range(want_hits)]
    # Ensure strictly increasing unique indices
    uniq = []
    for p in pts:
        if uniq and p <= uniq[-1]:
            p = min(n - 1, uniq[-1] + 1)
        if not uniq or p != uniq[-1]:
            uniq.append(p)
    return uniq[:5]


def make_opaque_portrait(src_path: Path, bg_rgba: tuple, border_rgba: tuple) -> Image.Image:
    raw_ic = Image.open(src_path).convert("RGBA").resize((24, 24), Image.Resampling.NEAREST)
    card = Image.new("RGBA", (24, 24), bg_rgba)
    card.alpha_composite(raw_ic, (0, 0))
    ImageDraw.Draw(card).rectangle([0, 0, 23, 23], outline=border_rgba)
    return card


def tune_core_items(name: str, items: List[Tuple[Image.Image, int, int, int]],
                    anim_data: Optional[dict] = None, dd_id: int = -1):
    # For ground normals, read ROM last active frame so trailing recovery freezes (e.g. 16-24t) get crisply trimmed
    # while preserving authentic Double Dragon startup and active attack pose timing!
    is_ground_normal = name in ("LP_FAR", "LP_CLOSE", "LK_FAR", "LK_CLOSE", "HP_FAR", "HP_CLOSE",
                                "HK_FAR", "HK_CLOSE", "LOW_SWEEP", "CROUCH_LP", "CROUCH_LK", "CROUCH_HP",
                                "D_LP", "D_LK", "D_LK_CLOSE", "D_HP", "D_HK", "D_HK_CLOSE",
                                "D_CROUCH_LP", "D_CROUCH_LK", "D_CROUCH_HP", "D_LOW_SWEEP")
    last_active = -1
    if is_ground_normal and anim_data is not None and dd_id >= 0:
        phases, _ = extract_rom_attack_phases(anim_data, dd_id)
        if phases:
            last_active = phases[-1][1]

    out = []
    for fi, (im, ax, ay, dur) in enumerate(items):
        d = dur
        if name in ("IDLE", "D_IDLE"):
            d = 6
        elif name in ("WALK", "D_WALK"):
            d = 4
        elif name in ("PAIN", "D_PAIN"):
            d = max(2, min(6, d // 2))
        elif name in ("FALL", "D_FALL"):
            d = min(8, max(3, d))
        elif name in ("DEATH", "D_DEATH"):
            d = 10
        elif name in ("WIN", "D_WIN"):
            d = max(5, min(10, d))
        elif is_ground_normal:
            if last_active >= 0 and fi > last_active:
                # Snappy recovery: cap sluggish 1v1 fighting-game recovery freeze frames (e.g. 14-24t -> 4t)
                d = max(2, min(4, d))
            elif last_active >= 0 and fi == last_active:
                # Cap overly long single-frame active holds (e.g. Burnov A19 24t / Jimmy A21 14t -> 8t)
                d = max(3, min(8, d))
            else:
                # Keep authentic startup snappy (cap >= 7t sluggish windup frames gently to 6t)
                d = max(1, min(6, d))
        out.append((im, ax, ay, d))
    return out


def build_fighter(cfg: dict, eff_dir: Path, edata: dict, m1: bytes, vrom: bytes, write_packs: bool = True) -> dict:
    """Build assets/fighters/<id>.pack and assets/fighters/<id>_voice.pack (when write_packs=True); return resolved metadata for C++ header."""
    cid = cfg["id"]
    cdir = DD_ROOT / "characters" / cid
    cdata = json.loads((cdir / "animation.json").read_text(encoding="utf-8"))

    has_dragon = bool(cfg.get("dragon_folder"))
    ddir = (DD_ROOT / "characters" / cfg["dragon_folder"]) if has_dragon else None
    ddata = json.loads((ddir / "animation.json").read_text(encoding="utf-8")) if ddir else None

    anims_out: List[Tuple[int, int, int, int]] = []
    frames_out: List[Tuple[int, int, int, int, int, int, int]] = []
    pixel_chunks: List[bytes] = []
    pixel_offset = 0
    slot_frames_cache: Dict[int, List[Tuple[Image.Image, int, int, int]]] = {}

    def push_slot(slot_id: int, items: List[Tuple[Image.Image, int, int, int]], loop: bool):
        nonlocal pixel_offset
        assert slot_id == len(anims_out), f"{cid}: expected slot {len(anims_out)}, got {slot_id}"
        slot_frames_cache[slot_id] = items
        first = len(frames_out)
        for im, ax, ay, dur in items:
            raw = np.array(im.convert("RGBA"), dtype=np.uint8).tobytes()
            frames_out.append((im.width, im.height, ax, ay, max(1, int(dur)), pixel_offset, 0))
            pixel_chunks.append(raw)
            pixel_offset += len(raw)
        anims_out.append((slot_id, first, len(items), 1 if loop else 0))

    # 0..18: Base locomotion, hurt, 12 core normals
    for slot_id, name, dd_id, loop in BASE_CORE_SPEC:
        items = load_action_frames(cdir, cdata, dd_id, flip_right=True, scale=SCALE)
        if name == "FALL":
            items = items + load_action_frames(cdir, cdata, 73, flip_right=True, scale=SCALE)
        push_slot(slot_id, tune_core_items(name, items, cdata, dd_id), loop)

    # 19: RUN (6-frame Sprint)
    if cid in ("jimmy", "billy"):
        run_items = build_lee_sprint_cycle(cdir, cdata, cid)
    else:
        run_items = build_universal_sprint_cycle(cdir, cdata)
    push_slot(19, run_items, True)

    # 20..22: GRAB_HOLD, GRAB_KNEE, GRAB_THROW
    throw_id = int(cfg.get("throw_action_id", 110))
    raw_throw = load_action_frames(cdir, cdata, throw_id, flip_right=True, scale=SCALE)
    if not raw_throw:
        raw_throw = load_action_frames(cdir, cdata, 18, flip_right=True, scale=SCALE)
    # Normalize cinematic throws (10..13 frames) so total duration stays crisp ~24-38 ticks!
    n_thr = len(raw_throw)
    per_thr = 6 if n_thr <= 4 else (5 if n_thr <= 6 else (4 if n_thr <= 9 else 3))
    throw_tuned = [(im, ax, ay, per_thr) for im, ax, ay, _ in raw_throw]
    # Grab hold: first 2 frames of grab/close pose (for Marian's flipping A110 use A15 frame 0 + A110 frame 0)
    if cfg.get("grab_hold_from_lp_close"):
        lp_c = load_action_frames(cdir, cdata, 15, flip_right=True, scale=SCALE)
        hold_items = [(lp_c[0][0], lp_c[0][1], lp_c[0][2], 12), (raw_throw[0][0], raw_throw[0][1], raw_throw[0][2], 12)]
    else:
        f1 = raw_throw[min(1, len(raw_throw) - 1)]
        hold_items = [(raw_throw[0][0], raw_throw[0][1], raw_throw[0][2], 12), (f1[0], f1[1], f1[2], 12)]
    knee_items = load_action_frames(cdir, cdata, 17, flip_right=True, scale=SCALE)
    if not knee_items:
        knee_items = load_action_frames(cdir, cdata, 18, flip_right=True, scale=SCALE)
    push_slot(20, hold_items, True)
    push_slot(21, knee_items, False)
    push_slot(22, throw_tuned, False)

    # 23: WIN (Victory Pose A100, capped at max 12 unique frames so Burnov's 23f win stays snappy)
    win_items = tune_core_items("WIN", load_action_frames(cdir, cdata, 100, flip_right=True, scale=SCALE))
    if len(win_items) > 12:
        win_items = win_items[:12]
    push_slot(23, win_items, False)

    # 24..25: PORTRAIT_BASE, PORTRAIT_ALT (24x24 opaque HUD portraits)
    p_bg = tuple(cfg.get("portrait_bg", [16, 24, 46, 255]))
    p_bd = tuple(cfg.get("portrait_border", [80, 220, 255, 255]))
    icon_a_path = DD_ROOT / "portraits" / "select_icons" / f"{cid}_icon_A.png"
    icon_c_path = DD_ROOT / "portraits" / "select_icons" / f"{cid}_icon_C.png"
    if not icon_c_path.exists():
        icon_c_path = icon_a_path
    push_slot(24, [(make_opaque_portrait(icon_a_path, p_bg, p_bd), 0, 0, 1)], False)
    push_slot(25, [(make_opaque_portrait(icon_c_path, (48, 14, 14, 255), (255, 220, 40, 255)), 0, 0, 1)], False)

    # 26..28: PROJ_FLY_0, PROJ_FLY_1, PROJ_HIT (authentic fighter VFX from effects_shared!)
    def load_eff(spec, default_act: Optional[int], default_loop: bool):
        if spec is None:
            if default_act is None:
                return []
            spec = {"action_id": default_act}
        if isinstance(spec, dict):
            sc = float(spec.get("scale", SCALE))
            center_bottom = bool(spec.get("anchor_bottom", False))
            eff_flip = bool(spec.get("flip_right", True))
            if "action_ids" in spec:
                items = []
                for entry in spec["action_ids"]:
                    if isinstance(entry, dict):
                        aid = int(entry["action_id"])
                        sl = entry.get("frame_slice")
                        rep = max(1, int(entry.get("repeat", 1)))
                    else:
                        aid, sl, rep = int(entry), None, 1
                    seg = load_action_frames(eff_dir, edata, aid, flip_right=eff_flip, scale=sc, frame_slice=sl)
                    if seg:
                        items.extend(seg * rep)
            else:
                act = int(spec["action_id"])
                sl = spec.get("frame_slice")
                items = load_action_frames(eff_dir, edata, act, flip_right=eff_flip, scale=sc, frame_slice=sl)
            min_d = int(spec.get("min_frame_ticks", 2))
            max_d = int(spec.get("max_frame_ticks", 6))
        else:
            items = load_action_frames(eff_dir, edata, int(spec), flip_right=True, scale=SCALE)
            center_bottom = False
            min_d, max_d = 2, 6
        if not items and default_act is not None:
            items = load_action_frames(eff_dir, edata, default_act, flip_right=True, scale=SCALE)
        fixed = []
        for im, _, _, dur in items:
            ax = im.width // 2
            ay = im.height if center_bottom else (im.height // 2)
            fixed.append((im, ax, ay, max(min_d, min(max_d, dur))))
        return fixed

    def load_special_frames(char_dir: Path, char_data: dict, sp: dict):
        if "action_ids" in sp:
            out_items = []
            for entry in sp["action_ids"]:
                if isinstance(entry, dict):
                    aid = int(entry["action_id"])
                    sl = entry.get("frame_slice")
                    rep = max(1, int(entry.get("repeat", 1)))
                else:
                    aid, sl, rep = int(entry), None, 1
                seg = load_action_frames(char_dir, char_data, aid, flip_right=True, scale=SCALE, frame_slice=sl)
                if seg:
                    out_items.extend(seg * rep)
            return out_items
        items = load_action_frames(
            char_dir, char_data, int(sp["action_id"]), flip_right=True, scale=SCALE, frame_slice=sp.get("frame_slice")
        )
        rep = max(1, int(sp.get("repeat_cycles", 1)))
        return items * rep if rep > 1 else items

    p0_cfg = cfg.get("proj_fly_0")
    p1_cfg = cfg.get("proj_fly_1")
    p0_loop = bool(p0_cfg.get("loop", True)) if isinstance(p0_cfg, dict) else True
    p1_loop = bool(p1_cfg.get("loop", True)) if isinstance(p1_cfg, dict) else True
    push_slot(26, load_eff(p0_cfg, 49, p0_loop), p0_loop)
    push_slot(27, load_eff(p1_cfg, 55, p1_loop), p1_loop)
    push_slot(28, load_eff(cfg.get("proj_hit"), 105, False), False)

    # 29: TAUNT (A99)
    taunt_items = load_action_frames(cdir, cdata, 99, flip_right=True, scale=SCALE)
    push_slot(29, taunt_items if taunt_items else win_items[:4], False)

    # 30..35: SPECIAL_0 .. SPECIAL_5 (Base Specials & Supers)
    base_specs_resolved = []
    base_specs_cfg = cfg.get("base_specials", [])[:6]
    for s_idx in range(6):
        slot_id = 30 + s_idx
        if s_idx < len(base_specs_cfg):
            sp = base_specs_cfg[s_idx]
            sp_items = load_special_frames(cdir, cdata, sp)
            # Tune overly long or overly brief frame holds so every special feels crisp in beat-'em-up combat!
            tuned = []
            min_dur = int(sp.get("min_frame_ticks", 2))
            max_dur = int(sp.get("max_frame_ticks", 8))
            for fi, (im, ax, ay, d) in enumerate(sp_items):
                if fi == len(sp_items) - 1 and d > min(11, max_dur + 3):
                    d = min(11, max_dur + 3)
                else:
                    d = max(min_dur, min(max_dur, d))
                tuned.append((im, ax, ay, d))
            tot_t = sum(x[3] for x in tuned)
            if tot_t < 16 or tot_t > 84:
                print(f"  [WARN] {cid} SP{s_idx} {sp['short_name']}: f={len(tuned)} ticks={tot_t}")
            push_slot(slot_id, tuned, False)
            base_specs_resolved.append(resolve_move_spec(sp, slot_id, 9 + s_idx, tuned))
        else:
            push_slot(slot_id, [], False)

    # 36..60: Dragon Form (populated ONLY for billy & jimmy!)
    dragon_specs_resolved = []
    if has_dragon and ddir and ddata:
        for slot_id, name, dd_id, loop in DRAGON_CORE_SPEC:
            items = load_action_frames(ddir, ddata, dd_id, flip_right=True, scale=SCALE)
            if name == "D_FALL":
                items = items + load_action_frames(ddir, ddata, 73, flip_right=True, scale=SCALE)
            push_slot(slot_id, tune_core_items(name, items, ddata, dd_id), loop)
        push_slot(52, build_lee_sprint_cycle(ddir, ddata, cfg["dragon_folder"]), True)
        d_thr = load_action_frames(ddir, ddata, 110, flip_right=True, scale=SCALE)
        d_thr_t = [(im, ax, ay, d) for (im, ax, ay, _), d in zip(d_thr, [5, 6, 7, 8])]
        d_hold = [(d_thr[0][0], d_thr[0][1], d_thr[0][2], 12), (d_thr[min(1, len(d_thr) - 1)][0], d_thr[min(1, len(d_thr) - 1)][1], d_thr[min(1, len(d_thr) - 1)][2], 12)]
        d_knee = load_action_frames(ddir, ddata, 17, flip_right=True, scale=SCALE) or load_action_frames(ddir, ddata, 18, flip_right=True, scale=SCALE)
        d_win = tune_core_items("D_WIN", load_action_frames(ddir, ddata, 100, flip_right=True, scale=SCALE))
        push_slot(53, d_hold, True)
        push_slot(54, d_knee, False)
        push_slot(55, d_thr_t, False)
        push_slot(56, d_win, False)

        drg_specs_cfg = cfg.get("dragon_specials", [])[:4]
        for s_idx in range(4):
            slot_id = 57 + s_idx
            if s_idx < len(drg_specs_cfg):
                sp = drg_specs_cfg[s_idx]
                sp_items = load_action_frames(ddir, ddata, int(sp["action_id"]), flip_right=True, scale=SCALE, frame_slice=sp.get("frame_slice"))
                tuned = []
                max_dur = int(sp.get("max_frame_ticks", 8))
                for fi, (im, ax, ay, d) in enumerate(sp_items):
                    d = 11 if (fi == len(sp_items) - 1 and d > 11) else max(2, min(max_dur, d))
                    tuned.append((im, ax, ay, d))
                push_slot(slot_id, tuned, False)
                dragon_specs_resolved.append(resolve_move_spec(sp, slot_id, 15 + s_idx, tuned))
            else:
                push_slot(slot_id, [], False)
    else:
        for slot_id in range(36, 61):
            push_slot(slot_id, [], False)

    # 61..62: Universal melee hit sparks (decoupled from per-fighter proj_hit slot 28!)
    push_slot(61, load_eff({"action_id": 104, "scale": 0.85}, 104, False), False)
    push_slot(62, load_eff({"action_id": 105, "scale": 0.85}, 105, False), False)

    # 63..64: Authentic Neo Geo Close B (action 17) normal slots (Base + optional Dragon)
    lk_close_items = load_action_frames(cdir, cdata, 17, flip_right=True, scale=SCALE)
    if not lk_close_items:
        lk_close_items = load_action_frames(cdir, cdata, 18, flip_right=True, scale=SCALE)
    push_slot(63, tune_core_items("LK_CLOSE", lk_close_items, cdata, 17), False)
    if has_dragon and ddir and ddata:
        dlk_close_items = load_action_frames(ddir, ddata, 17, flip_right=True, scale=SCALE)
        if not dlk_close_items:
            dlk_close_items = load_action_frames(ddir, ddata, 18, flip_right=True, scale=SCALE)
        push_slot(64, tune_core_items("D_LK_CLOSE", dlk_close_items, ddata, 17), False)
    else:
        push_slot(64, [], False)

    # 65..73: Authentic Neo Geo Crouch stance (A13) + Crouch A/B/C (A23/A24/A25) + Dragon Crouch & Sweep (A26)
    def tune_crouch_stance(items, is_loop: bool):
        if not items:
            return items
        if is_loop:
            return [(im, ax, ay, 6) for im, ax, ay, _ in items]
        return [(im, ax, ay, 3 if idx == 0 else 6) for idx, (im, ax, ay, _) in enumerate(items)]

    c_a13 = next((a for a in cdata["animations"] if a["action_id"] == 13), {})
    c_loop = bool(c_a13.get("loop", False))
    push_slot(65, tune_crouch_stance(load_action_frames(cdir, cdata, 13, flip_right=True, scale=SCALE), c_loop), c_loop)
    push_slot(66, tune_core_items("CROUCH_LP", load_action_frames(cdir, cdata, 23, flip_right=True, scale=SCALE), cdata, 23), False)
    push_slot(67, tune_core_items("CROUCH_LK", load_action_frames(cdir, cdata, 24, flip_right=True, scale=SCALE), cdata, 24), False)
    push_slot(68, tune_core_items("CROUCH_HP", load_action_frames(cdir, cdata, 25, flip_right=True, scale=SCALE), cdata, 25), False)
    if has_dragon and ddir and ddata:
        d_a13 = next((a for a in ddata["animations"] if a["action_id"] == 13), {})
        d_loop = bool(d_a13.get("loop", False))
        push_slot(69, tune_crouch_stance(load_action_frames(ddir, ddata, 13, flip_right=True, scale=SCALE), d_loop), d_loop)
        push_slot(70, tune_core_items("D_CROUCH_LP", load_action_frames(ddir, ddata, 23, flip_right=True, scale=SCALE), ddata, 23), False)
        push_slot(71, tune_core_items("D_CROUCH_LK", load_action_frames(ddir, ddata, 24, flip_right=True, scale=SCALE), ddata, 24), False)
        push_slot(72, tune_core_items("D_CROUCH_HP", load_action_frames(ddir, ddata, 25, flip_right=True, scale=SCALE), ddata, 25), False)
        push_slot(73, tune_core_items("D_LOW_SWEEP", load_action_frames(ddir, ddata, 26, flip_right=True, scale=SCALE), ddata, 26), False)
    else:
        for sid in range(69, 74):
            push_slot(sid, [], False)

    # 74..75: Optional extra VFX slots (proj_fly_2, proj_fly_3)
    p2_cfg = cfg.get("proj_fly_2")
    p3_cfg = cfg.get("proj_fly_3")
    p2_loop = bool(p2_cfg.get("loop", True)) if isinstance(p2_cfg, dict) else True
    p3_loop = bool(p3_cfg.get("loop", False)) if isinstance(p3_cfg, dict) else False
    push_slot(74, load_eff(p2_cfg, None, p2_loop), p2_loop)
    push_slot(75, load_eff(p3_cfg, None, p3_loop), p3_loop)

    assert len(anims_out) == 76, f"{cid}: expected 76 anim slots, got {len(anims_out)}"

    # Write DDF2 sprite pack (`assets/fighters/<id>.pack`) and JVX1 voice pack (`assets/fighters/<id>_voice.pack`)
    OUT_FIGHTERS_DIR.mkdir(parents=True, exist_ok=True)
    pack_path = OUT_FIGHTERS_DIR / f"{cid}.pack"
    vpack_path = OUT_FIGHTERS_DIR / f"{cid}_voice.pack"
    if write_packs:
        pixel_blob = b"".join(pixel_chunks)
        header = struct.pack("<4sIIII", b"DDF2", 2, len(anims_out), len(frames_out), len(pixel_blob))
        anim_bytes = b"".join(struct.pack("<IIII", *a) for a in anims_out)
        frame_bytes = b"".join(struct.pack("<iiiiIII", *f) for f in frames_out)
        pack_path.write_bytes(header + anim_bytes + frame_bytes + pixel_blob)

        # Write JVX1 voice pack (`assets/fighters/<id>_voice.pack`) - 19 canonical slots!
        # Supports single ["t1"|"t2", idx], sequential [["t1"|"t2", idx1], ...], OR layered {"mix": [["t2", idx, delay_ms, gain], ...]}!
        voices_cfg = cfg["voices"]
        RATE = 18518
        v_entries = []
        v_chunks = []
        sample_offset = 0
        for vid in range(19):
            entry_ref = voices_cfg[vid] if vid < len(voices_cfg) else None
            pcm: List[int] = []
            if isinstance(entry_ref, dict) and "mix" in entry_ref:
                layers = []
                total_len = 0
                for layer in entry_ref["mix"]:
                    tbl, idx = layer[0], int(layer[1])
                    delay_ms = float(layer[2]) if len(layer) > 2 else 0.0
                    gain = float(layer[3]) if len(layer) > 3 else 1.0
                    base_off = 0x03500 if tbl in ("t2", "ann") else 0x03100
                    s_pg, e_pg = struct.unpack_from(">HH", m1, base_off + idx * 4)
                    if e_pg >= s_pg and (e_pg + 1) * 256 <= len(vrom):
                        seg = decode_adpcma(vrom[s_pg * 256 : (e_pg + 1) * 256])
                        d_samp = max(0, int(round(RATE * delay_ms / 1000.0)))
                        layers.append((seg, d_samp, gain))
                        total_len = max(total_len, d_samp + len(seg))
                if total_len > 0:
                    acc_buf = [0.0] * total_len
                    for seg, d_samp, gain in layers:
                        for i, sv in enumerate(seg):
                            acc_buf[d_samp + i] += sv * gain
                    pcm = [max(-32767, min(32767, int(round(x)))) for x in acc_buf]
            elif entry_ref is not None:
                parts = entry_ref if (isinstance(entry_ref, list) and entry_ref and isinstance(entry_ref[0], list)) else [entry_ref]
                for tbl, idx in parts:
                    base_off = 0x03500 if tbl in ("t2", "ann") else 0x03100
                    s_pg, e_pg = struct.unpack_from(">HH", m1, base_off + int(idx) * 4)
                    if e_pg >= s_pg and (e_pg + 1) * 256 <= len(vrom):
                        pcm.extend(decode_adpcma(vrom[s_pg * 256 : (e_pg + 1) * 256]))
            if not pcm:
                pcm = [0, 0]
            pcm_bytes = struct.pack(f"<{len(pcm)}h", *pcm)
            v_entries.append((vid, sample_offset, len(pcm), RATE))
            v_chunks.append(pcm_bytes)
            sample_offset += len(pcm)
        v_blob = b"".join(v_chunks)
        v_header = struct.pack("<4sIIII", b"JVX1", 1, len(v_entries), RATE, len(v_blob))
        v_table = b"".join(struct.pack("<IIII", *e) for e in v_entries)
        vpack_path.write_bytes(v_header + v_table + v_blob)

    # Calibrate all 16 normals directly from real Neo Geo ROM attack_hitbox tables + scaled sprites!
    # Order matches NormalSpecIndex(): LpFar(0)..AirHk(12), CrouchLp(13), CrouchLk(14), CrouchHp(15)
    normal_slot_map = [
        (7, 16), (8, 15), (9, 18), (63, 17), (10, 20), (11, 19),
        (12, 22), (13, 21), (14, 26), (15, 31), (16, 32), (17, 33), (18, 34),
        (66, 23), (67, 24), (68, 25),
    ]
    normals = [calibrate_normal_hit(i, slot_frames_cache[sid], cdata, aid) for i, (sid, aid) in enumerate(normal_slot_map)]
    if write_packs:
        print(f"[OK] {cid:10s}: sprite={pack_path.stat().st_size/1024:6.1f}KB ({len(frames_out):3d}f), "
              f"voice={vpack_path.stat().st_size/1024:5.1f}KB, specials={len(base_specs_resolved)}"
              + (f"+{len(dragon_specs_resolved)}D" if has_dragon else ""))
    else:
        print(f"[KEEP] {cid:8s}: kept existing packs, synced metadata ({len(base_specs_resolved)}"
              + (f"+{len(dragon_specs_resolved)}D" if has_dragon else "") + " specials)")

    return {
        "cfg": cfg,
        "normals": normals,
        "base_specials": base_specs_resolved,
        "dragon_specials": dragon_specs_resolved,
        "preview": {
            "idle": slot_frames_cache[0][0],
            "run": slot_frames_cache[19],
            "win": slot_frames_cache[23][-1],
            "spec0": slot_frames_cache[30][len(slot_frames_cache[30]) // 2] if slot_frames_cache[30] else slot_frames_cache[0][0],
        },
    }


def resolve_move_spec(sp: dict, anim_slot: int, voice_slot: int, frames: List[Tuple[Image.Image, int, int, int]]) -> dict:
    n = max(1, len(frames))
    tmpl = sp["template"]
    want_hits = int(sp.get("hit_count", 3 if tmpl in ("DASH_RUSH", "SPIN_AIR", "GROUND_SLAM") else (2 if tmpl == "DP_RISING" else 1)))
    if "hit_frames" in sp:
        raw_hf = [max(0, min(n - 1, int(x))) for x in sp["hit_frames"]]
        hf = []
        for x in raw_hf:
            if not hf or x != hf[-1]:
                hf.append(x)
        hf = hf[:5]
    else:
        hf = auto_special_hit_frames(frames, tmpl, want_hits)

    max_fwd = max((im.width - ax for im, ax, _, _ in frames), default=56)
    max_h = max((ay for _, _, ay, _ in frames), default=88)

    reach_fwd = int(sp.get("reach_fwd", max(58, min(116, int(max_fwd * 1.05) + 8))))
    reach_back = int(sp.get("reach_back", -58 if tmpl in ("GROUND_SLAM", "TRANSFORM") else (-18 if tmpl == "SPIN_AIR" else -6)))
    h_min = int(sp.get("h_min", 0 if tmpl in ("GROUND_SLAM", "TRANSFORM", "DP_RISING") else 8))
    h_max = int(sp.get("h_max", min(145, max(88, int(max_h * 1.12)))))

    proj_fire = int(sp.get("proj_fire_frame", min(n - 1, max(1, n // 2))))
    if proj_fire >= n:
        proj_fire = n - 1

    # Default physics per template if not overridden
    vel_x = float(sp.get("vel_x", 5.4 if tmpl == "DASH_RUSH" else (5.6 if tmpl == "SPIN_AIR" else (3.6 if tmpl == "DP_RISING" else (4.2 if tmpl == "CMD_GRAB" else 0.0)))))
    drag_x = float(sp.get("drag_x", 0.975 if tmpl in ("DASH_RUSH", "SPIN_AIR") else 0.96))
    vel_h = float(sp.get("vel_h", 6.2 if tmpl == "DP_RISING" else (2.6 if tmpl == "SPIN_AIR" else (1.2 if tmpl == "DASH_RUSH" else 0.0))))
    grav_h = float(sp.get("grav_h", 0.34 if tmpl == "DP_RISING" else (0.14 if tmpl == "SPIN_AIR" else 0.22)))
    total_ticks = sum(d for _, _, _, d in frames)
    disp_end = int(sp.get("disp_end_age", max(14, int(total_ticks * 0.80))))

    return {
        "shortName": sp["short_name"][:8],
        "banner": sp["banner"],
        "animSlot": anim_slot,
        "voiceSlot": voice_slot,
        "iconId": int(sp.get("icon_id", 0)),
        "tmpl": TEMPLATE_ENUM[tmpl],
        "motion": MOTION_ENUM[sp["motion"]],
        "costMp": int(sp.get("cost_mp", 0)),
        "airOk": 1 if sp.get("air_ok", False) else 0,
        "superArmor": 1 if (sp.get("super_armor", False) or int(sp.get("cost_mp", 0)) >= 50) else 0,
        "invulnFrames": int(sp.get("invuln_frames", 18 if tmpl == "DP_RISING" else (28 if sp.get("cost_mp", 0) >= 50 else (18 if tmpl == "TELEPORT" else 0)))),
        "projSlot": int(sp.get("proj_slot", 0)),
        "projStyle": int(sp.get("proj_style", 0)),
        "projFireFrame": proj_fire,
        "projSpeed": float(sp.get("proj_speed", 5.4 if tmpl == "PROJECTILE" else 0.0)),
        "projSpawnX": int(sp.get("proj_spawn_x", 28)),
        "projSpawnH": int(sp.get("proj_spawn_h", 44)),
        "projDiagVy": int(sp.get("proj_diag_vy", 0)),
        "hitCount": len(hf),
        "hitFrames": hf + [0] * (5 - len(hf)),
        "baseDmg": int(sp.get("base_dmg", 16 if sp.get("cost_mp", 0) >= 50 else 12)),
        "stun": int(sp.get("stun", 22 if sp.get("cost_mp", 0) >= 50 else 12)),
        "reaction": int(sp.get("reaction", 0x06 if sp.get("cost_mp", 0) >= 50 or tmpl in ("DP_RISING", "GROUND_SLAM") else 0x04)),
        "reachBack": reach_back,
        "reachFwd": reach_fwd,
        "hMin": h_min,
        "hMax": h_max,
        "zHalf": int(sp.get("z_half", 30 if tmpl in ("GROUND_SLAM", "TRANSFORM") else 22)),
        "velX": vel_x,
        "dragX": drag_x,
        "velH": vel_h,
        "gravH": grav_h,
        "dispEndAge": min(120, disp_end),
        "hoverMinH": int(sp.get("hover_min_h", 10 if tmpl == "SPIN_AIR" else 0)),
        "launchFrame": int(sp.get("launch_frame", 0)),
        "launchVoiceSlot": int(sp.get("launch_voice_slot", 255)),
        "transformFrame": int(sp.get("transform_frame", max(0, n - 2) if tmpl == "TRANSFORM" else 0)),
    }


def fmt_move_cpp(m: dict) -> str:
    hf = ", ".join(str(x) for x in m["hitFrames"])
    return (
        f'{{"{m["shortName"]}", "{m["banner"]}", {m["animSlot"]}, {m["voiceSlot"]}, {m["iconId"]}, '
        f'{m["tmpl"]}, {m["motion"]}, {m["costMp"]}, {m["airOk"]}, {m["superArmor"]}, {m["invulnFrames"]}, '
        f'{m["projSlot"]}, {m["projStyle"]}, {m["projFireFrame"]}, {m["projSpeed"]:.2f}f, {m["projSpawnX"]}, {m["projSpawnH"]}, {m["projDiagVy"]}, '
        f'{m["hitCount"]}, {{{hf}}}, {m["baseDmg"]}, {m["stun"]}, 0x{m["reaction"]:02X}u, '
        f'{m["reachBack"]}, {m["reachFwd"]}, {m["hMin"]}, {m["hMax"]}, {m["zHalf"]}, '
        f'{m["velX"]:.2f}f, {m["dragX"]:.3f}f, {m["velH"]:.2f}f, {m["gravH"]:.2f}f, '
        f'{m["dispEndAge"]}, {m["hoverMinH"]}, {m["launchFrame"]}, {m["launchVoiceSlot"]}, {m["transformFrame"]}}}'
    )


def write_generated_header(built: Dict[str, dict], out_header: Path = OUT_HEADER) -> None:
    lines = [
        "// SPDX-License-Identifier: GPL-3.0-only",
        "// AUTO-GENERATED BY tools/build_dd_roster.py — DO NOT HAND-EDIT!",
        "// Edit fighters/<id>.json and re-run `python tools/build_dd_roster.py`.",
        "#pragma once",
        '#include "dd_roster_types.h"',
        "",
        "namespace cps2recomp::dino::dd {",
        "",
        "inline constexpr FighterDef kRoster[kRosterCount] = {",
    ]
    for idx, (cid, disp, hud_tag, drg_tag, style_tag, default_drg) in enumerate(ROSTER_META):
        if cid in built:
            b = built[cid]
            cfg = b["cfg"]
            unlocked = "true"
            has_drg = "true" if cfg.get("dragon_folder") else "false"
            w_mul = float(cfg.get("walk_speed_mul", 1.0))
            d_pct = int(cfg.get("dmg_scale_pct", 100))
            normals_cpp = ",\n            ".join(
                f'{{{n["hitCount"]}, {{{n["hitStart"][0]}, {n["hitStart"][1]}, {n["hitStart"][2]}}}, '
                f'{{{n["hitEnd"][0]}, {n["hitEnd"][1]}, {n["hitEnd"][2]}}}, {n["reachFwd"]}, {n["hMin"]}, {n["hMax"]}, '
                f'{n["dmg"]}, {n["stun"]}, 0x{n["reaction"]:02X}u, {n["enemyHs"]}, {n["selfHs"]}, 0x{n["sfxId"]:02X}u}}'
                for n in b["normals"]
            )
            b_specs = b["base_specials"]
            d_specs = b["dragon_specials"]
            b_cpp = ",\n            ".join(fmt_move_cpp(m) for m in b_specs) if b_specs else "{}"
            d_cpp = ",\n            ".join(fmt_move_cpp(m) for m in d_specs) if d_specs else "{}"
            lines.append(f'    {{ {idx}, "{cid}", "{disp}", "{hud_tag}", "{drg_tag}", "{style_tag}", {unlocked}, {has_drg}, {w_mul:.2f}f, {d_pct},')
            lines.append(f'        {{\n            {normals_cpp}\n        }},')
            lines.append(f'        {len(b_specs)}, {{\n            {b_cpp}\n        }},')
            lines.append(f'        {len(d_specs)}, {{\n            {d_cpp}\n        }} }},')
        else:
            lines.append(f'    {{ {idx}, "{cid}", "{disp}", "{hud_tag}", "{drg_tag}", "{style_tag}", false, false, 1.00f, 100, {{}}, 0, {{}}, 0, {{}} }},')
    lines.append("};")
    lines.append("")
    lines.append("} // namespace cps2recomp::dino::dd")
    out_header.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"[OK] Wrote {out_header} ({len(built)}/12 fighters unlocked)")


def write_overview_sheet(built: Dict[str, dict]) -> None:
    if not built:
        return
    ids = [cid for cid, *_ in ROSTER_META if cid in built]
    cw, ch = 104, 128
    cols = 9  # Idle + 6 Run frames + Win + Spec0
    sheet = Image.new("RGBA", (cols * cw, len(ids) * ch), (18, 22, 34, 255))
    dr = ImageDraw.Draw(sheet)
    for r, cid in enumerate(ids):
        pv = built[cid]["preview"]
        row_items = [("IDLE", pv["idle"])] + [(f"R{i}", pv["run"][i]) for i in range(6)] + [("WIN", pv["win"]), ("SP0", pv["spec0"])]
        for c, (lbl, (im, ax, ay, _)) in enumerate(row_items):
            ox = c * cw + cw // 2 - ax
            oy = r * ch + 116 - ay
            # Clip smoothly inside tile
            sheet.alpha_composite(im, (max(0, min(sheet.width - im.width, ox)), max(0, min(sheet.height - im.height, oy))))
            dr.line([(c * cw, r * ch + 116), ((c + 1) * cw, r * ch + 116)], fill=(65, 220, 125, 160))
            dr.text((c * cw + 3, r * ch + 2), f"{cid[:6]} {lbl}", fill=(255, 232, 130, 255))
    OUT_OVERVIEW.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(OUT_OVERVIEW)
    print(f"[OK] Wrote overview sheet {OUT_OVERVIEW} ({len(ids)} fighters)")


def main() -> None:
    global DD_ROOT, DD_ZIP, OUT_FIGHTERS_DIR, OUT_HEADER, OUT_SELECT_PACK, OUT_OVERVIEW
    ap = argparse.ArgumentParser(description="Build all 12 Double Dragon fighter packs, select pack, and C++ roster header.")
    ap.add_argument("--dd-rom", type=Path, default=Path(os.environ.get("DD_ROM", str(DEFAULT_DD_ZIP))),
                    help="Path to your legally obtained Neo Geo doubledr.zip (default: rom/doubledr.zip or $DD_ROM)")
    ap.add_argument("--dd-art", type=Path, default=Path(os.environ.get("DD_ART", str(DEFAULT_DD_ART))),
                    help="Extracted Double Dragon art cache (default: work/dd_art; auto-extracted from --dd-rom if absent)")
    ap.add_argument("--reextract", action="store_true", help="Force re-extracting --dd-art from --dd-rom")
    ap.add_argument("--out-assets", type=Path, default=REPO_ROOT / "assets", help="Output assets directory (default: assets)")
    ap.add_argument("--out-header", type=Path, default=OUT_HEADER, help="Output C++ header path")
    ap.add_argument("--skip-select", action="store_true", help="Skip rebuilding assets/dd_select.pack")
    ap.add_argument("--no-overview", action="store_true", help="Skip writing reports/roster_build_overview.png")
    ap.add_argument("--only", nargs="*", help="Re-pack ONLY the listed fighter IDs while keeping ALL existing fighters unlocked in dd_roster_generated.h (F12)")
    ap.add_argument("--subset", nargs="*", help="Explicitly trim dd_roster_generated.h to ONLY unlock the listed fighter IDs (and rebuild their packs)")
    args = ap.parse_args()

    DD_ZIP = args.dd_rom
    DD_ROOT = args.dd_art
    OUT_FIGHTERS_DIR = args.out_assets / "fighters"
    OUT_SELECT_PACK = args.out_assets / "dd_select.pack"
    OUT_HEADER = args.out_header

    if not DD_ZIP.exists():
        raise SystemExit(
            f"Missing Neo Geo Double Dragon ROM archive: {DD_ZIP}\n"
            "Place your legally obtained `doubledr.zip` at `rom/doubledr.zip` or pass `--dd-rom <path/to/doubledr.zip>`."
        )

    eff_dir = DD_ROOT / "effects_ui" / "effects_shared"
    marker = eff_dir / "animation.json"
    if args.reextract or not marker.exists():
        tools_dir = str(Path(__file__).resolve().parent)
        if tools_dir not in sys.path:
            sys.path.insert(0, tools_dir)
        import extract_dd_rom
        extract_dd_rom.extract_all(DD_ZIP, DD_ROOT)

    edata = json.loads((eff_dir / "animation.json").read_text(encoding="utf-8"))
    with zipfile.ZipFile(DD_ZIP) as z:
        names = {Path(n).name.lower(): n for n in z.namelist()}
        m1 = z.read(names["082-m1.m1"])
        vrom = z.read(names["082-v1.v1"]) + z.read(names["082-v2.v2"])

    built: Dict[str, dict] = {}
    for cid, *_ in ROSTER_META:
        jpath = FIGHTERS_DIR / f"{cid}.json"
        if not jpath.exists():
            continue
        if args.subset and cid not in args.subset:
            continue
        write_packs = (not args.only) or (cid in args.only)
        cfg = json.loads(jpath.read_text(encoding="utf-8"))
        built[cid] = build_fighter(cfg, eff_dir, edata, m1, vrom, write_packs=write_packs)

    write_generated_header(built, OUT_HEADER)
    if not args.skip_select:
        tools_dir = str(Path(__file__).resolve().parent)
        if tools_dir not in sys.path:
            sys.path.insert(0, tools_dir)
        import pack_dd_select
        pack_dd_select.build_select_pack(DD_ROOT, OUT_SELECT_PACK, None if args.no_overview else pack_dd_select.OUT_PREVIEW)
    if not args.no_overview:
        write_overview_sheet(built)


if __name__ == "__main__":
    main()
