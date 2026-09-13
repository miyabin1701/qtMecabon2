from __future__ import annotations

import argparse
import json
import sqlite3
from datetime import datetime, timezone
from pathlib import Path


DEFAULT_DB = Path(
    r"D:\Mytool\qt\qtMecabon2\dist\qtMecabon2_public_release_test_20260903"
    r"\work\final\db\nbest_training.sqlite"
)
DEFAULT_OUT = Path(__file__).resolve().parents[2] / "work" / "seed" / "auto_collection_vocabulary.json"


def main() -> None:
    parser = argparse.ArgumentParser(
        description="CSV由来の自動収集語彙と明示的除外設定を再生成可能なJSONへ保存します。"
    )
    parser.add_argument("--db", type=Path, default=DEFAULT_DB)
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    args = parser.parse_args()

    con = sqlite3.connect(f"file:{args.db.as_posix()}?mode=ro", uri=True, timeout=30)
    vocab = [
        {
            "surface": surface,
            "readings": readings,
            "reading_count": reading_count,
            "part_of_speech": part_of_speech or "",
            "source_files": source_files or "",
            "enabled": bool(enabled),
        }
        for surface, readings, reading_count, part_of_speech, source_files, enabled
        in con.execute(
            "SELECT surface,readings,reading_count,part_of_speech,source_files,enabled "
            "FROM auto_collection_vocabulary ORDER BY surface"
        )
    ]
    exclusions = [
        {"surface": surface, "reason": reason}
        for surface, reason in con.execute(
            "SELECT surface,reason FROM bert_collection_exclusions ORDER BY surface"
        )
    ]
    con.close()

    payload = {
        "schema_version": 1,
        "generated_at_utc": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        "source": "MeCab CSV同一表層・複数読み抽出後の監査済み収集対象",
        "counts": {
            "all": len(vocab),
            "enabled": sum(x["enabled"] for x in vocab),
            "disabled": sum(not x["enabled"] for x in vocab),
            "explicit_exclusions": len(exclusions),
        },
        "vocabulary": vocab,
        "exclusions": exclusions,
    }
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(payload["counts"], ensure_ascii=False))


if __name__ == "__main__":
    main()
