from __future__ import annotations

import argparse
import json
import random
import sqlite3
from collections import defaultdict
from pathlib import Path

from bert_vocab_common import kata, load_head


def main() -> None:
    parser = argparse.ArgumentParser(
        description="確認済みN-best DBから非公開のBERT学習用JSONLを生成します。"
    )
    parser.add_argument("--db", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--model-dir", type=Path)
    parser.add_argument("--surfaces", required=True, help="対象表記のカンマ区切り")
    parser.add_argument("--seed", type=int, default=20260903)
    parser.add_argument("--test-ratio", type=float, default=0.2)
    args = parser.parse_args()

    if not 0.0 < args.test_ratio < 1.0:
        parser.error("--test-ratio must be between 0 and 1")
    if not args.db.is_file():
        parser.error(f"database not found: {args.db}")

    wanted = {item.strip() for item in args.surfaces.split(",") if item.strip()}
    if not wanted:
        parser.error("--surfaces must contain at least one surface")

    allowed: dict[str, set[str]] = {}
    if args.model_dir:
        for surface in wanted:
            head_path = args.model_dir / f"head_{surface}.bin"
            if head_path.exists():
                allowed[surface] = set(load_head(head_path).classes)

    database = sqlite3.connect(args.db)
    database.row_factory = sqlite3.Row
    grouped: dict[str, dict[str, list[dict]]] = defaultdict(lambda: defaultdict(list))
    seen = set()
    query = """
        SELECT i.id,i.target_surface,i.target_text,i.previous_text,i.following_text,
               i.correct_reading,p.observed_reading
          FROM imports i
          LEFT JOIN pending_review p
            ON i.source_report='pending_review_ai' AND p.id=i.source_offset
         WHERE i.correct_reading<>''
         ORDER BY i.id
    """
    for row in database.execute(query):
        surface = row["target_surface"]
        label = kata(row["correct_reading"])
        if surface not in wanted or not label:
            continue
        if surface in allowed and label not in allowed[surface]:
            continue
        words = row["target_text"].split()
        if words.count(surface) != 1:
            continue
        context = " ".join(words)
        key = (surface, label, context)
        if key in seen:
            continue
        seen.add(key)
        grouped[surface][label].append(
            {
                "id": row["id"],
                "surface": surface,
                "label": label,
                "observed": kata(row["observed_reading"] or ""),
                "words": words,
                "context": context,
            }
        )
    database.close()

    rng = random.Random(args.seed)
    train: list[dict] = []
    test: list[dict] = []
    summary = {}
    for surface in sorted(grouped):
        labels = grouped[surface]
        if len(labels) < 2:
            continue
        summary[surface] = {}
        for label, rows in sorted(labels.items()):
            rng.shuffle(rows)
            test_count = max(1, round(len(rows) * args.test_ratio)) if len(rows) >= 3 else 0
            test.extend(rows[:test_count])
            train.extend(rows[test_count:])
            summary[surface][label] = {
                "all": len(rows),
                "train": len(rows) - test_count,
                "test": test_count,
            }

    args.out.mkdir(parents=True, exist_ok=True)
    for name, rows in (("train.jsonl", train), ("test.jsonl", test)):
        with (args.out / name).open("w", encoding="utf-8", newline="\n") as stream:
            for row in rows:
                stream.write(json.dumps(row, ensure_ascii=False) + "\n")
    (args.out / "summary.json").write_text(
        json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8"
    )
    print(json.dumps(summary, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()

