#!/usr/bin/env python3
"""N-best training DB lookup wrapper for qtMecabon2 morphology-test output."""

from __future__ import annotations

import argparse
import json
import sqlite3
import sys
from collections import Counter
from difflib import SequenceMatcher
from pathlib import Path

from import_misread_nbest import kata, run_nbest


def target_reading(candidate: dict, target: str) -> str:
    """Return the reading of the token span covering the first exact target occurrence."""
    joined = "".join(t["surface"] for t in candidate["tokens"])
    start = joined.find(target)
    if start < 0:
        return ""
    end = start + len(target)
    cursor = 0
    readings: list[str] = []
    for token in candidate["tokens"]:
        token_end = cursor + len(token["surface"])
        if token_end > start and cursor < end:
            readings.append(kata(token["reading"]))
        cursor = token_end
    return "".join(readings)


def context_score(text: str, row: sqlite3.Row) -> float:
    saved = row["context_text"] or row["target_text"] or ""
    if not saved:
        return 0.0
    score = SequenceMatcher(None, text, saved).ratio()
    previous = row["previous_text"] or ""
    following = row["following_text"] or ""
    if previous and previous[-8:] in text:
        score += 0.35
    if following and following[:8] in text:
        score += 0.35
    return score


def choose_reading(rows: list[sqlite3.Row], text: str) -> tuple[str, float, int]:
    """Choose a reading by context; equal-context records vote by frequency."""
    scored = [(context_score(text, row), row) for row in rows if row["correct_reading"]]
    if not scored:
        return "", 0.0, 0
    best_score = max(score for score, _ in scored)
    near = [row for score, row in scored if score >= best_score - 0.05]
    votes = Counter(kata(row["correct_reading"]) for row in near)
    reading, count = votes.most_common(1)[0]
    return reading, best_score, count


def load_targets(db_path: Path, text: str) -> dict[str, list[sqlite3.Row]]:
    db = sqlite3.connect(db_path)
    db.row_factory = sqlite3.Row
    try:
        rows = list(db.execute(
            "SELECT id,correct_reading,target_surface,previous_text,target_text,following_text,context_text "
            "FROM imports WHERE correct_reading<>'' ORDER BY id DESC"))
    finally:
        db.close()
    result: dict[str, list[sqlite3.Row]] = {}
    for row in rows:
        target = row["target_surface"] or ""
        if target and target in text:
            result.setdefault(target, []).append(row)
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description="qtMecabon2 N-best DB morphology-test wrapper")
    parser.add_argument("--db", type=Path, required=True)
    parser.add_argument("--libmecab", type=Path, required=True)
    parser.add_argument("--dic", type=Path, required=True)
    parser.add_argument("--nbest", type=int, default=20)
    parser.add_argument("--json", action="store_true", help="emit one JSON object instead of readable lines")
    args = parser.parse_args()

    text = sys.stdin.buffer.read().decode("utf-8-sig").strip()
    if not text:
        return 0
    if not args.db.exists():
        raise SystemExit(f"N-best DBがありません: {args.db}")

    targets = load_targets(args.db, text)
    if not targets:
        if args.json:
            print(json.dumps({
                "surface": "",
                "reading": "",
                "selected_rank": None,
                "corrections": [],
            }, ensure_ascii=False))
        return 0

    candidates = run_nbest(args.libmecab, args.dic, [text], max(1, args.nbest))[0]
    unique: list[dict] = []
    seen: set[str] = set()
    for rank, candidate in enumerate(candidates, 1):
        reading = kata(candidate["reading"])
        if reading in seen:
            continue
        seen.add(reading)
        candidate["original_rank"] = rank
        unique.append(candidate)

    corrections = []
    chosen = unique[0] if unique else None
    desired: dict[str, str] = {}
    for target, rows in sorted(targets.items(), key=lambda item: text.find(item[0])):
        correct, similarity, votes = choose_reading(rows, text)
        matching = [c for c in unique if target_reading(c, target) == correct]
        if matching:
            best = min(matching, key=lambda c: (c["path_cost"], c["original_rank"]))
            corrections.append({"target": target, "reading": correct, "rank": best["original_rank"],
                                "context_score": round(similarity, 3), "votes": votes, "available": True})
            desired[target] = correct
        else:
            corrections.append({"target": target, "reading": correct, "rank": None,
                                "context_score": round(similarity, 3), "votes": votes, "available": False})

    # 複数の登録語彙が同じ文にある場合は、正解読みを最も多く同時に満たす
    # N-best経路を選ぶ。同数ならMeCabパスコストと元順位を優先する。
    if desired and unique:
        chosen = min(unique, key=lambda c: (
            -sum(target_reading(c, target) == reading for target, reading in desired.items()),
            c["path_cost"], c["original_rank"]))

    payload = {
        "surface": " ".join(t["surface"] for t in chosen["tokens"]) if chosen else "",
        "reading": kata(chosen["reading"]) if chosen else "",
        "selected_rank": chosen["original_rank"] if chosen else None,
        "corrections": corrections,
    }
    if args.json:
        print(json.dumps(payload, ensure_ascii=False))
    elif corrections:
        print("NBestDB表層:", payload["surface"])
        marker = "[[QTMECABON_COLOR:#FF6600]]"
        print(marker + "NBestDB読み: " + payload["reading"])
        for item in corrections:
            if item["available"]:
                print(f'NBestDB補正: {item["target"]}→{item["reading"]} '
                      f'(N-best {item["rank"]}位, 文脈一致 {item["context_score"]:.3f})')
            else:
                print(f'NBestDB補正候補なし: {item["target"]}→{item["reading"]} '
                      f'(現在のN-best {args.nbest}件に存在しません)')
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
