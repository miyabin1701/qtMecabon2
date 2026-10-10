from __future__ import annotations

import argparse
import csv
import json
import subprocess
from collections import defaultdict
from pathlib import Path

import numpy as np

from bert_vocab_common import Encoder, load_head


def mecab_words(exe: Path, dic: Path, texts: list[str]) -> list[list[str]]:
    process = subprocess.run(
        [str(exe), "-r", str(dic / "dicrc"), "-d", str(dic), r"-F%m\n", r"-EEOS\n"],
        input=("\n".join(texts) + "\n").encode("utf-8"), stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    if process.returncode:
        raise RuntimeError(process.stderr.decode(errors="replace"))
    blocks, current = [], []
    for line in process.stdout.decode("utf-8", errors="replace").splitlines():
        if line == "EOS":
            blocks.append(current); current = []
        else:
            current.append(line)
    return blocks


def main() -> None:
    parser = argparse.ArgumentParser(description="JSUT未学習文でBERT語彙ヘッドを評価")
    parser.add_argument("--holdout", type=Path, required=True)
    parser.add_argument("--heads", type=Path, required=True)
    parser.add_argument("--model-dir", type=Path, required=True)
    parser.add_argument("--mecab", type=Path, required=True)
    parser.add_argument("--dic", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    args = parser.parse_args()

    heads = {path.stem[5:]: load_head(path) for path in args.heads.glob("head_*.bin")}
    with args.holdout.open(encoding="utf-8-sig", newline="") as stream:
        rows = [row for row in csv.DictReader(stream, delimiter="\t") if row["surface"] in heads]
    blocks = mecab_words(args.mecab, args.dic, [row["text"] for row in rows])
    encoder = Encoder(args.model_dir)
    stats = defaultdict(lambda: {"correct": 0, "total": 0, "skipped": 0})
    details = []
    for row, words in zip(rows, blocks):
        vector = encoder.encode_target(words, row["surface"])
        if vector is None:
            stats[row["surface"]]["skipped"] += 1
            continue
        head = heads[row["surface"]]
        predicted = head.classes[int(head.predict(np.asarray([vector]))[0])]
        correct = predicted == row["reading"]
        stats[row["surface"]]["total"] += 1
        stats[row["surface"]]["correct"] += int(correct)
        details.append({**row, "predicted": predicted, "correct": int(correct), "words": " ".join(words)})
    args.report.parent.mkdir(parents=True, exist_ok=True)
    with args.report.open("w", encoding="utf-8-sig", newline="") as stream:
        fields = ["sample_id", "surface", "reading", "predicted", "correct", "text", "words"]
        writer = csv.DictWriter(stream, fieldnames=fields, delimiter="\t")
        writer.writeheader(); writer.writerows(details)
    print(json.dumps(stats, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
