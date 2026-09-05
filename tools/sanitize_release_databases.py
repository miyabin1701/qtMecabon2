#!/usr/bin/env python3
"""Remove or detect user text in databases prepared for a public release."""

from __future__ import annotations

import argparse
import sqlite3
from pathlib import Path


PRIVATE_TABLES = (
    (Path("work/final/db/context_reading.sqlite"), "context_test_cases"),
    (Path("work/final/db/vocabulary.sqlite"), "UnconfirmedLines"),
)


def row_count(database: Path, table: str) -> int:
    with sqlite3.connect(database) as connection:
        return int(connection.execute(f'SELECT COUNT(*) FROM "{table}"').fetchone()[0])


def sanitize(database: Path, table: str) -> None:
    with sqlite3.connect(database) as connection:
        connection.execute(f'DELETE FROM "{table}"')
        connection.commit()
        connection.execute("VACUUM")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, required=True, help="release staging directory")
    parser.add_argument("--sanitize", action="store_true", help="delete private rows before checking")
    args = parser.parse_args()

    failed = False
    for relative_path, table in PRIVATE_TABLES:
        database = args.root / relative_path
        if not database.is_file():
            print(f"Missing required release database: {database}")
            failed = True
            continue
        if args.sanitize:
            sanitize(database, table)
        count = row_count(database, table)
        print(f"{relative_path.as_posix()}:{table}={count}")
        if count:
            failed = True

    confirm_database = args.root / "work/final/db/confirm_requests.sqlite"
    if confirm_database.exists():
        print("confirm_requests.sqlite exists in staging but is excluded by the ZIP builder")

    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())

