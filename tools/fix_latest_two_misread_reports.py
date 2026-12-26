from pathlib import Path
import shutil
import sqlite3
from datetime import datetime

DB = Path(r"D:\Mytool\qt\qtMecabon2\dist\qtMecabon2_public_release_test_20260903\work\final\db\context_reading.sqlite")
stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
backup = DB.with_name(DB.name + f".bak_{stamp}_before_latest_two_reports")
shutil.copy2(DB, backup)

con = sqlite3.connect(DB)
try:
    cur = con.cursor()
    # 弾い=ハジイ was an unconditional correction.  Keep the contextual
    # 弾い=ヒイ rule (instruments/bow), which covers the reported sentence.
    cur.execute("DELETE FROM context_links WHERE reading_id = 144")
    cur.execute("DELETE FROM context_readings WHERE id = 144")

    # 主 in 「冬の主」 means ヌシ.  The -2 relation points to 冬 in
    # 「冬 の 主」 and is more specific than the broad 主に=オモ rule.
    cur.execute(
        "UPDATE context_links SET surface=?, weight=? WHERE reading_id=? AND position=?",
        ("声,城,冬", 10, 142, -2),
    )
    con.commit()
finally:
    con.close()

print(f"backup={backup}")
print("disabled=弾い→ハジイ (unconditional)")
print("added=冬 + 主→ヌシ")
