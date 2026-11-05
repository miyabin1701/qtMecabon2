from __future__ import annotations

import argparse
import csv
import hashlib
import json
import struct
from collections import Counter, defaultdict
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class DictionaryEntry:
    source: str
    line: int
    surface: str
    pos: tuple[str, str, str, str]
    base: str
    reading: str


@dataclass(frozen=True)
class CorpusToken:
    surface: str
    pos: tuple[str, str, str, str]
    base: str
    reading: str


def kata(text: str) -> str:
    return "".join(chr(ord(c) + 0x60) if "ぁ" <= c <= "ゖ" else c for c in text.strip())


def load_head_classes(path: Path) -> list[str]:
    data = memoryview(path.read_bytes())
    if data[:4].tobytes() != b"VHED":
        raise ValueError(f"invalid VHED: {path}")
    hidden, nclasses = struct.unpack_from("<ii", data, 4)
    offset = 12 + hidden * nclasses * 4 + nclasses * 4
    classes: list[str] = []
    for _ in range(nclasses):
        length = struct.unpack_from("<i", data, offset)[0]
        offset += 4
        classes.append(kata(data[offset : offset + length].tobytes().decode("utf-8")))
        offset += length
    return classes


def load_manifest(bert_dir: Path) -> tuple[dict[str, list[str]], list[dict]]:
    manifest_path = bert_dir / "validated_heads_manifest_20260913.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    heads: dict[str, list[str]] = {}
    hash_rows: list[dict] = []
    for item in manifest.get("heads", []):
        surface = item["surface"]
        path = bert_dir / f"head_{surface}.bin"
        if not path.exists():
            hash_rows.append({"risk": "high", "kind": "manifest_head_missing", "surface": surface,
                              "source": str(path), "detail": "manifest掲載headが存在しない"})
            continue
        heads[surface] = load_head_classes(path)
        actual = hashlib.sha256(path.read_bytes()).hexdigest()
        expected = item.get("sha256", "")
        if expected and actual != expected:
            hash_rows.append({"risk": "medium", "kind": "manifest_sha_mismatch", "surface": surface,
                              "source": str(path), "detail": f"manifest={expected} actual={actual}"})
    return heads, hash_rows


def read_dictionary(paths: list[Path], target_surfaces: set[str]) -> list[DictionaryEntry]:
    result: list[DictionaryEntry] = []
    for path in paths:
        with path.open("r", encoding="utf-8-sig", newline="") as stream:
            for line_no, row in enumerate(csv.reader(stream), 1):
                if (len(row) < 12 or not row[0] or row[0].startswith("x")
                        or row[0] not in target_surfaces):
                    continue
                result.append(DictionaryEntry(
                    source=path.name, line=line_no, surface=row[0],
                    pos=tuple(row[4:8]), base=row[10], reading=kata(row[11])))
    return result


def read_corpus(path: Path) -> list[list[CorpusToken]]:
    blocks: list[list[CorpusToken]] = []
    block: list[CorpusToken] = []
    with path.open("r", encoding="utf-8-sig", errors="strict") as stream:
        for raw in stream:
            line = raw.rstrip("\r\n")
            if line == "EOS":
                if block:
                    blocks.append(block)
                block = []
                continue
            if not line:
                continue
            fields = line.split("\t")
            if len(fields) < 2:
                continue
            feature = fields[1].split(",")
            feature += [""] * (9 - len(feature))
            block.append(CorpusToken(
                surface=fields[0], pos=tuple(feature[:4]), base=feature[6], reading=kata(feature[7])))
    if block:
        blocks.append(block)
    return blocks


def row(risk: str, kind: str, surface: str, reading: str, source: str, location: str,
        pos: tuple[str, ...] = (), context: str = "", detail: str = "") -> dict:
    return {"risk": risk, "kind": kind, "surface": surface, "reading": reading,
            "pos": "/".join(pos), "source": source, "location": location,
            "context": context, "detail": detail}


def audit(seed_dir: Path, bert_dir: Path, dictionary_names: list[str], corpus_names: list[str]) -> tuple[list[dict], dict]:
    heads, findings = load_manifest(bert_dir)
    dictionary_paths = [seed_dir / name for name in dictionary_names if (seed_dir / name).exists()]
    entries = read_dictionary(dictionary_paths, set(heads))
    by_surface: dict[str, list[DictionaryEntry]] = defaultdict(list)
    dictionary_readings: dict[str, set[str]] = defaultdict(set)
    dictionary_pos_readings: dict[tuple[str, tuple[str, ...]], set[str]] = defaultdict(set)
    for entry in entries:
        by_surface[entry.surface].append(entry)
        dictionary_readings[entry.surface].add(entry.reading)
        dictionary_pos_readings[(entry.surface, entry.pos)].add(entry.reading)

    for surface, classes in sorted(heads.items()):
        for reading in sorted(dictionary_readings.get(surface, set()) - set(classes)):
            matching = [e for e in by_surface[surface] if e.reading == reading]
            locations = ", ".join(f"{e.source}:{e.line}({'/'.join(e.pos)})" for e in matching[:8])
            findings.append(row("low", "dictionary_reading_missing_from_head", surface, reading,
                                "dictionary", locations, detail=f"head classes={','.join(classes)}"))

    all_blocks: list[tuple[str, int, list[CorpusToken]]] = []
    corpus_counts: Counter[tuple[str, tuple[str, ...], str]] = Counter()
    exact_contexts: dict[tuple[tuple[str, ...], int], list[tuple[str, int, CorpusToken]]] = defaultdict(list)
    for name in corpus_names:
        path = seed_dir / name
        if not path.exists():
            continue
        for block_no, block in enumerate(read_corpus(path), 1):
            all_blocks.append((name, block_no, block))
            surfaces = tuple(t.surface for t in block)
            for index, token in enumerate(block):
                if token.surface not in heads:
                    continue
                corpus_counts[(token.surface, token.pos, token.reading)] += 1
                exact_contexts[(surfaces, index)].append((name, block_no, token))

                classes = set(heads[token.surface])
                if token.reading and token.reading not in classes:
                    risk = "high" if token.reading not in dictionary_readings[token.surface] else "medium"
                    findings.append(row(risk, "corpus_reading_missing_from_head", token.surface,
                                        token.reading, name, str(block_no), token.pos,
                                        " ".join(surfaces), f"head classes={','.join(heads[token.surface])}"))

                if token.reading and token.surface in dictionary_readings:
                    if token.reading not in dictionary_readings[token.surface]:
                        findings.append(row("high", "corpus_reading_absent_from_dictionary", token.surface,
                                            token.reading, name, str(block_no), token.pos,
                                            " ".join(surfaces), "正解N-best経路が辞書にない可能性"))
                    elif token.reading not in dictionary_pos_readings.get((token.surface, token.pos), set()):
                        findings.append(row("medium", "corpus_pos_reading_not_in_dictionary", token.surface,
                                            token.reading, name, str(block_no), token.pos,
                                            " ".join(surfaces), "同一表層・完全一致品詞にはこの読みがない"))

                dependent_at_edge = token.pos[0] in {"助詞", "助動詞"} or token.pos[1] in {"接尾", "非自立"}
                if dependent_at_edge and (index == 0 or index == len(block) - 1):
                    edge = "先頭" if index == 0 else "末尾"
                    findings.append(row("review", "bert_target_at_block_edge", token.surface,
                                        token.reading, name, str(block_no), token.pos,
                                        " ".join(surfaces), f"BERT文脈が{edge}で欠落する可能性"))

    for (surfaces, index), occurrences in exact_contexts.items():
        labels = {item[2].reading for item in occurrences if item[2].reading}
        if len(labels) <= 1:
            continue
        token = occurrences[0][2]
        evidence = ", ".join(f"{name}:{block_no}={tok.reading}" for name, block_no, tok in occurrences[:12])
        findings.append(row("high", "identical_context_label_conflict", token.surface,
                            "/".join(sorted(labels)), "corpus", evidence, token.pos,
                            " ".join(surfaces), "完全に同じ表層列・対象位置で読みラベルが矛盾"))

    by_surface_pos: dict[tuple[str, tuple[str, ...]], Counter[str]] = defaultdict(Counter)
    for (surface, pos, reading), count in corpus_counts.items():
        if surface in heads and reading:
            by_surface_pos[(surface, pos)][reading] += count
    for (surface, pos), counts in sorted(by_surface_pos.items()):
        total = sum(counts.values())
        if len(counts) < 2 or total < 10:
            continue
        dominant, dominant_count = counts.most_common(1)[0]
        for reading, count in counts.items():
            if reading == dominant:
                continue
            if count <= 3 and count / total <= 0.10:
                findings.append(row("review", "rare_label_within_same_pos", surface, reading,
                                    "corpus", "", pos,
                                    detail=f"同一完全一致品詞で {reading}={count}, {dominant}={dominant_count}, total={total}"))

    unique = {}
    for finding in findings:
        key = tuple(finding.get(k, "") for k in ("risk", "kind", "surface", "reading", "source", "location", "context"))
        unique[key] = finding
    findings = sorted(unique.values(), key=lambda x: (
        x.get("risk", ""), x.get("kind", ""), x.get("surface", ""),
        x.get("source", ""), x.get("location", "")))
    summary = {
        "dictionary_files": [p.name for p in dictionary_paths],
        "dictionary_entries": len(entries), "bert_heads": len(heads),
        "corpus_blocks": len(all_blocks), "findings": len(findings),
        "by_risk": dict(Counter(f["risk"] for f in findings)),
        "by_kind": dict(Counter(f["kind"] for f in findings)),
    }
    return findings, summary


def main() -> None:
    parser = argparse.ArgumentParser(description="辞書・BERT head・MeCabコーパスの読み安全性を横断監査")
    parser.add_argument("--seed-dir", type=Path, required=True)
    parser.add_argument("--bert-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--dictionary", action="append", default=[])
    parser.add_argument("--corpus", action="append", default=[])
    args = parser.parse_args()
    dictionaries = args.dictionary or sorted(
        path.name for path in args.seed_dir.glob("*.csv")
        if path.name not in {"ai_output_dict.csv", "eng2kana.csv"})
    corpora = args.corpus or ["corpus_large", "autocorpus.txt", "autocorpus_jsut.txt"]
    findings, summary = audit(args.seed_dir, args.bert_dir, dictionaries, corpora)
    args.out_dir.mkdir(parents=True, exist_ok=True)
    fields = ["risk", "kind", "surface", "reading", "pos", "source", "location", "context", "detail"]
    with (args.out_dir / "reading_safety_findings.tsv").open("w", encoding="utf-8-sig", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields, delimiter="\t")
        writer.writeheader()
        writer.writerows(findings)
    (args.out_dir / "reading_safety_summary.json").write_text(
        json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(summary, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
