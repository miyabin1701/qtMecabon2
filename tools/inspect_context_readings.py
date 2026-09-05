import sqlite3
import sys


db_path = sys.argv[1]
surfaces = sys.argv[2:]
with sqlite3.connect(db_path) as db:
    for surface in surfaces:
        print(f"## {surface}")
        rows = db.execute(
            """SELECT r.id, r.reading, r.confidence,
                      l.position, l.pos, l.surface
               FROM context_readings AS r
               LEFT JOIN context_links AS l ON l.reading_id = r.id
               WHERE r.surface = ?
               ORDER BY r.id, l.position""",
            (surface,),
        )
        for row in rows:
            print(row)
