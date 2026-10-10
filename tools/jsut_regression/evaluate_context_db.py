#!/usr/bin/env python3
"""Evaluate ContextReadingDb corrections against JSUT kana_level0."""

from __future__ import annotations

import argparse, csv, json, sqlite3, subprocess
from dataclasses import dataclass
from pathlib import Path
from jsut_regression import DEFAULT_JSUT, DEFAULT_RELEASE, edit_distance, load_jsut, normalize_reading, target_reading_variants

LINK_MAX, ANY_FORWARD, ANY_BACKWARD = 15, 1000, -1000


def decode_db(value):
    if not isinstance(value, bytes): return value
    for encoding in ("utf-8", "cp932"):
        try: return value.decode(encoding)
        except UnicodeDecodeError: pass
    return value.decode("utf-8", errors="replace")


@dataclass
class Token:
    surface: str
    feature: str
    posid: str
    @property
    def fields(self): return self.feature.split(",")
    @property
    def base(self):
        f = self.fields; return f[6] if len(f) > 6 and f[6] not in ("", "*") else self.surface
    @property
    def reading(self):
        f = self.fields; return f[7] if len(f) > 7 and f[7] not in ("", "*") else self.surface
    @property
    def pronunciation(self):
        f = self.fields; return f[8] if len(f) > 8 and f[8] not in ("", "*") else self.reading


def run_mecab(exe: Path, dicdir: Path, sentences: list[str]) -> list[list[Token]]:
    cmd = [str(exe), "-r", str(dicdir / "dicrc"), "-d", str(dicdir),
           r"-F%m\t%H\t%h\n", r"-EEOS\n"]
    proc = subprocess.run(cmd, input=("\n".join(sentences) + "\n").encode(),
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if proc.returncode: raise RuntimeError(proc.stderr.decode(errors="replace"))
    blocks, current = [], []
    for line in proc.stdout.decode().splitlines():
        if line == "EOS": blocks.append(current); current = []; continue
        parts = line.split("\t", 2)
        if len(parts) == 3: current.append(Token(*parts))
    if len(blocks) != len(sentences): raise RuntimeError(f"MeCab blocks: {len(blocks)}/{len(sentences)}")
    return blocks


def load_rules(path: Path):
    con = sqlite3.connect(f"file:{path.resolve().as_posix()}?mode=ro", uri=True); con.text_factory = bytes
    rules = {}
    for rid, surface, reading, confidence in con.execute("SELECT id,surface,reading,confidence FROM context_readings ORDER BY id"):
        rules.setdefault(decode_db(surface), []).append({"id": rid, "reading": decode_db(reading), "confidence": confidence, "links": []})
    by_id = {item["id"]: item for values in rules.values() for item in values}
    for rid, position, pos, surface, weight in con.execute("SELECT reading_id,position,pos,surface,weight FROM context_links"):
        if rid in by_id: by_id[rid]["links"].append((position, decode_db(pos) if pos else "", decode_db(surface) if surface else "", weight))
    con.close(); return rules


def value_hit(spec: str, actual: str) -> bool:
    if not spec or not actual: return False
    for candidate in spec.split(","):
        if candidate == actual: return True
        if candidate.startswith("@ENDS:") and candidate.endswith("@") and actual.endswith(candidate[6:-1]): return True
    return False


def lookup(candidates, token: Token, prev: list[Token], nxt: list[Token]):
    if not candidates: return "", None
    default = sorted(candidates, key=lambda c: (-c["confidence"], c["id"]))
    generated_default = default[0]["confidence"] > 1 and (
        len(default) == 1 or default[0]["confidence"] > default[1]["confidence"])
    scored = []
    for cand in candidates:
        score = 0
        for position, pos_spec, surface_spec, weight in cand["links"]:
            surface_score, pos_score = (weight, weight) if weight is not None else (4, 2)
            if position in (ANY_FORWARD, ANY_BACKWARD):
                values = nxt if position == ANY_FORWARD else prev
                if surface_spec and any(value_hit(surface_spec, item.base) for item in values): score += surface_score
                elif pos_spec and any(item.posid in pos_spec.split(",") for item in values): score += pos_score
                continue
            actual_pos, actual_surface = (token.posid, "") if position == 0 else ("", "")
            if position < 0 and -position <= len(prev): actual_pos, actual_surface = prev[-position-1].posid, prev[-position-1].base
            elif position > 0 and position <= len(nxt): actual_pos, actual_surface = nxt[position-1].posid, nxt[position-1].base
            if value_hit(surface_spec, actual_surface): score += surface_score
            elif pos_spec and actual_pos in pos_spec.split(","): score += pos_score
        scored.append((score, cand["confidence"], -cand["id"], cand))
    scores = {item[3]["reading"]: item[0] for item in scored}
    if generated_default:
        selected, best_minority = default[0], 0
        for cand in candidates:
            if cand is selected: continue
            score = scores[cand["reading"]]
            if score > best_minority and score > scores[selected["reading"]]: selected, best_minority = cand, score
        return ("", None) if selected["reading"] == token.reading else (selected["reading"], selected["id"])
    best = max(scored); best_score, selected = best[0], best[3]
    original = next((item for item in scored if item[3]["reading"] == token.reading), None)
    if best_score <= 0 and not generated_default: return "", None
    if original and original[0] == best_score: return "", None
    if selected["reading"] == token.reading: return "", None
    return selected["reading"], selected["id"]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__); ap.add_argument("--jsut-root", type=Path, default=DEFAULT_JSUT); ap.add_argument("--release", type=Path, default=DEFAULT_RELEASE); ap.add_argument("--db", type=Path); ap.add_argument("--report", type=Path); args = ap.parse_args()
    dicdir = args.release / "work" / "final"; dbpath = args.db or dicdir / "db" / "context_reading.sqlite"; report = args.report or args.release / "work" / "jsut_regression" / "jsut_context_db.tsv"
    samples = load_jsut(args.jsut_root / "text_kana" / "basic5000.yaml", None, None)
    blocks = run_mecab(args.release / "mecab.exe", dicdir, [row[1] for row in samples]); rules = load_rules(dbpath)
    rows, totals, rule_stats = [], {"improved": 0, "regressed": 0, "unchanged": 0, "hit_sentences": 0, "hits": 0}, {}
    for (sample_id, text, expected, _), tokens in zip(samples, blocks):
        en = normalize_reading(expected)
        original = [token.pronunciation for token in tokens]; corrected = list(original); hits = []
        for i, token in enumerate(tokens):
            reading, rid = lookup(rules.get(token.surface, []), token, list(reversed(tokens[max(0,i-LINK_MAX):i])), tokens[i+1:i+1+LINK_MAX])
            if reading:
                variants = target_reading_variants(reading)
                corrected[i] = next((value for value in variants if value in en), reading)
                hits.append((rid, token.surface, token.reading, reading))
        if not hits: continue
        totals["hit_sentences"] += 1; totals["hits"] += len(hits)
        before = edit_distance(en, normalize_reading("".join(original))); after = edit_distance(en, normalize_reading("".join(corrected)))
        outcome = "improved" if after < before else "regressed" if after > before else "unchanged"; totals[outcome] += 1
        for rid, _, _, _ in hits: rule_stats.setdefault(rid, {"improved":0,"regressed":0,"unchanged":0})[outcome] += 1
        rows.append({"outcome":outcome,"sample_id":sample_id,"source_text":text,"expected":expected,"before":before,"after":after,"corrections":" | ".join(f"id={rid}:{s}/{old}>{new}" for rid,s,old,new in hits)})
    report.parent.mkdir(parents=True, exist_ok=True)
    with report.open("w", encoding="utf-8-sig", newline="") as f:
        fields=["outcome","sample_id","source_text","expected","before","after","corrections"]; w=csv.DictWriter(f,fieldnames=fields,delimiter="\t"); w.writeheader(); w.writerows(sorted(rows,key=lambda r:({"regressed":0,"improved":1,"unchanged":2}[r["outcome"]],r["sample_id"])))
    harmful={str(rid):stat for rid,stat in rule_stats.items() if stat["regressed"]>stat["improved"]}
    print(json.dumps({**totals,"harmful_rules":harmful,"report":str(report)},ensure_ascii=False,indent=2)); return 0


if __name__ == "__main__": raise SystemExit(main())
