#!/usr/bin/env python3
"""Compare the frontend's own fast-pick results with the native fast picker's
results for the same exported contacts.

Usage: compare_picks.py frontend_contacts.json native_replay.json
Exits non-zero on any disagreement.
"""
import json
import sys


def main():
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    with open(sys.argv[1]) as f:
        js = json.load(f)
    with open(sys.argv[2]) as f:
        native = json.load(f)

    js_contacts = js.get("contacts", [])
    native_results = native.get("results", [])
    if len(js_contacts) != len(native_results):
        print(f"contact count differs: frontend {len(js_contacts)} "
              f"native {len(native_results)}", file=sys.stderr)
        return 1

    bad = 0
    inside = 0
    empty = 0
    for i, (c, r) in enumerate(zip(js_contacts, native_results)):
        nf = r["fast"]
        jf = c.get("fast")
        if jf is None:
            print(f"contact {i} has no frontend pick", file=sys.stderr)
            return 1
        if jf["status"] == "inside":
            inside += 1
        else:
            empty += 1
        if (jf["status"] != nf["status"] or jf["row"] != nf["row"]
                or jf["col"] != nf["col"]):
            bad += 1
            if bad <= 10:
                print(f"contact {i} sx={c['sx']:.6f} sy={c['sy']:.6f}: "
                      f"frontend {jf} vs native {nf}", file=sys.stderr)
        # The frontend's in-page per-cell check must also have passed.
        if c.get("check") is False:
            print(f"contact {i} failed the in-page per-cell check", file=sys.stderr)
            return 1

    print(f"compared {len(js_contacts)} contacts "
          f"({inside} inside, {empty} empty); {bad} frontend/native mismatches")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
