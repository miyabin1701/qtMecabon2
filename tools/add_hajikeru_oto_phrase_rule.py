from pathlib import Path
import sqlite3, shutil
from datetime import datetime

DB = Path(r"D:\Mytool\qt\qtMecabon2\dist\qtMecabon2_public_release_test_20260903\work\final\db\context_reading.sqlite")
stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
backup = DB.with_name(DB.name + f".bak_{stamp}_before_弾ける音")
shutil.copy2(DB, backup)

con = sqlite3.connect(DB)
try:
    cur = con.cursor()
    cur.execute(
        "INSERT OR IGNORE INTO context_readings(surface, reading, confidence) VALUES(?,?,?)",
        ("弾ける音", "ハジケルオト", 3),
    )
    con.commit()
finally:
    con.close()
print(f"backup={backup}")
print("added=弾ける音→ハジケルオト")
