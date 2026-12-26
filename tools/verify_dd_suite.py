#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Fail-closed verification harness for Dino x Double Dragon (F01 / F04 / F05 / F06).

Reads expected fighter slots directly from fighters/*.json (69 base + 8 dragon = 77 slots).
Returns non-zero on ANY:
  - invalid fighter ID / missing PASS / wrong fighter ID
  - missing or duplicate special slot / cast count mismatch / pack load failure / timeout
  - F04 Dragon Form mid-jump expiry failure (plain-input --movie, zero RAM tampering)
  - F05 214+P vs 63214+P misdetection (plain-input --movie, zero RAM tampering)
  - F06 rollback / run-ahead / early-frame hash divergence OR zero actual reruns
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path
from typing import Dict, List, Optional, Tuple

REPO = Path(__file__).resolve().parent.parent
EXE = REPO / "build" / "dino" / "dino.exe"


def detect_default_rom() -> Path:
    env_rom = os.environ.get("DINO_ROM")
    if env_rom:
        return Path(env_rom)
    for cand in (
        REPO / "rom" / "dino_zipdir" / "dino.zip",
        REPO / "rom" / "dino.zip",
        REPO / "rom" / "dino",
    ):
        if cand.exists():
            return cand
    return REPO / "rom" / "dino.zip"


DEFAULT_ROM = detect_default_rom()
FIGHTERS_DIR = REPO / "fighters"

COMMON_MOVIE_HEAD = [
    (181, "0400"),
    (184, "0000"),
    (200, "0400"),
    (204, "0000"),
]


def load_expected_roster() -> Dict[str, dict]:
    roster = {}
    for p in sorted(FIGHTERS_DIR.glob("*.json")):
        cfg = json.loads(p.read_text(encoding="utf-8"))
        roster[cfg["id"]] = cfg
    return roster


def parse_jimmy_state(state_path: Path) -> Optional[dict]:
    if not state_path.exists():
        return None
    data = state_path.read_bytes()
    if data[:8] == b"RECOMPSZ":
        data = zlib.decompress(data[16:])
    pos = -1
    mark = None
    for m in (b"JIME", b"JIMD", b"JIMC", b"JIMB", b"JIMA"):
        idx = data.rfind(m)
        if idx > pos:
            pos = idx
            mark = m.decode("ascii")
    if pos < 0:
        return None
    st = data[pos + 4 :]
    (fid, tog, act, fac, ptf, stg, drg, ann, wis) = struct.unpack_from("<9B", st, 0)
    (drg_t, tick, turn_t, act_age, walk_age, run_age, idle_age, hurt_age, hitstop, mp, prev_hp) = struct.unpack_from("<11i", st, 12)
    return {
        "mark": mark,
        "fighterId": fid,
        "toggleOff": tog,
        "action": act,
        "facing": fac,
        "preTurnFacing": ptf,
        "strongMove": stg,
        "dragonForm": drg,
        "dragonTimer": drg_t,
        "tick": tick,
        "actAge": act_age,
        "chargeMp": mp,
        "wasInStage": wis,
    }


def clean_env(extra: Optional[Dict[str, str]] = None) -> Dict[str, str]:
    env = os.environ.copy()
    for k in (
        "CPS2RECOMP_ROSTER_TEST",
        "CPS2RECOMP_JIMMY_TEST",
        "CPS2RECOMP_TEST_CHAIN_G",
        "CPS2RECOMP_TEST_CUTFAST",
        "CPS2RECOMP_TEST_CMDGRAB",
        "CPS2RECOMP_NO_ABS_FALLBACK",
    ):
        env.pop(k, None)
    if extra:
        env.update(extra)
    return env


def run_dino(
    out: Path,
    name: str,
    rom: Path,
    frames: int,
    features: str,
    extra_args: Optional[List[str]] = None,
    extra_env: Optional[Dict[str, str]] = None,
    timeout: int = 180,
) -> Tuple[int, str]:
    cmd = [
        str(EXE),
        "--headless",
        "--rom",
        str(rom),
        "--frames",
        str(frames),
        "--features",
        features,
        "--settings",
        str(out / f"{name}.ini"),
        "--eeprom",
        str(out / f"{name}.bin"),
        "--hash-log",
        str(out / f"{name}.hash"),
    ] + (extra_args or [])
    try:
        res = subprocess.run(cmd, cwd=str(REPO), env=clean_env(extra_env), capture_output=True, text=True, timeout=timeout)
        log = (res.stdout or "") + "\n" + (res.stderr or "")
        (out / f"{name}.log").write_text(log, encoding="utf-8")
        return res.returncode, log
    except subprocess.TimeoutExpired:
        return 124, "[ERROR] TIMEOUT"


def verify_roster_log(
    fid: str,
    rc: int,
    log: str,
    expected_roster: Dict[str, dict],
    drop_last_slot_sim: bool = False,
) -> Tuple[bool, List[str]]:
    """Strict fail-closed audit of a single fighter run log."""
    errs: List[str] = []
    if rc != 0:
        errs.append(f"non-zero exit rc={rc}")
    if fid not in expected_roster:
        errs.append(f"invalid fighter id '{fid}' not in roster")
        return False, errs

    cfg = expected_roster[fid]
    exp_base = [(i, sp["short_name"]) for i, sp in enumerate(cfg.get("base_specials", []))]
    exp_drg = [(i, sp["short_name"]) for i, sp in enumerate(cfg.get("dragon_specials", []))]
    exp_set = {("base", i, nm) for i, nm in exp_base} | {("dragon", i, nm) for i, nm in exp_drg}

    if "WARNING: Failed to load sprite pack" in log or "[roster_test] ERROR" in log:
        errs.append("pack load failure or test error logged")
    if "1111 EXCEPTION" in log:
        errs.append("68k 1111 EXCEPTION detected")

    sel_m = re.search(r"SELECT_CONFIRMED id=(\d+) \(([^)]+)\) frame=(\d+)", log)
    if not sel_m:
        errs.append("missing SELECT_CONFIRMED")
    st_m = re.search(r"\[roster_test\] STAGE_START id=(\S+) frame=(\d+)", log)
    if not st_m:
        errs.append("missing STAGE_START")
    elif st_m.group(1) != fid:
        errs.append(f"wrong fighter started: got {st_m.group(1)}, expected {fid}")

    pass_m = re.search(r"\[roster_test\] PASS id=(\S+) (.*)", log)
    if not pass_m:
        errs.append("missing PASS line")
    elif pass_m.group(1) != fid:
        errs.append(f"PASS fighter mismatch: got {pass_m.group(1)}, expected {fid}")

    casts_raw = re.findall(r"\[roster_test\] CAST id=(\S+) kind=(\S+) slot=(\d+) name=(\S+) frame=(\d+)", log)
    if drop_last_slot_sim and casts_raw:
        # Negative self-test: drop the last cast and duplicate the first to verify duplicate cannot mask missing!
        casts_raw = casts_raw[:-1] + [casts_raw[0]]

    seen_slots = set()
    dups = []
    for c_id, kind, sl_s, nm, fr_s in casts_raw:
        if c_id != fid:
            errs.append(f"CAST wrong fighter {c_id}")
        key = (kind, int(sl_s), nm)
        if key in seen_slots:
            dups.append(key)
        seen_slots.add(key)

    missing = sorted(exp_set - seen_slots)
    extra = sorted(seen_slots - exp_set)
    if missing:
        errs.append(f"missing slots ({len(missing)}): {missing}")
    if extra:
        errs.append(f"unexpected slots: {extra}")
    if dups:
        errs.append(f"duplicate casts: {dups}")

    # Strict per-slot verification (F01): check SLOT_ENTER and SLOT_EXIT for request, actual action, MP cost, active frames, effect, and clean exit!
    enters = {}
    for m in re.finditer(
        r"\[roster_test\] SLOT_ENTER id=(\S+) kind=(\S+) slot=(\d+) name=(\S+) act=(\d+) mp=(\d+)->(\d+) animTicks=(\d+)",
        log,
    ):
        enters[(m.group(2), int(m.group(3)), m.group(4))] = {
            "id": m.group(1),
            "act": int(m.group(5)),
            "mp_before": int(m.group(6)),
            "mp_after": int(m.group(7)),
            "anim_ticks": int(m.group(8)),
        }
    exits = {}
    for m in re.finditer(
        r"\[roster_test\] SLOT_EXIT id=(\S+) kind=(\S+) slot=(\d+) name=(\S+) act=(\d+) endAct=(\d+) age=(\d+) animTicks=(\d+) mpCost=(\d+) hits=(-?\d+) waves=(-?\d+) cmdGrabs=(-?\d+) drg=(\d+) dx=(-?\d+)",
        log,
    ):
        exits[(m.group(2), int(m.group(3)), m.group(4))] = {
            "id": m.group(1),
            "act": int(m.group(5)),
            "end_act": int(m.group(6)),
            "age": int(m.group(7)),
            "anim_ticks": int(m.group(8)),
            "mp_cost": int(m.group(9)),
            "hits": int(m.group(10)),
            "waves": int(m.group(11)),
            "cmd_grabs": int(m.group(12)),
            "drg": int(m.group(13)),
            "dx": int(m.group(14)),
        }

    # Validate each expected base & dragon slot from fighters/<id>.json
    for kind, specs, act_base in (
        ("base", cfg.get("base_specials", []), 24),
        ("dragon", cfg.get("dragon_specials", []), 30),
    ):
        for idx, sp in enumerate(specs):
            key = (kind, idx, sp["short_name"])
            if key not in seen_slots:
                continue  # already reported in missing
            ent = enters.get(key)
            ex = exits.get(key)
            exp_act = act_base + idx
            exp_cost = int(sp.get("cost_mp", 0))
            tmpl = sp.get("template", "")
            if not ent:
                errs.append(f"slot {key} never entered actual action {exp_act}")
                continue
            if ent["act"] != exp_act:
                errs.append(f"slot {key} wrong act={ent['act']} != {exp_act}")
            if (ent["mp_before"] - ent["mp_after"]) != exp_cost:
                errs.append(f"slot {key} mp_cost={ent['mp_before'] - ent['mp_after']} != {exp_cost}")
            if ent["anim_ticks"] <= 0:
                errs.append(f"slot {key} invalid animTicks={ent['anim_ticks']}")
            if not ex:
                errs.append(f"slot {key} never exited cleanly")
                continue
            if ex["end_act"] not in (0, 1, 2):
                errs.append(f"slot {key} exited to non-locomotion endAct={ex['end_act']}")
            if ex["age"] < 1:
                errs.append(f"slot {key} zero active duration age={ex['age']}")
            if tmpl in ("projectile", "beam") and ex["waves"] <= 0:
                errs.append(f"slot {key} ({tmpl}) spawned 0 waves")
            if tmpl == "dragon_transform" and ex["drg"] != 1:
                errs.append(f"slot {key} (dragon_transform) did not set dragonForm=1")

    # Verify actual executed special count >= expected total slots (J:1708 counter, not just CAST requests)
    if pass_m:
        sp_m = re.search(r"specials=(\d+)", pass_m.group(2))
        if not sp_m or int(sp_m.group(1)) < len(exp_set):
            errs.append(f"executed specials={sp_m.group(1) if sp_m else 'N/A'} < expected {len(exp_set)}")
        op_m = re.search(r"origPort=0x([0-9A-Fa-f]+)", pass_m.group(2))
        if not op_m or op_m.group(1).upper() != "0020":
            errs.append(f"origPort not cleared: {op_m.group(0) if op_m else 'missing'}")

    return (len(errs) == 0), errs


def write_movie(out: Path, name: str, extra: List[Tuple[int, str]]) -> Path:
    p = out / f"{name}.txt"
    p.write_text("\n".join(f"{f} {m} 0000" for f, m in COMMON_MOVIE_HEAD + extra) + "\n", encoding="utf-8")
    return p


def check_f04_f05_movies(out: Path, rom: Path) -> Tuple[bool, List[str]]:
    dd = "jimmy_dd,free_play,skip_intro"
    errs: List[str] = []

    def run_state(nm: str, mv: Path, fr: int):
        sp = out / f"{nm}.state"
        rel = os.path.relpath(sp, REPO).replace("\\", "/")
        rc, _ = run_dino(out, nm, rom, fr, dd, ["--movie", str(mv), "--state-save", f"{fr}:{rel}"])
        return rc, parse_jimmy_state(sp)

    # F04: Jimmy Dragon Form idle vs mid-jump expiry
    m_idle = write_movie(out, "f04_idle", [(211, "0010"), (212, "0000"), (1120, "01D0"), (1121, "0000")])
    m_jump = write_movie(out, "f04_jump", [(211, "0010"), (212, "0000"), (1120, "01D0"), (1121, "0000"), (2040, "0020"), (2041, "0000")])
    rc1, s_i1200 = run_state("f04_idle_1200", m_idle, 1200)
    rc2, s_i2100 = run_state("f04_idle_2100", m_idle, 2100)
    rc3, s_j2100 = run_state("f04_jump_2100", m_jump, 2100)
    rc4, s_j2400 = run_state("f04_jump_2400", m_jump, 2400)
    print(f"  [F04] idle@1200={s_i1200 and (s_i1200['dragonForm'], s_i1200['dragonTimer'])} idle@2100={s_i2100 and (s_i2100['dragonForm'], s_i2100['dragonTimer'])} jump@2100={s_j2100 and (s_j2100['dragonForm'], s_j2100['dragonTimer'], s_j2100['action'])} jump@2400={s_j2400 and (s_j2400['dragonForm'], s_j2400['dragonTimer'], s_j2400['action'])}")
    if not (s_i1200 and s_i1200["dragonForm"] == 1 and s_i1200["dragonTimer"] > 0):
        errs.append("F04: Jimmy did not enter Dragon Form at f=1200")
    if not (s_i2100 and s_i2100["dragonForm"] == 0 and s_i2100["dragonTimer"] == 0):
        errs.append("F04: Jimmy idle did not exit Dragon Form by f=2100")
    if not (s_j2100 and s_j2100["dragonForm"] == 0 and s_j2100["dragonTimer"] == 0):
        errs.append(f"F04: Jimmy mid-jump stuck in Dragon Form at f=2100: {s_j2100}")
    if not (s_j2400 and s_j2400["dragonForm"] == 0 and s_j2400["dragonTimer"] == 0):
        errs.append(f"F04: Jimmy mid-jump stuck in Dragon Form at f=2400: {s_j2400}")

    # F05: 214+P vs 63214+P (Abobo & Burnov, right + left mirror!)
    m_abo_214 = write_movie(out, "f05_abobo_214", [(211,"0001"),(212,"0000"),(217,"0001"),(218,"0000"),(223,"0010"),(224,"0000"),(1120,"0004"),(1121,"0006"),(1122,"0012"),(1123,"0000")])
    m_abo_63214 = write_movie(out, "f05_abobo_63214", [(211,"0001"),(212,"0000"),(217,"0001"),(218,"0000"),(223,"0010"),(224,"0000"),(1118,"0001"),(1119,"0005"),(1120,"0004"),(1121,"0006"),(1122,"0012"),(1123,"0000")])
    m_abo_gh = write_movie(out, "f05_abobo_gh", [(211,"0001"),(212,"0000"),(217,"0001"),(218,"0000"),(223,"0010"),(224,"0000"),(1119,"2000"),(1120,"0000"),(1122,"4000"),(1123,"0000")])
    m_bur_214 = write_movie(out, "f05_burnov_214", [(211,"0004"),(212,"0000"),(217,"0001"),(218,"0000"),(223,"0001"),(224,"0000"),(229,"0010"),(230,"0000"),(1135,"0004"),(1136,"0006"),(1137,"0012"),(1138,"0000")])
    # Left-facing mirrors (first hold Left 0002 to face left, then mirrored 214=Down(4),DownRight(5),Right(1)+P(10) vs 63214=Left(2),DL(6),D(4),DR(5),R(1)+P(10))
    m_abo_214_L = write_movie(out, "f05_abobo_214_L", [(211,"0001"),(212,"0000"),(217,"0001"),(218,"0000"),(223,"0010"),(224,"0000"),(1100,"0002"),(1102,"0000"),(1120,"0004"),(1121,"0005"),(1122,"0011"),(1123,"0000")])
    m_abo_63214_L = write_movie(out, "f05_abobo_63214_L", [(211,"0001"),(212,"0000"),(217,"0001"),(218,"0000"),(223,"0010"),(224,"0000"),(1100,"0002"),(1102,"0000"),(1118,"0002"),(1119,"0006"),(1120,"0004"),(1121,"0005"),(1122,"0011"),(1123,"0000")])

    # Action IDs: kActSpec0 = 24, kActSpec1 = 25, kActSpec2 = 26, kActSpec3 = 27
    # Abobo: spec0=HAMMER(24), spec1=BULL(25, 214+P), spec2=SWING(26, 63214+P)
    # Burnov: spec0=NITRO(24), spec1=CANNON(25, 214+P), spec2=BELLY(26), spec3=HELLDV(27, 63214+P)
    f05_cases = [
        ("f05_abobo_214", m_abo_214, 1125, 3, 25, 1),
        ("f05_abobo_63214", m_abo_63214, 1125, 3, 26, 1),
        ("f05_abobo_gh", m_abo_gh, 1125, 3, 25, 1),
        ("f05_burnov_214", m_bur_214, 1140, 9, 25, 1),
        ("f05_abobo_214_L", m_abo_214_L, 1125, 3, 25, 0),
        ("f05_abobo_63214_L", m_abo_63214_L, 1125, 3, 26, 0),
    ]
    for nm, mv, fr, exp_fid, exp_act, exp_fac in f05_cases:
        rc, st = run_state(nm, mv, fr)
        print(f"  [F05] {nm:18s}: fid={st and st['fighterId']} act={st and st['action']}(exp {exp_act}) fac={st and st['facing']}(exp {exp_fac})")
        if not st or st["fighterId"] != exp_fid or st["action"] != exp_act or st["facing"] != exp_fac:
            errs.append(f"F05 {nm}: got fid={st and st['fighterId']} act={st and st['action']} fac={st and st['facing']}, expected ({exp_fid}, {exp_act}, {exp_fac})")

    return (len(errs) == 0), errs


def check_f06_determinism(out: Path, rom: Path, frames: int = 1800) -> Tuple[bool, List[str]]:
    dd = "jimmy_dd,free_play,skip_intro"
    base = "free_play,skip_intro"
    errs: List[str] = []
    inp = out / "f06_input.txt"

    run_dino(out, "dd_straight", rom, frames, dd, ["--auto", "11:0:4"])
    rc_rb, log_rb = run_dino(out, "dd_rollback", rom, frames, dd, ["--auto", "11:0:4", "--rollback-test", "9"])
    rc_ea, log_ea = run_dino(out, "dd_early", rom, frames, dd, ["--auto", "11:0:4", "--early-test"])
    run_dino(out, "dd_record", rom, frames, dd, ["--auto", "11:0:4", "--record", str(inp)])
    run_dino(out, "dd_replay", rom, frames, dd, ["--movie", str(inp)])
    run_dino(out, "dd_ahead", rom, frames, f"{dd},run_ahead=3", ["--movie", str(inp)])

    run_dino(out, "off_straight", rom, frames, base, ["--auto", "11:0:4"])
    run_dino(out, "off_rollback", rom, frames, base, ["--auto", "11:0:4", "--rollback-test", "9"])
    run_dino(out, "off_early", rom, frames, base, ["--auto", "11:0:4", "--early-test"])
    run_dino(out, "off_replay", rom, frames, base, ["--movie", str(inp)])
    run_dino(out, "off_ahead", rom, frames, f"{base},run_ahead=3", ["--movie", str(inp)])

    # Check non-zero actual rollbacks & early reruns!
    rb_m = re.search(r"(\d+) rollbacks, (\d+) frames run again", log_rb)
    ea_m = re.search(r"early frame: (\d+) frames run again", log_ea)
    if not rb_m or int(rb_m.group(1)) == 0 or int(rb_m.group(2)) == 0:
        errs.append("F06: rollback test recorded 0 rollbacks/reruns!")
    if not ea_m or int(ea_m.group(1)) == 0:
        errs.append("F06: early test recorded 0 reruns!")

    pairs = [
        ("DD straight vs rollback", "dd_straight", "dd_rollback"),
        ("DD straight vs early   ", "dd_straight", "dd_early"),
        ("DD replay   vs ahead   ", "dd_replay", "dd_ahead"),
        ("OFF straight vs rollback", "off_straight", "off_rollback"),
        ("OFF straight vs early  ", "off_straight", "off_early"),
        ("OFF replay   vs ahead  ", "off_replay", "off_ahead"),
    ]
    for lbl, a, b in pairs:
        la = (out / f"{a}.hash").read_text(encoding="utf-8").splitlines()
        lb = (out / f"{b}.hash").read_text(encoding="utf-8").splitlines()
        diffs = [i + 1 for i, (x, y) in enumerate(zip(la, lb)) if x != y]
        print(f"  [F06] {lbl}: lines={len(la)}/{len(lb)} first_diff={diffs[0] if diffs else None} diff_count={len(diffs)}")
        if len(la) != frames or len(lb) != frames or diffs:
            errs.append(f"F06 {lbl}: lines={len(la)}/{len(lb)} first_diff={diffs[0] if diffs else None} diffs={len(diffs)}")

    return (len(errs) == 0), errs


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--rom", type=Path, default=DEFAULT_ROM)
    ap.add_argument("--mode", choices=["negative", "f04_f05", "f06", "roster", "all"], default="all")
    ap.add_argument("--f06-frames", type=int, default=1800)
    ap.add_argument("--out-dir", type=Path, default=None)
    args = ap.parse_args()

    out = args.out_dir or Path(tempfile.mkdtemp(prefix="dd_verify_"))
    out.mkdir(parents=True, exist_ok=True)
    roster = load_expected_roster()
    all_ok = True

    if args.mode in ("negative", "all"):
        print("=== F01 NEGATIVE CHECKS (verifier MUST fail closed on invalid ID & missing slot) ===")
        rc_inv, log_inv = run_dino(out, "neg_invalid", args.rom, 300, "jimmy_dd,free_play,skip_intro", extra_env={"CPS2RECOMP_ROSTER_TEST": "invalid"})
        ok_inv, errs_inv = verify_roster_log("invalid", rc_inv, log_inv, roster)
        print(f"  [NEG] invalid ID -> verifier_pass={ok_inv} (must be False) errs={errs_inv}")
        if ok_inv:
            print("  [FAIL] Verifier accepted invalid fighter ID!")
            all_ok = False

        # Run jimmy and simulate missing last slot masked by duplicate first slot
        rc_j, log_j = run_dino(out, "neg_jimmy_drop", args.rom, 2400, "jimmy_dd,free_play,skip_intro", extra_env={"CPS2RECOMP_ROSTER_TEST": "jimmy"})
        ok_drop, errs_drop = verify_roster_log("jimmy", rc_j, log_j, roster, drop_last_slot_sim=True)
        print(f"  [NEG] drop-last-slot+dup -> verifier_pass={ok_drop} (must be False) errs={errs_drop}")
        if ok_drop:
            print("  [FAIL] Verifier failed to catch missing last slot masked by duplicate!")
            all_ok = False

    if args.mode in ("f04_f05", "all"):
        print("\n=== F04 & F05 PLAIN-INPUT MOVIE CHECKS ===")
        ok_45, errs_45 = check_f04_f05_movies(out, args.rom)
        if not ok_45:
            for e in errs_45:
                print("  [FAIL]", e)
            all_ok = False

    if args.mode in ("f06", "all"):
        print(f"\n=== F06 ROLLBACK / RUN-AHEAD / EARLY-FRAME CHECKS ({args.f06_frames}f) ===")
        ok_6, errs_6 = check_f06_determinism(out, args.rom, frames=args.f06_frames)
        if not ok_6:
            for e in errs_6:
                print("  [FAIL]", e)
            all_ok = False

    if args.mode in ("roster", "all"):
        print("\n=== F01 FULL 12-FIGHTER 77-SLOT STRICT AUDIT ===")
        for fid in sorted(roster.keys()):
            rc, log = run_dino(out, f"roster_{fid}", args.rom, 2400, "jimmy_dd,free_play,skip_intro", extra_env={"CPS2RECOMP_ROSTER_TEST": fid})
            ok, errs = verify_roster_log(fid, rc, log, roster)
            print(f"  [ROSTER] {fid:9s}: ok={ok} rc={rc} errs={errs}")
            if not ok:
                all_ok = False

    print(f"\nOVERALL_PASS={all_ok} out={out}")
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
