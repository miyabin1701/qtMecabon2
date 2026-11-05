#!/usr/bin/env python3
"""Snapshot MeCab tokens and reject changes outside explicitly allowed surfaces."""

from __future__ import annotations

import argparse
import csv
import json
import subprocess
from difflib import SequenceMatcher
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_RELEASE = ROOT / "dist" / "qtMecabon2_public_release_test_20260903"
DEFAULT_CASES = Path(__file__).with_name("cases.tsv")


def load_cases(path: Path) -> list[dict[str, str]]:
    with path.open(encoding="utf-8", newline="") as stream:
        return list(csv.DictReader(stream, delimiter="\t"))


def run_mecab(release: Path, texts: list[str], user_dic: Path | None = None) -> list[list[dict[str, str]]]:
    dicdir = release / "work" / "final"
    command = [str(release / "mecab.exe"), "-r", str(dicdir / "dicrc"), "-d", str(dicdir)]
    if user_dic is not None:
        command.extend(("-u", str(user_dic)))
    result = subprocess.run(command, input=("\n".join(texts) + "\n").encode("utf-8"),
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
    if result.returncode:
        raise RuntimeError(result.stderr.decode("utf-8", errors="replace"))
    blocks: list[list[dict[str, str]]] = []
    current: list[dict[str, str]] = []
    for line in result.stdout.decode("utf-8").splitlines():
        if line == "EOS":
            blocks.append(current)
            current = []
            continue
        if "\t" not in line:
            continue
        surface, feature = line.split("\t", 1)
        fields = feature.split(",")
        reading = fields[7] if len(fields) > 7 and fields[7] != "*" else surface
        pronunciation = fields[8] if len(fields) > 8 and fields[8] != "*" else reading
        current.append({"surface": surface, "reading": reading,
                        "pronunciation": pronunciation, "feature": feature})
    if len(blocks) != len(texts):
        raise RuntimeError(f"MeCab returned {len(blocks)} blocks for {len(texts)} cases")
    return blocks


def token_key(token: dict[str, str]) -> tuple[str, str, str]:
    return token["surface"], token["reading"], token["feature"]


def changed_text(tokens: list[dict[str, str]], start: int, end: int) -> str:
    return "".join(token["surface"] for token in tokens[start:end])


def compare_case(before: list[dict[str, str]], after: list[dict[str, str]], allowed: str) -> list[str]:
    matcher = SequenceMatcher(a=[token_key(x) for x in before],
                              b=[token_key(x) for x in after], autojunk=False)
    errors: list[str] = []
    for tag, i1, i2, j1, j2 in matcher.get_opcodes():
        if tag == "equal":
            continue
        old_text = changed_text(before, i1, i2)
        new_text = changed_text(after, j1, j2)
        if old_text != allowed or new_text != allowed:
            errors.append(f"unapproved {tag}: before={old_text!r} after={new_text!r}")
    return errors


def surface_readings(tokens: list[dict[str, str]], surface: str) -> list[str]:
    readings: list[str] = []
    for start in range(len(tokens)):
        text = ""
        reading = ""
        for token in tokens[start:]:
            text += token["surface"]
            reading += token["reading"]
            if text == surface:
                readings.append(reading)
                break
            if not surface.startswith(text):
                break
    return readings


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("snapshot", "compare"))
    parser.add_argument("--release", type=Path, default=DEFAULT_RELEASE)
    parser.add_argument("--cases", type=Path, default=DEFAULT_CASES)
    parser.add_argument("--baseline", type=Path, default=Path(__file__).with_name("baseline.json"))
    parser.add_argument("--user-dic", type=Path)
    parser.add_argument("--verify-ids", help="comma-separated cases whose expected reading must pass")
    args = parser.parse_args()
    cases = load_cases(args.cases)
    tokens = run_mecab(args.release, [case["text"] for case in cases], args.user_dic)
    current = [{**case, "tokens": block} for case, block in zip(cases, tokens)]
    if args.mode == "snapshot":
        args.baseline.write_text(json.dumps(current, ensure_ascii=False, indent=2), encoding="utf-8")
        print(f"snapshot: {len(current)} cases -> {args.baseline}")
        return 0
    baseline = json.loads(args.baseline.read_text(encoding="utf-8"))
    old_by_id = {item["id"]: item for item in baseline}
    failures: list[str] = []
    changed = 0
    verify_ids = set(args.verify_ids.split(",")) if args.verify_ids else {item["id"] for item in current}
    for item in current:
        old = old_by_id.get(item["id"])
        if old is None:
            failures.append(f"{item['id']}: missing baseline")
            continue
        errors = compare_case(old["tokens"], item["tokens"], item["allow_surface"])
        actual_readings = surface_readings(item["tokens"], item["allow_surface"])
        if item["id"] in verify_ids and item["expected_reading"] not in actual_readings:
            errors.append(f"wrong target reading: expected={item['expected_reading']!r} actual={actual_readings!r}")
        if [token_key(x) for x in old["tokens"]] != [token_key(x) for x in item["tokens"]]:
            changed += 1
        failures.extend(f"{item['id']}: {error}" for error in errors)
    if failures:
        print("FAILED")
        print("\n".join(failures))
        return 1
    print(f"PASS: {len(current)} cases, {changed} allowed changes, no outside changes")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
