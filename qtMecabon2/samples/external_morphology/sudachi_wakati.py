#!/usr/bin/env python3
"""SudachiPyをqtMecabon2の比較ログ向け2行形式にするサンプル。"""

import argparse
import sys

from sudachipy import dictionary, tokenizer


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--mode", choices=("A", "B", "C"), default="C")
    parser.add_argument("--dict", choices=("small", "core", "full"), default="core")
    args = parser.parse_args()
    mode = getattr(tokenizer.Tokenizer.SplitMode, args.mode)
    analyzer = dictionary.Dictionary(dict=args.dict).create()
    text = sys.stdin.buffer.read().decode("utf-8-sig")
    for line in text.splitlines():
        if not line.strip():
            continue
        morphemes = analyzer.tokenize(line.strip(), mode)
        print("Sudachi表層:", " ".join(m.surface() for m in morphemes))
        print("Sudachi読み:", " ".join(m.reading_form() for m in morphemes))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
