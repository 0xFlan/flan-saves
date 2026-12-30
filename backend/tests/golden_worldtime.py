#!/usr/bin/env python3
"""Golden tests for World time of day and days later: Flan Saves' C engine (g6tool japply, {"world": {"time": ...}})
vs Save Garage's savedit.apply, byte for byte (or both refusing with the same code).

  python3 -I golden_worldtime.py G6TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...]

Port of Save Garage (GPL-3.0 with its NOTICE terms; see GTA6-NOTICE.txt). Saves are personal data: keep them out of
the repository.
"""
import json
import os
import subprocess
import sys
import tempfile

tool, engine, saves = sys.argv[1], sys.argv[2], sys.argv[3:]
sys.path.insert(0, engine)
import featurelib as fl  # noqa: E402
import money  # noqa: E402
import savedit  # noqa: E402
import world  # noqa: E402

work = tempfile.mkdtemp(prefix='g6wt-')


def code_of(e):
    return str(e).split(':')[0].strip()


def sg_apply(b, edits):
    try:
        return savedit.apply(b, edits)[0], None
    except (money.SaveError, fl.FeatureError, world.WorldError, ValueError) as e:
        return None, str(e)


def c_apply(b, edits):
    src, dst, ed = (os.path.join(work, x) for x in ('in.jsav', 'out.jsav', 'e.json'))
    open(src, 'wb').write(b)
    json.dump(edits, open(ed, 'w'))
    if os.path.exists(dst):
        os.remove(dst)
    r = subprocess.run([tool, 'japply', src, ed, dst], capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr.strip().replace('error: ', '')
    return open(dst, 'rb').read(), None


T = lambda **k: {'world': {'time': k}}
CASES = [T(hour=8, minute=30), T(hour=8, minute=30, days=0), T(hour=23, minute=59, second=59, days=1),
         T(hour=0, minute=0, days=7), T(hour=12, minute=0, days=14), T(hour=6, minute=15, days=30),
         T(hour=6, minute=15, days=31), T(hour=6, minute=15, days=-1), T(hour=6, minute=15, days=True),
         T(hour=6, minute=15, days=2.0), T(hour=6, minute=15, days='3'), T(hour=24, minute=0, days=1)]
for d in range(1, 31, 3):
    CASES.append(T(hour=d % 24, minute=(d * 7) % 60, days=d))
CASES.append({'world': {'time': {'hour': 9, 'minute': 0, 'days': 5}, 'health': 200}})

total = failed = 0
for path in saves:
    b = open(path, 'rb').read()
    for edits in CASES:
        total += 1
        ref, rerr = sg_apply(b, edits)
        got, cerr = c_apply(b, edits)
        ok = (cerr is not None and code_of(cerr) == code_of(rerr)) if ref is None else got == ref
        failed += not ok
        print('%s %s %s: SG %s / C %s' % ('ok  ' if ok else 'FAIL', os.path.basename(path), json.dumps(edits)[:90],
                                          rerr or ('changed' if ref != b else 'same'),
                                          cerr or ('same bytes' if got == ref else 'differs')), flush=True)
print('%d/%d passed' % (total - failed, total))
sys.exit(1 if failed else 0)
