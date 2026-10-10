from __future__ import annotations

import argparse
import html
import json
import re
import subprocess
import zipfile
from collections import defaultdict
from pathlib import Path


def read_jsonl_contexts(paths: list[Path]) -> set[tuple[str, str]]:
    seen: set[tuple[str, str]] = set()
    for path in paths:
        if not path.is_file():
            continue
        for line in path.read_text(encoding="utf-8").splitlines():
            try:
                row = json.loads(line)
            except json.JSONDecodeError:
                continue
            seen.add((str(row.get("surface", "")), str(row.get("context", ""))))
    return seen


def sentences_from_zip(path: Path) -> list[tuple[str, str]]:
    rows: list[tuple[str, str]] = []
    with zipfile.ZipFile(path) as archive:
        for name in sorted(archive.namelist()):
            if not name.lower().endswith(".txt"):
                continue
            text = html.unescape(archive.read(name).decode("utf-8-sig", errors="replace"))
            text = text.replace("\r", "\n")
            for paragraph in re.split(r"\n+", text):
                paragraph = re.sub(r"[ \t　]+", "", paragraph).strip()
                if not paragraph:
                    continue
                for sentence in re.findall(r"[^。！？!?]+[。！？!?]?", paragraph):
                    sentence = sentence.strip()
                    if 3 <= len(sentence) <= 220:
                        rows.append((name, sentence))
    return rows


def run_mecab(exe: Path, dic: Path, sentences: list[str]) -> list[list[tuple[str, str, str, str]]]:
    if len(sentences) > 1000:
        result: list[list[tuple[str, str, str, str]]] = []
        for first in range(0, len(sentences), 1000):
            result.extend(run_mecab(exe, dic, sentences[first:first + 1000]))
        return result
    command = [str(exe), "-r", str(dic / "dicrc"), "-d", str(dic),
               r"-F%m\t%H\n", r"-EEOS\n"]
    process = subprocess.run(
        command, input=("\n".join(sentences) + "\n").encode("utf-8"),
        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    if process.returncode:
        raise RuntimeError(process.stderr.decode(errors="replace"))
    blocks: list[list[tuple[str, str, str, str]]] = []
    current: list[tuple[str, str, str, str]] = []
    for line in process.stdout.decode("utf-8", errors="replace").splitlines():
        if line == "EOS":
            blocks.append(current)
            current = []
            continue
        fields = line.split("\t", 1)
        if len(fields) == 2:
            feature = fields[1].split(",")
            base = feature[6] if len(feature) > 6 and feature[6] != "*" else fields[0]
            reading = feature[7] if len(feature) > 7 and feature[7] != "*" else ""
            current.append((fields[0], base, reading, fields[1]))
    if len(blocks) != len(sentences):
        raise RuntimeError(f"MeCab blocks {len(blocks)}/{len(sentences)}")
    return blocks


def main() -> None:
    parser = argparse.ArgumentParser(description="小説TXT ZIPからBERT読み分け確認候補を収集")
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--mecab", type=Path, required=True)
    parser.add_argument("--dic", type=Path, required=True)
    parser.add_argument("--existing-data", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--surfaces", required=True)
    parser.add_argument("--limit-per-reading", type=int, default=100)
    args = parser.parse_args()

    wanted = {x.strip() for x in args.surfaces.split(",") if x.strip()}
    summary_path = args.existing_data / "summary.json"
    old_summary = json.loads(summary_path.read_text(encoding="utf-8"))
    allowed = {surface: set(old_summary.get(surface, {})) for surface in wanted}
    seen = read_jsonl_contexts([args.existing_data / "train.jsonl", args.existing_data / "test.jsonl"])

    all_sentences = sentences_from_zip(args.zip)
    source_rows = [(name, text) for name, text in all_sentences if any(s in text for s in wanted)]
    blocks = run_mecab(args.mecab, args.dic, [text for _, text in source_rows])
    grouped: dict[str, dict[str, list[dict]]] = defaultdict(lambda: defaultdict(list))
    duplicates = 0
    ambiguous = 0
    for (source, sentence), tokens in zip(source_rows, blocks):
        for surface in wanted:
            positions = [i for i, token in enumerate(tokens) if token[0] == surface]
            if len(positions) != 1:
                if surface in sentence:
                    ambiguous += 1
                continue
            index = positions[0]
            reading = tokens[index][2]
            if reading in ("", "*") or (allowed[surface] and reading not in allowed[surface]):
                continue
            first = max(0, index - 8)
            last = min(len(tokens), index + 9)
            words = [token[0] for token in tokens[first:last]]
            context = " ".join(words)
            if (surface, context) in seen:
                duplicates += 1
                continue
            seen.add((surface, context))
            grouped[surface][reading].append({
                "source": source,
                "surface": surface,
                "draft_label": reading,
                "status": "needs_review",
                "target_feature": tokens[index][3],
                "words": words,
                "context": context,
                "sentence": sentence,
            })

    args.out.mkdir(parents=True, exist_ok=True)
    selected: list[dict] = []
    summary: dict[str, dict[str, dict[str, int]]] = {}
    for surface in sorted(grouped):
        summary[surface] = {}
        for reading, rows in sorted(grouped[surface].items()):
            rows.sort(key=lambda row: (row["source"], row["sentence"]))
            kept = rows[:args.limit_per_reading]
            selected.extend(kept)
            summary[surface][reading] = {"found": len(rows), "selected": len(kept)}

    with (args.out / "review_candidates.jsonl").open("w", encoding="utf-8", newline="\n") as stream:
        for row in selected:
            stream.write(json.dumps(row, ensure_ascii=False) + "\n")
    with (args.out / "review_candidates.tsv").open("w", encoding="utf-8-sig", newline="\n") as stream:
        stream.write("status\tsurface\tdraft_label\ttarget_feature\tsource\tcontext\tsentence\n")
        for row in selected:
            stream.write("\t".join(str(row[key]).replace("\t", " ").replace("\n", " ")
                                   for key in ("status", "surface", "draft_label", "target_feature", "source", "context", "sentence")) + "\n")
    result = {"sentences": len(all_sentences), "target_sentences": len(source_rows),
              "duplicates": duplicates, "ambiguous": ambiguous,
              "selected": len(selected), "surfaces": summary}
    (args.out / "summary.json").write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
