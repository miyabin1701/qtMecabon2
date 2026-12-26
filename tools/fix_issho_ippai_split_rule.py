from pathlib import Path
import sqlite3, shutil
from datetime import datetime

DB = Path(r"D:\Mytool\qt\qtMecabon2\dist\qtMecabon2_public_release_test_20260903\work\final\db\context_reading.sqlite")
stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
backup = DB.with_name(DB.name + f".bak_{stamp}_before_一勝_split_rule")
shutil.copy2(DB, backup)

con = sqlite3.connect(DB)
try:
    cur = con.cursor()
    # MeCab splits 一勝一敗 as 一 / 勝 / 一敗.  Select イッ only when
    # the following token is 勝, leaving ordinary 一 readings unchanged.
    cur.execute(
        "DELETE FROM context_links WHERE reading_id=? AND position=?",
        (46, 1),
    )
    cur.execute(
        "INSERT INTO context_links(reading_id, position, pos, surface, weight) VALUES(?,?,?,?,?)",
        (46, 1, None, "勝", 10),
    )
    con.commit()
finally:
    con.close()
print(f"backup={backup}")
print("added=一 + 勝→イッ")
