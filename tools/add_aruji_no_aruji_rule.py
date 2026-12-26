from pathlib import Path
import sqlite3, shutil
from datetime import datetime

DB = Path(r"D:\Mytool\qt\qtMecabon2\dist\qtMecabon2_public_release_test_20260903\work\final\db\context_reading.sqlite")
stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
backup = DB.with_name(DB.name + f".bak_{stamp}_before_主の主")
shutil.copy2(DB, backup)

con = sqlite3.connect(DB)
try:
    cur = con.cursor()
    rid = cur.execute(
        "SELECT id FROM context_readings WHERE surface=? AND reading=?",
        ("主", "アルジ"),
    ).fetchone()[0]
    for position in (-1, 1):
        cur.execute(
            "INSERT OR REPLACE INTO context_links(reading_id, position, pos, surface, weight) VALUES(?,?,?,?,?)",
            (rid, position, None, "の", 10),
        )
    con.commit()
finally:
    con.close()
print(f"backup={backup}")
print("added=の + 主 / 主 + の -> アルジ")
