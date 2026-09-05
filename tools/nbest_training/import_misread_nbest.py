#!/usr/bin/env python3
"""Import conservatively labelled MeCab N-best groups from a misread report."""

from __future__ import annotations

import argparse
import ctypes
import csv
import hashlib
import json
import re
import sqlite3
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path


BLOCK_RE = re.compile(r"(?m)^====\s+(.+?)\s+====\s*$")
READ_RE = re.compile(r"^【読み】(.*)$")
COMMENT_RE = re.compile(r"^【コメント】(.*)$")
RAW_RE = re.compile(r"^\s*変換前原文:\s*(.*)$")


def kata(text: str) -> str:
    out = []
    for ch in text:
        code = ord(ch)
        if 0x3041 <= code <= 0x3096:
            out.append(chr(code + 0x60))
        elif 0x30A1 <= code <= 0x30FA:
            out.append(ch)
        elif ch in "ヵヶゝゞヽヾー":
            out.append(ch)
    return "".join(out)


def correct_comment_reading(comment: str) -> str:
    # 対応履歴が同じコメント行へ追記されている場合、先頭のユーザー入力だけを正解根拠にする。
    head = re.split(r"✅|☑|【|\(|（|※", comment, maxsplit=1)[0]
    return kata(head)


def plain_read_line(text: str) -> str:
    return text.replace(" ", "").replace("　", "").strip()


@dataclass
class ReportItem:
    timestamp: str
    comment: str
    previous: str
    target: str
    following: str
    source_offset: int


def parse_report(path: Path) -> list[ReportItem]:
    text = path.read_text(encoding="utf-8-sig")
    matches = list(BLOCK_RE.finditer(text))
    items: list[ReportItem] = []
    for i, match in enumerate(matches):
        end = matches[i + 1].start() if i + 1 < len(matches) else len(text)
        lines = text[match.end():end].splitlines()
        comment = ""
        readings: list[dict[str, str]] = []
        current = -1
        for line in lines:
            cm = COMMENT_RE.match(line)
            if cm:
                comment = cm.group(1).strip()
                continue
            rm = READ_RE.match(line)
            if rm:
                readings.append({"shown": plain_read_line(rm.group(1)), "raw": ""})
                current = len(readings) - 1
                continue
            raw = RAW_RE.match(line)
            if raw and current >= 0:
                readings[current]["raw"] = raw.group(1).strip()
        if not comment or not readings:
            continue
        target_idx = len(readings) // 2
        values = [(r["raw"] or r["shown"]) for r in readings]
        items.append(ReportItem(
            timestamp=match.group(1).strip(),
            comment=comment,
            previous=values[target_idx - 1] if target_idx > 0 else "",
            target=values[target_idx],
            following=values[target_idx + 1] if target_idx + 1 < len(values) else "",
            source_offset=match.start(),
        ))
    return items


class MecabNode(ctypes.Structure):
    pass


MecabNodePtr = ctypes.POINTER(MecabNode)
MecabNode._fields_ = [
    ("prev", MecabNodePtr), ("next", MecabNodePtr),
    ("enext", MecabNodePtr), ("bnext", MecabNodePtr),
    ("rpath", ctypes.c_void_p), ("lpath", ctypes.c_void_p),
    ("surface", ctypes.c_void_p), ("feature", ctypes.c_char_p),
    ("id", ctypes.c_uint), ("length", ctypes.c_ushort), ("rlength", ctypes.c_ushort),
    ("rcAttr", ctypes.c_ushort), ("lcAttr", ctypes.c_ushort), ("posid", ctypes.c_ushort),
    ("char_type", ctypes.c_ubyte), ("stat", ctypes.c_ubyte), ("isbest", ctypes.c_ubyte),
    ("alpha", ctypes.c_float), ("beta", ctypes.c_float), ("prob", ctypes.c_float),
    ("wcost", ctypes.c_short), ("cost", ctypes.c_long),
]


def run_nbest(lib_path: Path, dic_dir: Path, texts: list[str], count: int) -> list[list[dict]]:
    lib = ctypes.WinDLL(str(lib_path))
    lib.mecab_model_new.argtypes = [ctypes.c_int, ctypes.POINTER(ctypes.c_char_p)]
    lib.mecab_model_new.restype = ctypes.c_void_p
    lib.mecab_model_destroy.argtypes = [ctypes.c_void_p]
    lib.mecab_model_new_tagger.argtypes = [ctypes.c_void_p]
    lib.mecab_model_new_tagger.restype = ctypes.c_void_p
    lib.mecab_model_new_lattice.argtypes = [ctypes.c_void_p]
    lib.mecab_model_new_lattice.restype = ctypes.c_void_p
    lib.mecab_destroy.argtypes = [ctypes.c_void_p]
    lib.mecab_lattice_destroy.argtypes = [ctypes.c_void_p]
    lib.mecab_lattice_clear.argtypes = [ctypes.c_void_p]
    lib.mecab_lattice_set_sentence.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lib.mecab_lattice_set_request_type.argtypes = [ctypes.c_void_p, ctypes.c_int]
    lib.mecab_parse_lattice.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    lib.mecab_parse_lattice.restype = ctypes.c_int
    lib.mecab_lattice_get_bos_node.argtypes = [ctypes.c_void_p]
    lib.mecab_lattice_get_bos_node.restype = MecabNodePtr
    lib.mecab_lattice_next.argtypes = [ctypes.c_void_p]
    lib.mecab_lattice_next.restype = ctypes.c_int
    lib.mecab_model_transition_cost.argtypes = [ctypes.c_void_p, ctypes.c_ushort, ctypes.c_ushort]
    lib.mecab_model_transition_cost.restype = ctypes.c_int

    rc_path = dic_dir.parent / "etc" / "mecabrc"
    model_args = [b"mecab", b"-d", str(dic_dir).encode("utf-8"), b"-r", str(rc_path).encode("utf-8")]
    argv = (ctypes.c_char_p * len(model_args))(*model_args)
    model = lib.mecab_model_new(len(model_args), argv)
    if not model:
        raise RuntimeError("mecab_model_new failed")
    tagger = lib.mecab_model_new_tagger(model)
    lattice = lib.mecab_model_new_lattice(model)
    if not tagger or not lattice:
        raise RuntimeError("failed to create MeCab tagger/lattice")

    groups: list[list[dict]] = []
    try:
        for text in texts:
            sentence = text.replace("\r", " ").replace("\n", " ").encode("utf-8")
            lib.mecab_lattice_clear(lattice)
            lib.mecab_lattice_set_sentence(lattice, sentence)
            lib.mecab_lattice_set_request_type(lattice, 2)  # MECAB_NBEST
            if not lib.mecab_parse_lattice(tagger, lattice):
                raise RuntimeError(f"MeCab parse failed: {text[:40]}")
            candidates: list[dict] = []
            for _ in range(count):
                tokens: list[dict] = []
                total_cost = 0
                previous_rc = 0
                has_previous = False
                node_ptr = lib.mecab_lattice_get_bos_node(lattice)
                while node_ptr:
                    node = node_ptr.contents
                    if node.stat == 2:  # BOS
                        previous_rc = node.rcAttr
                        has_previous = True
                    elif node.stat != 3:  # not EOS
                        transition = lib.mecab_model_transition_cost(model, previous_rc, node.lcAttr) if has_previous else 0
                        surface = ctypes.string_at(node.surface, node.length).decode("utf-8")
                        feature = node.feature.decode("utf-8")
                        fields = feature.split(",")
                        reading = fields[7] if len(fields) > 7 and fields[7] != "*" else surface
                        tokens.append({"surface": surface, "feature": feature, "reading": reading,
                                       "word_cost": int(node.wcost), "transition_cost": int(transition)})
                        total_cost += int(node.wcost) + int(transition)
                        previous_rc = node.rcAttr
                        has_previous = True
                    node_ptr = node.next
                if tokens:
                    candidates.append({"surface": "".join(t["surface"] for t in tokens),
                                       "reading": "".join(t["reading"] for t in tokens),
                                       "path_cost": total_cost, "tokens": tokens})
                if not lib.mecab_lattice_next(lattice):
                    break
            groups.append(candidates)
    finally:
        lib.mecab_lattice_destroy(lattice)
        lib.mecab_destroy(tagger)
        lib.mecab_model_destroy(model)
    return groups


def matching_surface(candidate: dict, correct_reading: str) -> str | None:
    token_reads = [kata(t["reading"]) for t in candidate["tokens"]]
    joined = "".join(token_reads)
    pos = joined.find(correct_reading)
    if pos < 0 or joined.find(correct_reading, pos + 1) >= 0:
        return None
    end = pos + len(correct_reading)
    cursor = 0
    selected: list[str] = []
    for token, reading in zip(candidate["tokens"], token_reads):
        token_end = cursor + len(reading)
        if token_end > pos and cursor < end:
            selected.append(token["surface"])
        cursor = token_end
    return "".join(selected) or None


def create_schema(db: sqlite3.Connection) -> None:
    db.executescript("""
    PRAGMA foreign_keys=ON;
    CREATE TABLE IF NOT EXISTS imports (
      id INTEGER PRIMARY KEY,
      source_report TEXT NOT NULL,
      source_offset INTEGER NOT NULL,
      report_timestamp TEXT,
      correct_reading TEXT NOT NULL,
      target_surface TEXT NOT NULL,
      previous_text TEXT,
      target_text TEXT NOT NULL,
      following_text TEXT,
      context_text TEXT NOT NULL,
      dictionary_sha256 TEXT NOT NULL,
      nbest_count INTEGER NOT NULL,
      provenance TEXT NOT NULL DEFAULT 'misread_report_auto',
      db_correction_wrong INTEGER NOT NULL DEFAULT 0,
      created_at TEXT NOT NULL,
      UNIQUE(source_report, source_offset, dictionary_sha256)
    );
    CREATE TABLE IF NOT EXISTS candidates (
      id INTEGER PRIMARY KEY,
      import_id INTEGER NOT NULL REFERENCES imports(id) ON DELETE CASCADE,
      rank INTEGER NOT NULL,
      path_cost INTEGER NOT NULL,
      cost_delta INTEGER NOT NULL,
      surface_text TEXT NOT NULL,
      reading_text TEXT NOT NULL,
      tokens_json TEXT NOT NULL,
      is_correct INTEGER NOT NULL CHECK(is_correct IN (0,1)),
      UNIQUE(import_id, rank)
    );
    CREATE INDEX IF NOT EXISTS idx_candidates_import ON candidates(import_id);
    CREATE INDEX IF NOT EXISTS idx_candidates_correct ON candidates(is_correct);
    """)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--report", type=Path, required=True)
    ap.add_argument("--libmecab", type=Path, required=True)
    ap.add_argument("--dic", type=Path, required=True)
    ap.add_argument("--db", type=Path, required=True)
    ap.add_argument("--unresolved", type=Path, required=True)
    ap.add_argument("--nbest", type=int, default=20)
    args = ap.parse_args()

    items = parse_report(args.report)
    groups = run_nbest(args.libmecab, args.dic, [x.target for x in items], args.nbest)
    dic_hash = hashlib.sha256((args.dic / "sys.dic").read_bytes()).hexdigest()
    args.db.parent.mkdir(parents=True, exist_ok=True)
    db = sqlite3.connect(args.db)
    create_schema(db)
    unresolved: list[list[str]] = []
    inserted = 0

    for item, candidates in zip(items, groups):
        correct = correct_comment_reading(item.comment)
        reason = ""
        if not correct or len(correct) < 2:
            reason = "正解コメントをカナ読みに正規化できない／短すぎる"
        matches: list[tuple[int, str]] = []
        if not reason:
            for idx, cand in enumerate(candidates):
                surface = matching_surface(cand, correct)
                if surface:
                    matches.append((idx, surface))
            if not matches:
                reason = f"N-best {args.nbest}件に正解読みなし"
            elif len(matches) == len(candidates):
                reason = "全候補が正解読みを含み順位学習に使えない"
            elif len({surface for _, surface in matches}) != 1:
                reason = "正解読みへ対応する表層範囲が候補間で不一致"

        if reason:
            unresolved.append([item.timestamp, item.comment, item.previous, item.target,
                               item.following, reason, str(len(matches))])
            continue

        target_surface = matches[0][1]
        context = "".join(x for x in (item.previous, item.target, item.following) if x)
        now = datetime.now().astimezone().isoformat(timespec="seconds")
        cur = db.execute("""
          INSERT OR IGNORE INTO imports
          (source_report,source_offset,report_timestamp,correct_reading,target_surface,
           previous_text,target_text,following_text,context_text,dictionary_sha256,nbest_count,created_at)
          VALUES (?,?,?,?,?,?,?,?,?,?,?,?)
        """, (str(args.report), item.source_offset, item.timestamp, correct, target_surface,
              item.previous, item.target, item.following, context, dic_hash, args.nbest, now))
        if cur.rowcount == 0:
            continue
        import_id = cur.lastrowid
        best_cost = candidates[0]["path_cost"]
        correct_indexes = {idx for idx, _ in matches}
        for rank, cand in enumerate(candidates, 1):
            db.execute("""
              INSERT INTO candidates
              (import_id,rank,path_cost,cost_delta,surface_text,reading_text,tokens_json,is_correct)
              VALUES (?,?,?,?,?,?,?,?)
            """, (import_id, rank, cand["path_cost"], cand["path_cost"] - best_cost,
                  cand["surface"], cand["reading"], json.dumps(cand["tokens"], ensure_ascii=False),
                  1 if rank - 1 in correct_indexes else 0))
        inserted += 1

    db.commit()
    db.close()
    args.unresolved.parent.mkdir(parents=True, exist_ok=True)
    with args.unresolved.open("w", encoding="utf-8-sig", newline="") as f:
        writer = csv.writer(f, delimiter="\t")
        writer.writerow(["日時", "正解コメント", "前文", "対象文", "後文", "未確定理由", "一致候補数"])
        writer.writerows(unresolved)

    print(f"report_items={len(items)} imported={inserted} unresolved={len(unresolved)}")
    print(f"db={args.db}")
    print(f"unresolved={args.unresolved}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
