#!/usr/bin/env python3
"""SudachiPy stdin/stdout wrapper for qtMecabon2.

Receives UTF-8 text on stdin and emits compact surface/reading wakati lines.
"""

from __future__ import annotations

import argparse
import sys

from sudachipy import dictionary, tokenizer


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="SudachiPy wakati output wrapper")
    parser.add_argument(
        "--mode",
        choices=("A", "B", "C", "a", "b", "c"),
        default="C",
        help="Sudachi split mode (default: C)",
    )
    parser.add_argument(
        "--dict",
        choices=("small", "core", "full"),
        default="core",
        help="Sudachi dictionary package (default: core)",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    split_mode = {
        "A": tokenizer.Tokenizer.SplitMode.A,
        "B": tokenizer.Tokenizer.SplitMode.B,
        "C": tokenizer.Tokenizer.SplitMode.C,
    }[args.mode.upper()]

    text = sys.stdin.buffer.read().decode("utf-8-sig")
    analyzer = dictionary.Dictionary(dict=args.dict).create()

    output_lines: list[str] = []
    for source_line in text.splitlines():
        source_line = source_line.strip()
        if not source_line:
            continue
        morphemes = analyzer.tokenize(source_line, split_mode)
        surfaces = " ".join(m.surface() for m in morphemes)
        readings = " ".join(m.reading_form() for m in morphemes)
        output_lines.append(f"Sudachi表層: {surfaces}")
        output_lines.append(f"Sudachi読み: {readings}")
    if output_lines:
        sys.stdout.buffer.write(("\n".join(output_lines) + "\n").encode("utf-8"))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
