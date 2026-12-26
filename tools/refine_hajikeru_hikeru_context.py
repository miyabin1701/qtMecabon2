from pathlib import Path
import sqlite3, shutil
from datetime import datetime

DB = Path(r"D:\Mytool\qt\qtMecabon2\dist\qtMecabon2_public_release_test_20260903\work\final\db\context_reading.sqlite")
stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
backup = DB.with_name(DB.name + f".bak_{stamp}_before_弾ける_context")
shutil.copy2(DB, backup)

con = sqlite3.connect(DB)
try:
    cur = con.cursor()
    # Remove broad/unconditional entries created for this report, then add
    # both readings with narrow context conditions.
    cur.execute("DELETE FROM context_links WHERE reading_id IN (SELECT id FROM context_readings WHERE surface=? AND reading IN (?,?))", ("弾ける", "ハジケル", "ヒケル"))
    cur.execute("DELETE FROM context_readings WHERE surface=? AND reading IN (?,?)", ("弾ける", "ハジケル", "ヒケル"))
    cur.execute("INSERT INTO context_readings(surface, reading, confidence) VALUES(?,?,?)", ("弾ける", "ハジケル", 2))
    haj = cur.lastrowid
    cur.execute("INSERT INTO context_links VALUES(?,?,?,?,?)", (haj, -2, None, "魔力", 10))
    cur.execute("INSERT INTO context_links VALUES(?,?,?,?,?)", (haj, 1, None, "音", 10))
    cur.execute("INSERT INTO context_readings(surface, reading, confidence) VALUES(?,?,?)", ("弾ける", "ヒケル", 1))
    hik = cur.lastrowid
    cur.execute("INSERT INTO context_links VALUES(?,?,?,?,?)", (hik, -1, None, "ピアノ,ギター,バイオリン,琴,楽器,弦,フェシュピール", 8))
    con.commit()
finally:
    con.close()
print(f"backup={backup}")
print("弾ける: 魔力...音→ハジケル / 楽器→ヒケル")
