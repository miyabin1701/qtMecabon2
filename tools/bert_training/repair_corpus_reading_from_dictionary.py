from __future__ import annotations

import argparse
import csv
import shutil
from datetime import datetime
from pathlib import Path


def read_csv_row(path: Path, line_no: int) -> list[str]:
    with path.open("r", encoding="utf-8-sig", newline="") as stream:
        for current, value in enumerate(csv.reader(stream), 1):
            if current == line_no:
                return value
    raise ValueError(f"line not found: {path}:{line_no}")


def backup(path: Path, stamp: str) -> Path:
    destination = path.with_name(f"{path.name}.bak_reading_safety_{stamp}")
    serial = 1
    while destination.exists():
        destination = path.with_name(f"{path.name}.bak_reading_safety_{stamp}_{serial}")
        serial += 1
    shutil.copy2(path, destination)
    return destination


def read_text_preserving_newlines(path: Path) -> tuple[str, bool]:
    raw = path.read_bytes()
    has_bom = raw.startswith(b"\xef\xbb\xbf")
    payload = raw[3:] if has_bom else raw
    return payload.decode("utf-8"), has_bom


def write_text_preserving_newlines(path: Path, text: str, has_bom: bool) -> None:
    payload = text.encode("utf-8")
    path.write_bytes((b"\xef\xbb\xbf" if has_bom else b"") + payload)


def disable_dictionary_entry(path: Path, line_no: int, expected_surface: str,
                             expected_reading: str, stamp: str) -> None:
    text, has_bom = read_text_preserving_newlines(path)
    lines = text.splitlines(keepends=True)
    if not 1 <= line_no <= len(lines):
        raise ValueError(f"line not found: {path}:{line_no}")
    raw = lines[line_no - 1].rstrip("\r\n")
    parsed = next(csv.reader([raw]))
    if len(parsed) < 12 or parsed[0] != expected_surface or parsed[11] != expected_reading:
        raise ValueError(f"unexpected dictionary row: {path}:{line_no}: {raw}")
    backup(path, stamp)
    newline = "\r\n" if lines[line_no - 1].endswith("\r\n") else "\n"
    lines[line_no - 1] = "x" + raw + newline
    write_text_preserving_newlines(path, "".join(lines), has_bom)

    removed = path.with_name(path.name + ".removed")
    if removed.exists():
        backup(removed, stamp)
        existing, removed_has_bom = read_text_preserving_newlines(removed)
    else:
        existing = ""
        removed_has_bom = False
    record = f"# reading_safety {stamp} disabled {path.name}:{line_no}\n{raw}\n"
    write_text_preserving_newlines(removed, existing + record, removed_has_bom)


def replace_corpus_tokens(path: Path, surface: str, old_reading: str,
                          dictionary_row: list[str], expected_count: int,
                          stamp: str, prev: str | None = None,
                          prev2: str | None = None,
                          allow_pos_change: bool = False,
                          apply: bool = True) -> int:
    if len(dictionary_row) < 13 or dictionary_row[0] != surface:
        raise ValueError("canonical dictionary row is invalid")
    canonical_feature = ",".join(dictionary_row[4:])
    text, has_bom = read_text_preserving_newlines(path)
    lines = text.splitlines(keepends=True)
    replacements = 0
    previous_surfaces: list[str] = []
    for index, line in enumerate(lines):
        raw = line.rstrip("\r\n")
        if raw == "EOS":
            previous_surfaces = []
            continue
        current_surface = raw.split("\t", 1)[0]
        if not raw.startswith(surface + "\t"):
            previous_surfaces.append(current_surface)
            previous_surfaces = previous_surfaces[-2:]
            continue
        feature = raw.split("\t", 1)[1].split(",")
        if len(feature) < 8 or feature[7] != old_reading:
            previous_surfaces.append(current_surface)
            previous_surfaces = previous_surfaces[-2:]
            continue
        if prev is not None and (not previous_surfaces or previous_surfaces[-1] != prev):
            previous_surfaces.append(current_surface)
            previous_surfaces = previous_surfaces[-2:]
            continue
        if prev2 is not None and (len(previous_surfaces) < 2 or previous_surfaces[-2] != prev2):
            previous_surfaces.append(current_surface)
            previous_surfaces = previous_surfaces[-2:]
            continue
        if not allow_pos_change and tuple(feature[:4]) != tuple(dictionary_row[4:8]):
            previous_surfaces.append(current_surface)
            previous_surfaces = previous_surfaces[-2:]
            continue
        newline = "\r\n" if line.endswith("\r\n") else "\n"
        lines[index] = surface + "\t" + canonical_feature + newline
        replacements += 1
        previous_surfaces.append(current_surface)
        previous_surfaces = previous_surfaces[-2:]
    if replacements != expected_count:
        raise ValueError(f"replacement count mismatch: expected={expected_count} actual={replacements}")
    if not apply:
        return replacements
    backup(path, stamp)
    write_text_preserving_newlines(path, "".join(lines), has_bom)
    return replacements


def main() -> None:
    parser = argparse.ArgumentParser(description="汚染読みを辞書の正規N-bestトークンへ安全に置換")
    parser.add_argument("--seed-dir", type=Path, required=True)
    parser.add_argument("--surface", required=True)
    parser.add_argument("--old-reading", required=True)
    parser.add_argument("--new-reading", required=True)
    parser.add_argument("--canonical-csv", required=True)
    parser.add_argument("--canonical-line", type=int, required=True)
    parser.add_argument("--disable-csv")
    parser.add_argument("--disable-line", type=int)
    parser.add_argument("--corpus", required=True)
    parser.add_argument("--expected-count", type=int, required=True)
    parser.add_argument("--prev")
    parser.add_argument("--prev2")
    parser.add_argument("--allow-pos-change", action="store_true")
    args = parser.parse_args()

    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    canonical_path = args.seed_dir / args.canonical_csv
    canonical = read_csv_row(canonical_path, args.canonical_line)
    if canonical[0] != args.surface or canonical[11] != args.new_reading:
        raise ValueError(f"canonical row mismatch: {canonical_path}:{args.canonical_line}")

    if bool(args.disable_csv) != bool(args.disable_line):
        raise ValueError("--disable-csv and --disable-line must be specified together")
    corpus_path = args.seed_dir / args.corpus
    replace_corpus_tokens(corpus_path, args.surface, args.old_reading,
                          canonical, args.expected_count, stamp,
                          args.prev, args.prev2, args.allow_pos_change, apply=False)
    if args.disable_csv:
        disable_dictionary_entry(args.seed_dir / args.disable_csv, args.disable_line,
                                 args.surface, args.old_reading, stamp)
    count = replace_corpus_tokens(corpus_path, args.surface,
                                  args.old_reading, canonical, args.expected_count, stamp,
                                  args.prev, args.prev2, args.allow_pos_change)
    disabled = f"{args.disable_csv}:{args.disable_line}" if args.disable_csv else "none"
    print(f"disabled={disabled} replaced={count} backup_stamp={stamp}")


if __name__ == "__main__":
    main()
