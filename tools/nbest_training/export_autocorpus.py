#!/usr/bin/env python3
"""Export reviewed N-best winners to a local MeCab cost-training corpus."""

from __future__ import annotations

import argparse
import hashlib
import json
import sqlite3
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path


def kata(text: str) -> str:
    out = []
    for char in text.replace(" ", "").replace("　", ""):
        code = ord(char)
        out.append(chr(code + 0x60) if 0x3041 <= code <= 0x3096 else char)
    return "".join(out)


def file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def dictionary_fingerprint(path: Path) -> str:
    """Match TextCanvas's fast sys.dic identity (canonical path|size|mtime_ms)."""
    resolved = path.resolve()
    stat = resolved.stat()
    canonical = resolved.as_posix()
    modified_ms = stat.st_mtime_ns // 1_000_000
    value = f"{canonical}|{stat.st_size}|{modified_ms}"
    return hashlib.sha256(value.encode("utf-8")).hexdigest()


def target_span(tokens: list[dict], target: str, correct: str) -> tuple[int, int] | None:
    expected = kata(correct)
    for first in range(len(tokens)):
        surface = ""
        reading = ""
        for last in range(first, len(tokens)):
            surface += str(tokens[last].get("surface", ""))
            reading += kata(str(tokens[last].get("reading", "")))
            if surface == target and reading == expected:
                return first, last
            if not target.startswith(surface):
                break
    return None


def has_unknown(tokens: list[dict]) -> bool:
    for token in tokens:
        fields = str(token.get("feature", "")).split(",")
        if len(fields) <= 8 or fields[7] in ("", "*") or fields[8] in ("", "*"):
            return True
    return False


@dataclass
class Example:
    import_id: int
    rank: int
    path_cost: int
    target: str
    reading: str
    tokens: list[dict]
    signature: tuple[str, ...]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--db", type=Path, required=True)
    parser.add_argument("--sys-dic", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--context-words", type=int, default=8)
    args = parser.parse_args()

    current_hash = file_sha256(args.sys_dic)
    current_fingerprint = dictionary_fingerprint(args.sys_dic)
    current_dictionary_ids = {current_hash.lower(), current_fingerprint.lower()}
    rejected: dict[str, int] = defaultdict(int)
    best_by_import: dict[int, Example] = {}

    with sqlite3.connect(args.db) as db:
        db.row_factory = sqlite3.Row
        import_columns = {row[1] for row in db.execute("pragma table_info(imports)")}
        wrong_expr = "i.db_correction_wrong" if "db_correction_wrong" in import_columns else "0"
        rows_by_import: dict[int, list[sqlite3.Row]] = defaultdict(list)
        for row in db.execute(f"""
            SELECT i.id import_id,i.target_surface,i.correct_reading,i.dictionary_sha256,
                   {wrong_expr} db_wrong,c.rank,c.path_cost,c.tokens_json
            FROM imports i JOIN candidates c ON c.import_id=i.id
            WHERE c.is_correct=1 AND i.correct_reading<>''
            ORDER BY i.id,c.path_cost,c.rank
        """):
            rows_by_import[int(row["import_id"])].append(row)

        for import_id, candidate_rows in rows_by_import.items():
            first_row = candidate_rows[0]
            if str(first_row["dictionary_sha256"] or "").lower() not in current_dictionary_ids:
                rejected["stale_dictionary"] += 1
                continue
            if int(first_row["db_wrong"] or 0):
                rejected["db_correction_wrong"] += 1
                continue
            failure_reason = "no_usable_correct_candidate"
            for row in candidate_rows:
                try:
                    tokens = json.loads(row["tokens_json"])
                except (TypeError, json.JSONDecodeError):
                    failure_reason = "invalid_json"
                    continue
                if not isinstance(tokens, list) or not tokens:
                    failure_reason = "empty_tokens"
                    continue
                if has_unknown(tokens):
                    failure_reason = "unknown_token"
                    continue
                target = str(row["target_surface"] or "")
                reading = kata(str(row["correct_reading"] or ""))
                span = target_span(tokens, target, reading)
                if span is None:
                    failure_reason = "target_boundary_or_reading"
                    continue
                first, last = span
                context_first = max(0, first - max(1, args.context_words))
                context_last = min(len(tokens), last + max(1, args.context_words) + 1)
                signature = tuple(str(token.get("surface", "")) for token in tokens[context_first:context_last])
                best_by_import[import_id] = Example(
                    import_id, int(row["rank"]), int(row["path_cost"]), target, reading, tokens, signature)
                break
            if import_id not in best_by_import:
                rejected[failure_reason] += 1

    # 同一語彙・読み・前後文脈が同じ例は1件だけ残す。
    unique: list[Example] = []
    seen: set[tuple[str, str, tuple[str, ...]]] = set()
    for example in sorted(best_by_import.values(), key=lambda item: item.import_id):
        key = (example.target, example.reading, example.signature)
        if key in seen:
            rejected["duplicate_context"] += 1
            continue
        seen.add(key)
        unique.append(example)

    # 同形異音語は少ない読み側へ件数を合わせる。単一読みの語は全例を使う。
    grouped: dict[str, dict[str, list[Example]]] = defaultdict(lambda: defaultdict(list))
    for example in unique:
        grouped[example.target][example.reading].append(example)
    selected: list[Example] = []
    balance_rows: list[tuple[str, str, int, int]] = []
    for target, by_reading in sorted(grouped.items()):
        limit = min(len(items) for items in by_reading.values()) if len(by_reading) > 1 else None
        for reading, items in sorted(by_reading.items()):
            kept = items if limit is None else items[:limit]
            selected.extend(kept)
            balance_rows.append((target, reading, len(items), len(kept)))
            rejected["reading_balance"] += len(items) - len(kept)

    selected.sort(key=lambda item: item.import_id)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", encoding="utf-8", newline="\n") as out:
        for example in selected:
            for token in example.tokens:
                out.write(f'{token["surface"]}\t{token["feature"]}\n')
            out.write("EOS\n")

    with args.report.open("w", encoding="utf-8-sig", newline="\n") as report:
        report.write("kind\ttarget\treading\tavailable\tselected\tdetail\n")
        for target, reading, available, kept in balance_rows:
            report.write(f"balance\t{target}\t{reading}\t{available}\t{kept}\t\n")
        for reason, count in sorted(rejected.items()):
            report.write(f"rejected\t\t\t{count}\t0\t{reason}\n")
        report.write(f"summary\t\t\t{len(best_by_import)}\t{len(selected)}\tcurrent_dictionary_only\n")

    print(f"current sys.dic: {current_hash}")
    print(f"current sys.dic fingerprint: {current_fingerprint}")
    print(f"valid imports: {len(best_by_import)}")
    print(f"selected examples: {len(selected)}")
    print(f"output: {args.output}")
    print(f"report: {args.report}")
    for reason, count in sorted(rejected.items()):
        print(f"  {reason}: {count}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
