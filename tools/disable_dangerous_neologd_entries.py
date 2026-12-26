#!/usr/bin/env python3
"""Prefix dangerous NEologd CSV entries with ``x`` to disable them.

Targets both the official ill-formed-words list and mixed kanji/kana noun
variants whose surface ends like a Japanese particle.  The latter can steal
normal verb/adjective + particle sequences through longest-token matching.
"""

from __future__ import annotations

import argparse
import csv
from pathlib import Path


PARTICLE_ENDINGS = ("に", "を", "が", "へ", "と", "で", "の", "は", "も")

# Reading-like katakana was accidentally mixed into these surfaces.  Keep the
# legitimate kanji entry (for example, 薄様=ウスヨウ) and disable only the
# malformed surface that can steal a suffix from names such as ボニファティウス様.
KNOWN_BAD_SURFACE_BASES = {
    ("ウス様", "薄様"),
}


def stable_key(row: list[str]) -> tuple[str, ...] | None:
    if len(row) < 12:
        return None
    # Pronunciation is omitted because the 13-to-15 field converter may turn
    # it into OpenJTalk long-vowel notation.
    return (row[0], *row[4:12])


def has_char_between(text: str, start: int, end: int) -> bool:
    return any(start <= ord(ch) <= end for ch in text)


def is_particle_collision(row: list[str]) -> bool:
    if len(row) < 12 or row[4] != "名詞":
        return False
    surface, base = row[0], row[10]
    if surface == base or base == "*" or surface.startswith(("x", "#", ";")):
        return False
    return (
        surface.endswith(PARTICLE_ENDINGS)
        and has_char_between(surface, 0x3041, 0x3096)  # hiragana
        and has_char_between(surface, 0x4E00, 0x9FFF)  # kanji
        and has_char_between(base, 0x4E00, 0x9FFF)
    )


def is_known_bad_surface(row: list[str]) -> bool:
    return len(row) >= 11 and (row[0], row[10]) in KNOWN_BAD_SURFACE_BASES


def load_ill_formed_keys(path: Path) -> set[tuple[str, ...]]:
    keys: set[tuple[str, ...]] = set()
    with path.open("r", encoding="utf-8", newline="") as handle:
        for row in csv.reader(handle):
            key = stable_key(row)
            if key:
                keys.add(key)
    return keys


def disable_file(path: Path, ill_formed: set[tuple[str, ...]]) -> tuple[int, int, int, int]:
    temp = path.with_suffix(path.suffix + ".danger_tmp")
    ill_count = collision_count = known_bad_count = already_disabled = 0
    with path.open("r", encoding="utf-8", errors="replace", newline="") as src, temp.open(
        "w", encoding="utf-8", newline=""
    ) as dst:
        for line in src:
            bare = line.rstrip("\r\n")
            ending = line[len(bare) :]
            row = next(csv.reader([bare]), [])
            disabled = bool(row and row[0].startswith("x"))
            check_row = row.copy()
            if disabled:
                check_row[0] = check_row[0][1:]
            key = stable_key(check_row)
            from_ill = key in ill_formed if key else False
            collision = is_particle_collision(check_row)
            known_bad = is_known_bad_surface(check_row)
            if from_ill or collision or known_bad:
                if disabled:
                    already_disabled += 1
                else:
                    bare = "x" + bare
                    if from_ill:
                        ill_count += 1
                    if collision:
                        collision_count += 1
                    if known_bad:
                        known_bad_count += 1
            dst.write(bare + ending)
    temp.replace(path)
    return ill_count, collision_count, known_bad_count, already_disabled


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--ill-formed", required=True, type=Path)
    parser.add_argument("csv", nargs="+", type=Path)
    args = parser.parse_args()
    keys = load_ill_formed_keys(args.ill_formed)
    print(f"official_ill_formed_keys={len(keys)}")
    for path in args.csv:
        counts = disable_file(path, keys)
        print(
            f"{path}: ill_formed={counts[0]} collision={counts[1]} "
            f"known_bad={counts[2]} already_x={counts[3]}"
        )


if __name__ == "__main__":
    main()
