from __future__ import annotations

import argparse
import csv
import hashlib
import json
from collections import defaultdict
from pathlib import Path


def expected_label(surface: str, feature: str) -> str:
    fields = feature.split(",")
    pos1 = fields[1] if len(fields) > 1 else ""
    pos2 = fields[2] if len(fields) > 2 else ""
    rules = {
        "中": {("名詞", "非自立"): "ナカ", ("名詞", "接尾"): "チュウ",
              ("名詞", "一般"): "チュウ", ("接頭詞", "数接続"): "チュウ"},
        "数": {("名詞", "一般"): "カズ", ("名詞", "数"): "スウ",
              ("名詞", "接尾"): "スウ"},
        "者": {("名詞", "非自立"): "モノ", ("名詞", "接尾"): "シャ"},
        "力": {("名詞", "一般"): "チカラ", ("名詞", "接尾"): "リョク"},
        "上": {("名詞", "一般"): "ウエ", ("名詞", "非自立"): "ウエ",
              ("名詞", "接尾"): "ジョウ", ("接頭詞", "名詞接続"): "ジョウ"},
        "内": {("名詞", "一般"): "ウチ", ("名詞", "非自立"): "ウチ",
              ("名詞", "接尾"): "ナイ"},
        "君": {("名詞", "代名詞"): "キミ", ("名詞", "接尾"): "クン"},
    }
    return rules.get(surface, {}).get((fields[0] if fields else "", pos1), "")


def chapter_is_test(source: str, seed: str) -> bool:
    digest = hashlib.sha256((seed + "\0" + source).encode("utf-8")).digest()
    return digest[0] < 51  # 約20%、同じ章は必ず同じ側


def main() -> None:
    parser = argparse.ArgumentParser(description="小説BERT候補を品詞整合性で保守的に監査")
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--seed", default="20261003")
    args = parser.parse_args()

    approved: list[dict] = []
    rejected: list[dict] = []
    for line in args.input.read_text(encoding="utf-8").splitlines():
        row = json.loads(line)
        expected = expected_label(row["surface"], row.get("target_feature", ""))
        if expected and expected == row["draft_label"]:
            row["label"] = expected
            row["status"] = "approved_pos_consistent"
            approved.append(row)
        else:
            row["status"] = "needs_review_pos_or_label_conflict"
            row["expected_from_pos"] = expected
            rejected.append(row)

    by_split: dict[str, dict[str, dict[str, list[dict]]]] = {
        "train": defaultdict(lambda: defaultdict(list)),
        "test": defaultdict(lambda: defaultdict(list)),
    }
    for row in approved:
        split = "test" if chapter_is_test(row["source"], args.seed) else "train"
        by_split[split][row["surface"]][row["label"]].append(row)

    selected: dict[str, list[dict]] = {"train": [], "test": []}
    balance = {}
    for split in ("train", "test"):
        balance[split] = {}
        for surface, labels in sorted(by_split[split].items()):
            if len(labels) < 2:
                continue
            keep = min(len(rows) for rows in labels.values())
            balance[split][surface] = {}
            for label, rows in sorted(labels.items()):
                rows.sort(key=lambda row: (row["source"], row["context"]))
                selected[split].extend(rows[:keep])
                balance[split][surface][label] = {"available": len(rows), "selected": keep}

    args.out.mkdir(parents=True, exist_ok=True)
    for split in ("train", "test"):
        with (args.out / f"{split}.jsonl").open("w", encoding="utf-8", newline="\n") as stream:
            for row in selected[split]:
                output = {key: row[key] for key in ("surface", "label", "words", "context", "source")}
                output["id"] = hashlib.sha256(
                    (row["source"] + "\0" + row["surface"] + "\0" + row["context"]).encode("utf-8")
                ).hexdigest()[:16]
                output["observed"] = row["draft_label"]
                stream.write(json.dumps(output, ensure_ascii=False) + "\n")

    fields = ["status", "surface", "draft_label", "expected_from_pos", "target_feature",
              "source", "context", "sentence"]
    with (args.out / "needs_review.tsv").open("w", encoding="utf-8-sig", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields, delimiter="\t", extrasaction="ignore")
        writer.writeheader()
        writer.writerows(rejected)

    report = {
        "input": len(approved) + len(rejected), "approved": len(approved),
        "needs_review": len(rejected),
        "train": len(selected["train"]), "test": len(selected["test"]),
        "chapter_disjoint": True, "balance": balance,
    }
    (args.out / "summary.json").write_text(
        json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
