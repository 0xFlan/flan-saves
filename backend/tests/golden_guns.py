#!/usr/bin/env python3
"""Golden tests for adding guns: Flan Saves' C engine (weapons_tool) vs Save Garage's guns.apply, byte for byte.

  python3 golden_guns.py WEAPONS_TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...]

Port of Save Garage guns.py (GPL-3.0 with its NOTICE terms; see GTA6-NOTICE.txt). Saves are personal data: keep them
out of the repository.
"""
import json
import os
import subprocess
import sys
import tempfile

tool, engine, saves = sys.argv[1], sys.argv[2], sys.argv[3:]
sys.path.insert(0, engine)
import featurelib as fl  # noqa: E402
import guns  # noqa: E402

work = tempfile.mkdtemp(prefix='g6guns-')


def c_apply(b, choice):
    src, dst, ed = (os.path.join(work, x) for x in ('in.jsav', 'out.jsav', 'e.json'))
    open(src, 'wb').write(b)
    json.dump({'guns': choice}, open(ed, 'w'))
    if os.path.exists(dst):
        os.remove(dst)
    r = subprocess.run([tool, 'apply', src, ed, dst], capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr.strip().replace('error: ', '')
    return open(dst, 'rb').read(), None


def sg_apply(b, choice):
    try:
        return guns.apply(b, choice)[0], None
    except fl.FeatureError as e:
        return None, str(e)


def ids(who, n, pool):
    return ['%08x' % guns.J(s) for s in pool[who][:n]]


total = failed = 0
for path in saves:
    b = open(path, 'rb').read()
    cases = [
        {'lucia': 'all'}, {'jason': 'all'}, {'lucia': 'all', 'jason': 'all'},
        {'lucia': ids('lucia', 3, guns.OFFERED)}, {'jason': ids('jason', 2, guns.OFFERED)},
        {'experimental': {'jason': 'all'}}, {'experimental': {'lucia': ids('lucia', 4, guns.EXPERIMENTAL)}},
        {'variants': {'lucia': 'all'}}, {'variants': {'jason': 'all'}}, {'mods': {'jason': 'all'}},
        {'mods': {'lucia': 'all'}}, {'named': True}, {'discover': True},
        {'legendary': {'lucia': 'all'}}, {'legendary': {'jason': 'all'}}, {'standout': 'all'},
        {'copy': {'lucia': 'all'}}, {'copy': {'jason': 'all'}},
        {'lucia': 'all', 'variants': {'lucia': 'all'}, 'mods': {'lucia': 'all'}},
        {'complete': True},
        {'lucia': ['zzzz']}, {'nobody': 'all'},
    ]
    for choice in cases:
        total += 1
        ref, rerr = sg_apply(b, choice)
        got, cerr = c_apply(b, choice)
        if ref is None:
            ok = cerr is not None and cerr.split(':')[0] == rerr
        else:
            ok = got == ref
        if not ok:
            failed += 1
            print('FAIL %s %s: SG %s / C %s' % (os.path.basename(path), json.dumps(choice), rerr or 'ok',
                                                 cerr or ('differs' if got is not None else '?')), flush=True)
    print('%s: %d cases' % (os.path.basename(path), len(cases)), flush=True)
print('%d/%d passed' % (total - failed, total))
sys.exit(1 if failed else 0)
