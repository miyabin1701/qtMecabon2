#!/usr/bin/env python3
"""Run a repeatable JSUT text/kana regression against a MeCab dictionary."""

from __future__ import annotations

import argparse
import csv
import datetime as dt
import difflib
import json
import sqlite3
import subprocess
from pathlib import Path

try:
    import yaml
except ImportError as exc:
    raise SystemExit("PyYAML is required: python -m pip install PyYAML") from exc


DEFAULT_JSUT = Path(r"R:\jsut-label\jsut-label-master")
DEFAULT_RELEASE = Path(r"D:\Mytool\qt\qtMecabon2\dist\qtMecabon2_public_release_test_20260903")
IGNORED = set(" \t\r\n、。，．・！？!?…‥「」『』（）()［］[]【】〈〉《》“”‘’\"':：;；")

VOWEL = {}
for chars, vowel in (
    ("あかがさざただなはばぱまゃやらゎわ", "a"),
    ("いきぎしじちぢにひびぴみりゐ", "i"),
    ("うくぐすずつづぬふぶぷむゅゆるゔ", "u"),
    ("えけげせぜてでねへべぺめれゑ", "e"),
    ("おこごそぞとどのほぼぽもょよろを", "o"),
):
    VOWEL.update({ch: vowel for ch in chars})


def kata_to_hira(text: str) -> str:
    return "".join(chr(ord(ch) - 0x60) if 0x30A1 <= ord(ch) <= 0x30F6 else ch for ch in text)


def normalize_reading(text: str) -> str:
    source = kata_to_hira(text).lower()
    # kana_level0 and MeCab's pronunciation field are already phonetic strings.
    # Do not fold vowel sequences here: without word boundaries, valid sequences
    # such as "のおーきさ" and "ている" would be damaged.
    return "".join(ch for ch in source if ch not in IGNORED)


def target_reading_variants(text: str) -> set[str]:
    """Return safe spelling variants for one MeCab token's pronunciation."""
    plain = normalize_reading(text)
    folded, prev_vowel = [], None
    for ch in plain:
        cur_vowel = VOWEL.get(ch)
        makes_long = (
            ch == "い" and prev_vowel in {"i", "e"}
            or ch == "う" and prev_vowel in {"u", "o"}
            or (ch in "あいうえお" and cur_vowel == prev_vowel)
        )
        folded.append("ー" if makes_long else ch)
        if ch != "ー":
            prev_vowel = cur_vowel
    return {plain, "".join(folded)}


def is_kana(text: str) -> bool:
    return bool(text) and all(
        0x3040 <= ord(ch) <= 0x30FF or ch in {"ー", "・", "ヽ", "ヾ"} for ch in text
    )


def edit_distance(a: str, b: str) -> int:
    if len(a) < len(b):
        a, b = b, a
    prev = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        cur = [i]
        for j, cb in enumerate(b, 1):
            cur.append(min(cur[-1] + 1, prev[j] + 1, prev[j - 1] + (ca != cb)))
        prev = cur
    return prev[-1]


def compact_diff(expected: str, actual: str) -> str:
    parts = []
    for op, i1, i2, j1, j2 in difflib.SequenceMatcher(None, expected, actual).get_opcodes():
        if op != "equal":
            parts.append(f"{op}:{expected[i1:i2]}>{actual[j1:j2]}")
    return " | ".join(parts)


def load_jsut(path: Path, surface: str | None, limit: int | None):
    raw = yaml.safe_load(path.read_text(encoding="utf-8"))
    rows = []
    for sample_id, item in raw.items():
        text, expected = item.get("text_level0", ""), item.get("kana_level0", "")
        if not text or not expected or (surface and surface not in text):
            continue
        rows.append((sample_id, text, expected, item.get("comment", "")))
        if limit and len(rows) >= limit:
            break
    return rows


def parse_mecab_block(lines: list[str]):
    tokens, unknown = [], []
    for line in lines:
        if not line or "\t" not in line:
            continue
        surface, feature = line.split("\t", 1)
        fields = feature.rstrip("\r").split(",")
        if len(fields) > 8 and fields[8] not in ("", "*"):
            value = fields[8]
        elif len(fields) > 7 and fields[7] not in ("", "*"):
            value = fields[7]
        else:
            value = surface
            if not all(ch in IGNORED for ch in surface) and not is_kana(surface):
                unknown.append(surface)
        tokens.append((surface, value, feature.rstrip("\r")))
    return "".join(v for _, v, _ in tokens), unknown, tokens


def run_mecab(exe: Path, dicdir: Path, sentences: list[str]):
    cmd = [str(exe), "-r", str(dicdir / "dicrc"), "-d", str(dicdir)]
    proc = subprocess.run(cmd, input=("\n".join(sentences) + "\n").encode("utf-8"),
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
    if proc.returncode:
        raise RuntimeError(proc.stderr.decode("utf-8", errors="replace"))
    blocks, current = [], []
    for line in proc.stdout.decode("utf-8").splitlines():
        if line.rstrip("\r") == "EOS":
            blocks.append(current)
            current = []
        else:
            current.append(line)
    if len(blocks) != len(sentences):
        raise RuntimeError(f"MeCab returned {len(blocks)} blocks for {len(sentences)} sentences")
    return [parse_mecab_block(block) for block in blocks]


def init_db(con: sqlite3.Connection):
    con.executescript("""
    CREATE TABLE IF NOT EXISTS runs(
      id INTEGER PRIMARY KEY, created_at TEXT NOT NULL, jsut_path TEXT NOT NULL,
      dic_path TEXT NOT NULL, surface_filter TEXT, total INTEGER NOT NULL,
      exact INTEGER NOT NULL, edit_total INTEGER NOT NULL, expected_chars INTEGER NOT NULL);
    CREATE TABLE IF NOT EXISTS results(
      run_id INTEGER NOT NULL, sample_id TEXT NOT NULL, source_text TEXT NOT NULL,
      expected TEXT NOT NULL, actual TEXT NOT NULL, expected_norm TEXT NOT NULL,
      actual_norm TEXT NOT NULL, edit_distance INTEGER NOT NULL, exact INTEGER NOT NULL,
      unknown_json TEXT NOT NULL, diff TEXT NOT NULL, comment TEXT,
      PRIMARY KEY(run_id,sample_id), FOREIGN KEY(run_id) REFERENCES runs(id));
    """)
    columns = {row[1] for row in con.execute("PRAGMA table_info(results)")}
    if "target_json" not in columns:
        con.execute("ALTER TABLE results ADD COLUMN target_json TEXT NOT NULL DEFAULT '[]'")
    if "target_mismatch" not in columns:
        con.execute("ALTER TABLE results ADD COLUMN target_mismatch INTEGER NOT NULL DEFAULT 0")


def write_report(outdir: Path, run_id: int, results: list[dict], previous: dict[str, tuple]):
    report = outdir / f"jsut_regression_{run_id}.tsv"
    fields = ["sample_id", "source_text", "target_check", "target_tokens", "expected", "actual",
              "edit_distance", "change", "unknown", "diff", "comment"]
    with report.open("w", encoding="utf-8-sig", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=fields, delimiter="\t", extrasaction="ignore")
        writer.writeheader()
        for item in sorted(results, key=lambda x: (-x["edit_distance"], x["sample_id"])):
            if item["exact"]:
                continue
            prev = previous.get(item["sample_id"])
            if prev is None:
                change = "new"
            elif prev == (item["actual_norm"], item["edit_distance"]):
                change = "unchanged"
            elif item["edit_distance"] < prev[1]:
                change = "improved"
            else:
                change = "regressed"
            row = dict(item)
            row.update(change=change, unknown=",".join(item["unknown"]),
                       target_tokens=",".join(item["target_tokens"]),
                       target_check="mismatch_candidate" if item["target_mismatch"] else "likely_correct")
            writer.writerow(row)
    return report


FEEDBACK_FIELDS = [
    "確認", "対応先", "正解読み", "適用条件", "作業メモ",
    "対象", "ID", "候補種別", "自動提案", "原文", "対象形態素",
    "JSUT正解読み", "現在読み", "差分", "未知語", "前回比", "run_id",
]
FEEDBACK_MANUAL_FIELDS = ("確認", "対応先", "正解読み", "適用条件", "作業メモ")


def result_change(item: dict, previous: dict[str, tuple]) -> str:
    prev = previous.get(item["sample_id"])
    if prev is None:
        return "新規"
    if prev == (item["actual_norm"], item["edit_distance"]):
        return "変化なし"
    if item["edit_distance"] < prev[1]:
        return "改善"
    return "悪化"


def feedback_kind(item: dict, surface: str | None) -> tuple[str, str]:
    if item["unknown"]:
        return "未知語", "辞書登録候補"
    if surface and item["target_mismatch"]:
        return "対象語読み", "辞書/DB条件候補（コーパスは全文確認後）"
    if surface:
        return "対象語以外", "対象語は正常候補。文内の別差分を確認"
    return "全文差分", "誤読箇所を特定して辞書/DB/コーパスを選択"


def write_feedback(outdir: Path, run_id: int, surface: str | None,
                   results: list[dict], previous: dict[str, tuple]):
    """Update a stable, Excel-editable feedback queue while preserving reviews."""
    path = outdir / "jsut_feedback.tsv"
    old_rows = {}
    if path.exists():
        with path.open("r", encoding="utf-8-sig", newline="") as f:
            for row in csv.DictReader(f, delimiter="\t"):
                old_rows[(row.get("対象", ""), row.get("ID", ""))] = row

    target = surface or "（全件）"
    current_keys = set()
    for item in results:
        if item["exact"]:
            continue
        key = (target, item["sample_id"])
        current_keys.add(key)
        prior = old_rows.get(key, {})
        kind, suggestion = feedback_kind(item, surface)
        row = {field: prior.get(field, "") for field in FEEDBACK_MANUAL_FIELDS}
        row.update({
            "対象": target, "ID": item["sample_id"], "候補種別": kind,
            "自動提案": suggestion, "原文": item["source_text"],
            "対象形態素": "、".join(item["target_tokens"]),
            "JSUT正解読み": item["expected"], "現在読み": item["actual"],
            "差分": item["diff"], "未知語": "、".join(item["unknown"]),
            "前回比": result_change(item, previous), "run_id": str(run_id),
        })
        old_rows[key] = row

    def sort_key(entry):
        key, row = entry
        priority = {"対象語読み": 0, "未知語": 1, "全文差分": 2, "対象語以外": 3}.get(
            row.get("候補種別", ""), 4)
        return (priority, key not in current_keys, row.get("対象", ""), row.get("ID", ""))

    with path.open("w", encoding="utf-8-sig", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=FEEDBACK_FIELDS, delimiter="\t", extrasaction="ignore")
        writer.writeheader()
        for _, row in sorted(old_rows.items(), key=sort_key):
            writer.writerow(row)
    return path


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--jsut-root", type=Path, default=DEFAULT_JSUT)
    ap.add_argument("--release", type=Path, default=DEFAULT_RELEASE)
    ap.add_argument("--surface", help="only evaluate sentences containing this surface")
    ap.add_argument("--limit", type=int)
    ap.add_argument("--output-dir", type=Path)
    args = ap.parse_args()
    yaml_path = args.jsut_root / "text_kana" / "basic5000.yaml"
    mecab, dicdir = args.release / "mecab.exe", args.release / "work" / "final"
    outdir = args.output_dir or args.release / "work" / "jsut_regression"
    for needed in (yaml_path, mecab, dicdir / "dicrc", dicdir / "sys.dic"):
        if not needed.exists():
            raise SystemExit(f"missing: {needed}")

    samples = load_jsut(yaml_path, args.surface, args.limit)
    parsed = run_mecab(mecab, dicdir, [x[1] for x in samples])
    results = []
    for (sample_id, text, expected, comment), (actual, unknown, tokens) in zip(samples, parsed):
        en, an = normalize_reading(expected), normalize_reading(actual)
        distance = edit_distance(en, an)
        target_pairs = [(s, v) for s, v, _ in tokens if args.surface and args.surface in s]
        target_tokens = [f"{s}/{kata_to_hira(v)}" for s, v in target_pairs]
        target_mismatch = int(bool(target_pairs) and any(
            not any(variant in en for variant in target_reading_variants(v))
            for _, v in target_pairs
        ))
        results.append({"sample_id": sample_id, "source_text": text, "expected": expected,
                        "actual": kata_to_hira(actual), "expected_norm": en, "actual_norm": an,
                        "edit_distance": distance, "exact": int(en == an), "unknown": unknown,
                        "target_tokens": target_tokens, "target_mismatch": target_mismatch,
                        "diff": compact_diff(en, an), "comment": comment})

    outdir.mkdir(parents=True, exist_ok=True)
    dbpath = outdir / "jsut_results.sqlite"
    con = sqlite3.connect(dbpath)
    init_db(con)
    prev_run = con.execute("SELECT max(id) FROM runs WHERE coalesce(surface_filter,'')=coalesce(?, '')",
                           (args.surface,)).fetchone()[0]
    previous = {}
    if prev_run:
        previous = {row[0]: (row[1], row[2]) for row in con.execute(
            "SELECT sample_id,actual_norm,edit_distance FROM results WHERE run_id=?", (prev_run,))}
    total, exact = len(results), sum(x["exact"] for x in results)
    edit_total = sum(x["edit_distance"] for x in results)
    expected_chars = sum(len(x["expected_norm"]) for x in results)
    cur = con.execute("INSERT INTO runs(created_at,jsut_path,dic_path,surface_filter,total,exact,edit_total,expected_chars) VALUES(?,?,?,?,?,?,?,?)",
                      (dt.datetime.now().astimezone().isoformat(timespec="seconds"), str(yaml_path),
                       str(dicdir), args.surface, total, exact, edit_total, expected_chars))
    run_id = cur.lastrowid
    con.executemany("INSERT INTO results(run_id,sample_id,source_text,expected,actual,expected_norm,actual_norm,edit_distance,exact,unknown_json,diff,comment,target_json,target_mismatch) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)", [
        (run_id, x["sample_id"], x["source_text"], x["expected"], x["actual"],
         x["expected_norm"], x["actual_norm"], x["edit_distance"], x["exact"],
         json.dumps(x["unknown"], ensure_ascii=False), x["diff"], x["comment"],
         json.dumps(x["target_tokens"], ensure_ascii=False), x["target_mismatch"]) for x in results])
    con.commit()
    report = write_report(outdir, run_id, results, previous)
    feedback = write_feedback(outdir, run_id, args.surface, results, previous)
    con.close()
    summary = {"run_id": run_id, "surface_filter": args.surface, "total": total,
               "exact": exact, "mismatch": total - exact,
               "sentence_accuracy": round(exact / total, 6) if total else 0,
               "kana_error_rate": round(edit_total / expected_chars, 6) if expected_chars else 0,
               "unknown_sentences": sum(bool(x["unknown"]) for x in results),
               "target_mismatch_candidates": sum(x["target_mismatch"] for x in results),
               "report": str(report), "feedback": str(feedback),
               "database": str(dbpath), "previous_run": prev_run}
    print(json.dumps(summary, ensure_ascii=True, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
