#!/usr/bin/env python3
"""Run a morphology command once per Japanese sentence for context testing."""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path


BOUNDARY = re.compile(r"([\u3002\uff01\uff1f!?]+(?:[\u300d\u300f\u3011\u3015\uff3d]*) )".replace(" )", ")"))


def split_sentences(text: str) -> list[str]:
    parts: list[str] = []
    start = 0
    for match in BOUNDARY.finditer(text):
        end = match.end()
        value = text[start:end].strip()
        if value:
            parts.append(value)
        start = end
    tail = text[start:].strip()
    if tail:
        parts.append(tail)
    return parts


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", nargs="+", help="MeCab-compatible analyzer command")
    parser.add_argument("--text")
    parser.add_argument("--input", type=Path)
    args = parser.parse_args()
    if args.text is not None and args.input:
        parser.error("--text and --input cannot be used together")
    source = args.text if args.text is not None else (
        args.input.read_text(encoding="utf-8") if args.input else sys.stdin.read())
    for index, sentence in enumerate(split_sentences(source), 1):
        result = subprocess.run(args.command, input=sentence + "\n", text=True,
                                encoding="utf-8", stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, check=False)
        print(f"=== sentence {index} ===\n{sentence}")
        print(result.stdout, end="" if result.stdout.endswith("\n") else "\n")
        if result.returncode:
            print(result.stderr, file=sys.stderr, end="")
            return result.returncode
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
