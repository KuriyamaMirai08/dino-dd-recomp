#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Generate crisp 14x14 1-bit pixel Chinese bitmap glyphs (`recomp-common/cjk_zh.inc`)
from the open-source Fusion Pixel 12px Monospaced zh_Hans BDF font (SIL OFL-1.1).

Scans `recomp-common/i18n_zh_cn.h`, `port/i18n_zh_cn.h`, and `recomp-common/i18n.h` plus
essential CJK punctuation and common UI Hanzi so every Simplified Chinese menu string
renders pixel-crisp at 1:1 on desktop and mobile with zero missing glyphs (`?`).

Usage:
    python tools/build_zh_font.py --bdf /path/to/fusion-pixel-12px-monospaced-zh_hans.bdf
    python tools/build_zh_font.py --download   # fetches official v2026.11.10 release into work/fonts/
"""

from __future__ import annotations

import argparse
import hashlib
import re
import urllib.request
import zipfile
from pathlib import Path
from typing import Dict, List, Set, Tuple

REPO = Path(__file__).resolve().parent.parent
OUT_INC = REPO / "recomp-common" / "cjk_zh.inc"
DEFAULT_CACHE_DIR = REPO / "work" / "fonts" / "fusion-pixel-12px"

FUSION_VERSION = "2026.11.10"
FUSION_ZIP_NAME = f"fusion-pixel-font-12px-monospaced-bdf-v{FUSION_VERSION}.zip"
FUSION_ZIP_URL = f"https://github.com/TakWolf/fusion-pixel-font/releases/download/{FUSION_VERSION}/{FUSION_ZIP_NAME}"
FUSION_ZIP_SHA256 = "SHA256=bbf8efa39f165dee5e52ed1c2ccc21f7d7d32dd6e536190cba55065220b2c0a5"
FUSION_BDF_MEMBER = "fusion-pixel-12px-monospaced-zh_hans.bdf"

SCAN_FILES = [
    REPO / "recomp-common" / "i18n_zh_cn.h",
    REPO / "port" / "i18n_zh_cn.h",
    REPO / "recomp-common" / "i18n.h",
]

# Always include common CJK punctuation, full-width marks, and essential fallback UI Hanzi
EXTRA_CHARS = (
    "简体中文，。、：；！？（）【】《》「」『』“”‘’—…·～×○△□"
    "游戏设置显示声音联机模式作弊录制按键系统返回继续存档读档档位速度静音重启退出"
    "开启关闭自动默认确定取消成功失败错误加载保存删除重置清空玩家角色关卡选人锁定"
)

GLYPH_SIZE = 14
BDF_ASCENT = 10  # Fusion Pixel 12px: FONT_ASCENT 10, FONT_DESCENT 2 -> 12px tall


def collect_codepoints() -> List[int]:
    chars: Set[str] = set(EXTRA_CHARS)
    for path in SCAN_FILES:
        if not path.exists():
            continue
        text = path.read_text(encoding="utf-8")
        # Only pull characters inside string literals to skip comments
        for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', text):
            for ch in lit:
                cp = ord(ch)
                if cp >= 0x2000 and not (0xAC00 <= cp <= 0xD7A3):
                    if cp not in (0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2026, 0x2192):
                        chars.add(ch)
    for ch in "，。、：；！？（）【】《》「」『』～×○△□":
        chars.add(ch)
    return sorted({ord(c) for c in chars if ord(c) >= 0x00A0 and not (0xAC00 <= ord(c) <= 0xD7A3)})


def parse_bdf_glyphs(bdf_path: Path, wanted: Set[int]) -> Dict[int, Tuple[Tuple[int, int, int, int], List[str]]]:
    """Parse only the requested Unicode codepoints from a BDF 2.1 bitmap font."""
    glyphs: Dict[int, Tuple[Tuple[int, int, int, int], List[str]]] = {}
    cur_cp = -1
    cur_bbx = (0, 0, 0, 0)
    in_bitmap = False
    bitmap_lines: List[str] = []

    with bdf_path.open("r", encoding="utf-8", errors="ignore") as f:
        for raw in f:
            line = raw.strip()
            if line.startswith("STARTCHAR "):
                cur_cp = -1
                cur_bbx = (0, 0, 0, 0)
                in_bitmap = False
                bitmap_lines = []
            elif line.startswith("ENCODING "):
                cur_cp = int(line.split()[1])
            elif cur_cp in wanted and line.startswith("BBX "):
                parts = line.split()
                cur_bbx = (int(parts[1]), int(parts[2]), int(parts[3]), int(parts[4]))
            elif cur_cp in wanted and line == "BITMAP":
                in_bitmap = True
            elif line == "ENDCHAR":
                if cur_cp in wanted and in_bitmap:
                    glyphs[cur_cp] = (cur_bbx, bitmap_lines)
                in_bitmap = False
            elif in_bitmap:
                bitmap_lines.append(line)
    return glyphs


def bdf_to_14x14(bbx: Tuple[int, int, int, int], hex_rows: List[str]) -> List[int]:
    """Place a 12px BDF glyph cleanly centered inside a 14x14 1-bit mask (bit 13 = left col 0)."""
    bw, bh, bx, by = bbx
    rows = [0] * GLYPH_SIZE
    if bw <= 0 or bh <= 0 or not hex_rows:
        return rows

    # 1px left/top padding centers the 12x12 em square natively inside 14x14
    ox = 1 + bx
    oy = 1 + (BDF_ASCENT - (by + bh))

    # Clamp gently if a symbol slightly overhangs the 12x12 box
    if ox < 0:
        ox = 0
    if ox + bw > GLYPH_SIZE:
        ox = max(0, GLYPH_SIZE - bw)
    if oy < 0:
        oy = 0
    if oy + bh > GLYPH_SIZE:
        oy = max(0, GLYPH_SIZE - bh)

    for r_idx, hline in enumerate(hex_rows[:bh]):
        val = int(hline, 16)
        total_bits = len(hline) * 4
        dy = oy + r_idx
        if not (0 <= dy < GLYPH_SIZE):
            continue
        mask = 0
        for c_idx in range(bw):
            if (val >> (total_bits - 1 - c_idx)) & 1:
                dx = ox + c_idx
                if 0 <= dx < GLYPH_SIZE:
                    mask |= (1 << (GLYPH_SIZE - 1 - dx))
        rows[dy] |= mask
    return rows


def ensure_fusion_bdf(cache_dir: Path) -> Path:
    bdf_path = cache_dir / FUSION_BDF_MEMBER
    if bdf_path.exists():
        return bdf_path
    cache_dir.mkdir(parents=True, exist_ok=True)
    zip_path = cache_dir / FUSION_ZIP_NAME
    if not zip_path.exists():
        print(f"Downloading {FUSION_ZIP_URL} ...")
        urllib.request.urlretrieve(FUSION_ZIP_URL, zip_path)
    expected = FUSION_ZIP_SHA256.split("=", 1)[1].lower()
    got = hashlib.sha256(zip_path.read_bytes()).hexdigest().lower()
    if got != expected:
        zip_path.unlink(missing_ok=True)
        raise RuntimeError(f"SHA-256 mismatch for {FUSION_ZIP_NAME}: got {got}, expected {expected}")
    with zipfile.ZipFile(zip_path) as zf:
        zf.extract(FUSION_BDF_MEMBER, cache_dir)
    return bdf_path


def main() -> None:
    ap = argparse.ArgumentParser(description="Regenerate recomp-common/cjk_zh.inc from Fusion Pixel 12px BDF (OFL-1.1).")
    ap.add_argument("--bdf", type=Path, default=None, help="Path to fusion-pixel-12px-monospaced-zh_hans.bdf")
    ap.add_argument("--download", action="store_true", help="Download official Fusion Pixel 12px BDF into work/fonts/")
    args = ap.parse_args()

    if args.bdf is not None:
        bdf_path = args.bdf
    elif args.download:
        bdf_path = ensure_fusion_bdf(DEFAULT_CACHE_DIR)
    else:
        bdf_path = DEFAULT_CACHE_DIR / FUSION_BDF_MEMBER
        if not bdf_path.exists():
            raise SystemExit(
                f"BDF font not found at {bdf_path}.\n"
                f"Pass --bdf /path/to/{FUSION_BDF_MEMBER} or run with --download."
            )

    cps = collect_codepoints()
    glyph_map = parse_bdf_glyphs(bdf_path, set(cps))

    lines = [
        "// SPDX-License-Identifier: OFL-1.1",
        f"// Fusion Pixel 12px Monospaced zh_Hans (v{FUSION_VERSION}), Copyright (c) 2022, TakWolf. See FusionPixel-OFL.txt.",
        "// Auto-generated by tools/build_zh_font.py; sorted by Unicode codepoint for O(log N) lookup.",
    ]
    non_empty = 0
    missing: List[str] = []
    for cp in cps:
        entry = glyph_map.get(cp)
        if entry is None:
            missing.append(f"U+{cp:04X} ({chr(cp)})")
            rows = [0] * GLYPH_SIZE
        else:
            rows = bdf_to_14x14(entry[0], entry[1])
        if any(rows):
            non_empty += 1
        row_hex = ",".join(f"0x{r:04X}" for r in rows)
        lines.append(f"{{0x{cp:04X}u,{{{row_hex}}}}},")

    if missing:
        raise RuntimeError(f"Missing {len(missing)} glyphs in {bdf_path}: {', '.join(missing[:20])}")

    OUT_INC.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"Wrote {OUT_INC} ({len(cps)} glyphs, {non_empty} non-empty, {OUT_INC.stat().st_size / 1024:.1f} KB)")


if __name__ == "__main__":
    main()
