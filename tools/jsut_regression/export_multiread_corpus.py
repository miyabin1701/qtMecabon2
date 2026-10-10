#!/usr/bin/env python3
"""Build a balanced MeCab corpus from JSUT-confirmed multi-reading examples."""

from __future__ import annotations

import argparse
import csv
import json
import sqlite3
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path

from jsut_regression import DEFAULT_JSUT, DEFAULT_RELEASE, load_jsut, normalize_reading, run_mecab, target_reading_variants


@dataclass(frozen=True)
class Example:
    sample_id: str
    text: str
    surface: str
    reading: str
    tokens: tuple[tuple[str, str, str], ...]


def load_vocabulary(db_path: Path) -> dict[str, list[str]]:
    uri = f"file:{db_path.resolve().as_posix()}?mode=ro"
    with sqlite3.connect(uri, uri=True, timeout=30) as db:
        tables = {row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
        excluded = set()
        if "bert_collection_exclusions" in tables:
            excluded = {row[0] for row in db.execute("SELECT surface FROM bert_collection_exclusions")}
        rows = db.execute("SELECT surface,readings FROM auto_collection_vocabulary WHERE enabled=1 AND reading_count>=2")
        return {
            surface: [item.strip() for item in readings.split("/") if item.strip()]
            for surface, readings in rows
            if surface and surface not in excluded and not surface.startswith("#")
        }


def dictionary_reading(token_reading: str, candidates: list[str]) -> str | None:
    token_variants = target_reading_variants(token_reading)
    matched = [candidate for candidate in candidates if token_variants & target_reading_variants(candidate)]
    return matched[0] if len(matched) == 1 else None


def block_key(tokens: tuple[tuple[str, str, str], ...]) -> str:
    return "\n".join(f"{surface}\t{feature}" for surface, _, feature in tokens) + "\nEOS\n"


def existing_corpus_blocks(seed_dir: Path, output: Path) -> set[str]:
    blocks = set()
    paths = [seed_dir / "corpus_large"]
    paths.extend(seed_dir.glob("autocorpus*.txt"))
    paths.extend(seed_dir.glob("mycorpus*.txt"))
    output_resolved = output.resolve()
    for path in paths:
        if not path.is_file() or path.resolve() == output_resolved:
            continue
        text = path.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")
        for body in text.split("EOS\n")[:-1]:
            if body.strip():
                blocks.add(body.lstrip("\n") + "EOS\n")
    return blocks


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--jsut-root", type=Path, default=DEFAULT_JSUT)
    ap.add_argument("--release", type=Path, default=DEFAULT_RELEASE)
    ap.add_argument("--vocabulary-db", type=Path)
    ap.add_argument("--output", type=Path)
    ap.add_argument("--report", type=Path)
    ap.add_argument("--holdout", type=Path)
    ap.add_argument("--holdout-per-reading", type=int, default=1)
    ap.add_argument("--max-per-reading", type=int, default=20)
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    yaml_path = args.jsut_root / "text_kana" / "basic5000.yaml"
    mecab = args.release / "mecab.exe"
    dicdir = args.release / "work" / "final"
    db_path = args.vocabulary_db or dicdir / "db" / "nbest_training.sqlite"
    output = args.output or args.release / "work" / "seed" / "autocorpus_jsut.txt"
    report = args.report or args.release / "work" / "jsut_regression" / "jsut_multiread_corpus_report.tsv"
    holdout = args.holdout or args.release / "work" / "jsut_regression" / "jsut_multiread_holdout.tsv"
    for needed in (yaml_path, mecab, dicdir / "dicrc", dicdir / "sys.dic", db_path):
        if not needed.exists():
            raise SystemExit(f"missing: {needed}")
    if args.holdout_per_reading < 1:
        raise SystemExit("--holdout-per-reading must be at least 1")

    vocabulary = load_vocabulary(db_path)
    samples = load_jsut(yaml_path, None, None)
    parsed = run_mecab(mecab, dicdir, [row[1] for row in samples])
    grouped: dict[str, dict[str, list[Example]]] = defaultdict(lambda: defaultdict(list))
    rejected = defaultdict(int)

    for (sample_id, text, expected, _), (actual, unknown, tokens) in zip(samples, parsed):
        if unknown:
            rejected["unknown_sentence"] += 1
            continue
        if normalize_reading(expected) != normalize_reading(actual):
            rejected["full_reading_mismatch"] += 1
            continue
        frozen_tokens = tuple(tokens)
        found = False
        for surface, reading, _ in tokens:
            candidates = vocabulary.get(surface)
            if not candidates:
                continue
            canonical = dictionary_reading(reading, candidates)
            if canonical is None:
                rejected["ambiguous_or_unlisted_token_reading"] += 1
                continue
            grouped[surface][canonical].append(Example(sample_id, text, surface, canonical, frozen_tokens))
            found = True
        if found:
            rejected["accepted_source_sentence"] += 1

    selected: list[Example] = []
    held_out: list[Example] = []
    report_rows = []
    for surface, by_reading in sorted(grouped.items()):
        usable = {reading: examples for reading, examples in by_reading.items()
                  if len(examples) > args.holdout_per_reading}
        if len(usable) < 2:
            rejected["fewer_than_two_trainable_readings"] += 1
            continue
        limit = min(args.max_per_reading,
                    min(len(examples) - args.holdout_per_reading for examples in usable.values()))
        if limit < 1:
            rejected["no_training_after_holdout"] += 1
            continue
        for reading, examples in sorted(usable.items()):
            ordered = sorted(examples, key=lambda item: item.sample_id)
            hold = ordered[:args.holdout_per_reading]
            train = ordered[args.holdout_per_reading:args.holdout_per_reading + limit]
            held_out.extend(hold)
            selected.extend(train)
            report_rows.append({"surface": surface, "reading": reading,
                                "available": len(examples), "selected": len(train),
                                "holdout": len(hold),
                                "sample_ids": ",".join(item.sample_id for item in train)})

    unique_blocks = {}
    for example in selected:
        unique_blocks.setdefault(block_key(example.tokens), example)
    existing_blocks = existing_corpus_blocks(args.release / "work" / "seed", output)
    new_blocks = {block: example for block, example in unique_blocks.items()
                  if block not in existing_blocks}
    output.parent.mkdir(parents=True, exist_ok=True)
    report.parent.mkdir(parents=True, exist_ok=True)
    if not args.dry_run:
        output.write_text("".join(new_blocks), encoding="utf-8", newline="\n")

    with report.open("w", encoding="utf-8-sig", newline="") as f:
        fields = ["surface", "reading", "available", "selected", "holdout", "sample_ids"]
        writer = csv.DictWriter(f, fieldnames=fields, delimiter="\t")
        writer.writeheader()
        writer.writerows(report_rows)
    with holdout.open("w", encoding="utf-8-sig", newline="") as f:
        fields = ["sample_id", "surface", "reading", "text"]
        writer = csv.DictWriter(f, fieldnames=fields, delimiter="\t")
        writer.writeheader()
        for item in held_out:
            writer.writerow({"sample_id": item.sample_id, "surface": item.surface,
                             "reading": item.reading, "text": item.text})

    summary = {
        "vocabulary": len(vocabulary),
        "surfaces_with_two_trainable_readings": len({row["surface"] for row in report_rows}),
        "surface_reading_groups": len(report_rows),
        "selected_examples_before_block_dedupe": len(selected),
        "unique_candidate_blocks": len(unique_blocks),
        "duplicate_existing_blocks": len(unique_blocks) - len(new_blocks),
        "corpus_blocks": len(new_blocks),
        "holdout_examples": len(held_out), "dry_run": args.dry_run,
        "output": str(output), "report": str(report), "holdout": str(holdout),
        "rejected": dict(sorted(rejected.items())),
    }
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
