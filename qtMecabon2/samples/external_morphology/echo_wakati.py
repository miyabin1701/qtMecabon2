#!/usr/bin/env python3
"""qtMecabon2外部形態素解析テスト用の最小サンプル。"""

import sys


def main() -> int:
    # qtMecabon2は原文をUTF-8でstdinへ渡し、stdoutをUTF-8として表示する。
    text = sys.stdin.buffer.read().decode("utf-8-sig")
    words = text.replace("\r", "").replace("\n", " ").split()
    print("サンプル表層:", " ".join(words))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
