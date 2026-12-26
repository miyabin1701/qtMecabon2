from pathlib import Path
import sqlite3, shutil
from datetime import datetime

DB = Path(r"D:\Mytool\qt\qtMecabon2\dist\qtMecabon2_public_release_test_20260903\work\final\db\context_reading.sqlite")
stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
backup = DB.with_name(DB.name + f".bak_{stamp}_before_hii_hajii_context")
shutil.copy2(DB, backup)

con = sqlite3.connect(DB)
try:
    cur = con.cursor()
    # Explicitly extend the existing instrument/music rule for 弾い=ヒイ.
    cur.execute(
        "UPDATE context_links SET surface=? WHERE reading_id=145 AND position=-1000",
        ("ギター,ピアノ,バイオリン,琴,弦,楽器,オルガン,ハープ,三味線,弦楽器,弓,ピール,フェシュピール,曲,課題曲,演奏",),
    )

    # Contextual 弾い=ハジイ for flicking/deflecting physical objects.
    row = cur.execute(
        "SELECT id FROM context_readings WHERE surface=? AND reading=?",
        ("弾い", "ハジイ"),
    ).fetchone()
    if row is None:
        cur.execute(
            "INSERT INTO context_readings(surface, reading, confidence) VALUES(?,?,?)",
            ("弾い", "ハジイ", 1),
        )
        rid = cur.lastrowid
    else:
        rid = row[0]
    cur.execute("DELETE FROM context_links WHERE reading_id=?", (rid,))
    cur.execute(
        "INSERT INTO context_links(reading_id, position, pos, surface, weight) VALUES(?,?,?,?,?)",
        (rid, -1, None, "鍵,額,指,爪,剣,刀,槍,弾丸,銃弾,攻撃,手,額", 8),
    )
    con.commit()
finally:
    con.close()

print(f"backup={backup}")
print("ヒイ context: 曲,課題曲,演奏 を追加")
print("ハジイ context: 鍵,額,指,爪,剣,刀,槍,弾丸,銃弾,攻撃,手")
