#!/usr/bin/env python3
# coding: utf-8
"""
Neologd由来CSV（Neologd.csv / merged_from_neologd-*.csv）内で行頭に'#'を付けて
無効化した除外対象エントリを、対応する.removedファイル（安定キー照合用の除外対象リスト）へ
同期するスクリプト。

背景:
  - Neologd.csv は .gitignore 対象（neologdCsvDirから毎回自動生成される使い捨てファイル）。
    このファイルに直接'#'を付けても、gitに残らずマシンを跨いだ再現性がない。
  - merged_from_neologd-*.csv はgit管理下だが、将来的に元のseed csvから作り直す
    ケースに備えて.removedにも二重で記録しておくと安全。
  - BuildSysDicThread.cppのstableEntryKey()と同じロジック（surface + pos1..pos6 +
    base_form + reading + pronunciation。lid/rid/cost/accent/classは除外）でキーを
    生成し、既存の.removedとの重複を避けて追記する。

使い方:
  python sync_neologd_removed.py
  （このディレクトリ内のNeologd.csv・merged_from_neologd-*.csvを自動的に走査する）

注意:
  '#'を付けた行自体はCSVから削除しない（mecab-dict-indexの1行コメント機能により
  ビルド時は無視される。手動で残したい場合はそのままでよい）。
"""

import glob
import io
import os

SEED_DIR = os.path.dirname(os.path.abspath(__file__))


def stable_entry_key(fields):
    """BuildSysDicThread.cpp の stableEntryKey() と同一ロジック。
    surface + pos1..pos6 + base_form + reading + pronunciation を結合したタプルを返す。
    lid/rid/cost（fields[1:4]）とaccent/class（fields[13:15]）は版更新で変動するため除外。
    """
    if len(fields) < 13:
        return None
    return tuple([fields[0]] + fields[4:13])


def load_removed_keys(removed_path):
    keys = set()
    if not os.path.exists(removed_path):
        return keys
    with io.open(removed_path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            key = stable_entry_key(line.split(","))
            if key is not None:
                keys.add(key)
    return keys


def sync_file(csv_path):
    """csv_path内の'#'始まり行を走査し、未登録のものをcsv_path + '.removed'へ追記する。
    戻り値: 追加した件数
    """
    removed_path = csv_path + ".removed"
    existing_keys = load_removed_keys(removed_path)

    new_lines = []
    with io.open(csv_path, encoding="utf-8") as f:
        for raw in f:
            line = raw.rstrip("\n").strip()
            if not line.startswith("#"):
                continue
            body = line[1:].strip()
            if not body:
                continue
            fields = body.split(",")
            key = stable_entry_key(fields)
            if key is None:
                continue
            if key in existing_keys:
                continue
            new_lines.append(body)
            existing_keys.add(key)  # 同一ファイル内の重複追記も防ぐ

    if not new_lines:
        return 0

    with io.open(removed_path, "a", encoding="utf-8", newline="\n") as f:
        for line in new_lines:
            f.write(line + "\n")

    return len(new_lines)


def main():
    targets = []
    neologd_csv = os.path.join(SEED_DIR, "Neologd.csv")
    if os.path.exists(neologd_csv):
        targets.append(neologd_csv)
    targets.extend(sorted(glob.glob(os.path.join(SEED_DIR, "merged_from_neologd-*.csv"))))

    if not targets:
        print("対象ファイルが見つかりません（Neologd.csv / merged_from_neologd-*.csv）")
        return

    total = 0
    for path in targets:
        added = sync_file(path)
        total += added
        name = os.path.basename(path)
        if added:
            print(f"  {name}: {added} 件を .removed へ追記")
        else:
            print(f"  {name}: 変更なし")

    print(f"合計 {total} 件追加")


if __name__ == "__main__":
    main()
