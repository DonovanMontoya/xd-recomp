#!/usr/bin/env python3
"""Collects the shader pipelines earlier runs met into initial_pipeline_cache.db.

The renderer remembers each pipeline's GX state in pipeline_cache.db. When this seed sits
next to xd-native, a new profile starts with that list and compiles it in the background,
so a first run does not stop at each new effect. It is learned from play, so it stays
under build/ with the module it belongs to.

Pipelines compile in order of first use. Test runs that start from a save count frames
from zero, so list a run of the opening first: later sources queue behind it.

    python3 scripts/port_shader_seed.py --out build/port/guest PROFILE_OR_DB...
"""
import argparse
import contextlib
import sqlite3
from pathlib import Path

NAME = "initial_pipeline_cache.db"
COLUMNS = "type, hash, config_version, config_size, config, first_frame_used"


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("source", nargs="+", type=Path, help="pipeline_cache.db, or a folder that holds one")
    parser.add_argument("--out", type=Path, required=True, help="folder of xd-native")
    args = parser.parse_args()
    schema, rows = None, {}
    for order, source in enumerate(args.source):
        path = source / "pipeline_cache.db" if source.is_dir() else source
        if not path.is_file():
            raise SystemExit(f"not found: {path}")
        with contextlib.closing(sqlite3.connect(f"{path.resolve().as_uri()}?mode=ro", uri=True)) as db:
            found = ([r[0] for r in db.execute("SELECT value FROM aurora_schema")],
                     [r[0] for r in db.execute("SELECT sql FROM sqlite_master WHERE sql IS NOT NULL ORDER BY rowid")])
            if schema not in (None, found):
                raise SystemExit(f"{path}: different cache schema")
            schema = found
            for row in db.execute(f"SELECT {COLUMNS} FROM pipeline_cache"):
                row = (*row[:5], min(row[5], 999_999) + order * 1_000_000)
                old = rows.get(row[:2])
                # Newest configuration version, earliest use.
                if old is None or row[2] > old[2]:
                    rows[row[:2]] = row
                elif row[2] == old[2] and row[5] < old[5]:
                    rows[row[:2]] = row
    # Aurora skips versions other than its own; keep only the newest of each type.
    newest = {}
    for row in rows.values():
        newest[row[0]] = max(newest.get(row[0], 0), row[2])
    kept = sorted((r for r in rows.values() if r[2] == newest[r[0]]), key=lambda r: (r[5], r[0], r[1]))
    target = args.out / NAME
    partial = target.with_suffix(".partial")
    partial.unlink(missing_ok=True)
    with contextlib.closing(sqlite3.connect(partial)) as db:
        for sql in schema[1]:
            db.execute(sql)
        db.executemany("INSERT INTO aurora_schema VALUES (?)", [(v,) for v in schema[0]])
        db.executemany(f"INSERT INTO pipeline_cache ({COLUMNS}) VALUES (?, ?, ?, ?, ?, ?)", kept)
        db.commit()
        db.execute("VACUUM")
    partial.replace(target)
    print(f"{target}: {len(kept)} pipelines, {target.stat().st_size >> 10} KiB")


if __name__ == "__main__":
    main()
