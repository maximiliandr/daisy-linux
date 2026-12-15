"""Local history of explicit in-app checks, keyed by the enrolled reference bank."""
import sqlite3
import time
from contextlib import closing

THRESHOLD = 12


def compare(api, refs, sample, prepared, matcher):
    if not api['clear_frame'](api['clarity'](sample)):
        return 'quality', None
    if any(item['sha256'] == sample['sha256'] for item in refs):
        return 'duplicate', None
    with prepared(matcher, refs) as process:
        rows = process.score(sample)
    if len(rows) != len(refs) or any(len(row) != 5 for row in rows):
        raise ValueError('incomplete scores')
    best = max(max(row) for row in rows)
    return ('match' if best >= THRESHOLD else 'miss'), best


def record(path, slot, bank, finger, count, outcome, score):
    with closing(sqlite3.connect(path)) as db, db:
        db.execute("""CREATE TABLE IF NOT EXISTS checks (
            id INTEGER PRIMARY KEY, at INTEGER NOT NULL, slot INTEGER NOT NULL,
            bank TEXT NOT NULL, finger INTEGER NOT NULL, refs INTEGER NOT NULL,
            outcome TEXT NOT NULL, score INTEGER, threshold INTEGER NOT NULL)""")
        db.execute('INSERT INTO checks(at,slot,bank,finger,refs,outcome,score,threshold) VALUES(?,?,?,?,?,?,?,?)',
                   (int(time.time()), slot, bank, finger, count, outcome, score, THRESHOLD))


def history(path, slot, bank):
    if not path.exists():
        return []
    with closing(sqlite3.connect(path.as_uri()+'?mode=ro', uri=True)) as db:
        db.row_factory = sqlite3.Row
        rows = db.execute("""SELECT id,at,finger,refs,outcome,score,threshold FROM checks
                            WHERE slot=? AND bank=? ORDER BY id DESC LIMIT 20""", (slot, bank))
        return [dict(row) for row in rows]
