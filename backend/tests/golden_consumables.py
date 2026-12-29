#!/usr/bin/env python3
"""Golden tests for consumables.py: Flan Saves' C engine (g6tool japply, {"consumables": ...}) vs Save Garage's
savedit.apply, byte for byte (or both refusing with the same code). Each save is tested as saved and after Save Garage
takes Lucia's and Jason's consumable rows out (so the adds run too).

  python3 -I golden_consumables.py G6TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...]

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
import consumables as C  # noqa: E402
import featurelib as fl  # noqa: E402
import money  # noqa: E402
import savedit  # noqa: E402

work = tempfile.mkdtemp(prefix='g6cons-')


def code_of(e):
    return str(e).split(':')[0].strip()


def sg_apply(b, edits):
    try:
        return savedit.apply(b, edits)[0], None
    except (money.SaveError, fl.FeatureError) as e:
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


ids = ['%08x' % h for _, h, _ in C.CONSUMABLES]
exp = ['%08x' % h for _, h, _ in C.EXPERIMENTAL]
CASES = [
    {'lucia': 'all'}, {'jason': 'all'}, {'lucia': 'all', 'jason': 'all'}, {'lucia': ids[:2]}, {'jason': exp[:2]},
    {'lucia': {ids[0]: 1}}, {'lucia': {ids[0]: 0}}, {'lucia': {ids[2]: 'max', ids[3]: 0}}, {'jason': {ids[2]: 7}},
    {'lucia': {exp[0]: 'max'}}, {'lucia': {ids[0]: 99}}, {'lucia': {ids[0]: -1}}, {'lucia': {ids[0]: True}},
    {'lucia': ['deadbeef']}, {'niko': 'all'}, {'lucia': {i: 0 for i in ids}, 'jason': {i: 0 for i in ids}},
]
total = failed = 0
for path in saves:
    b0 = open(path, 'rb').read()
    empty, err = sg_apply(b0, {'consumables': {'lucia': {i: 0 for i in ids}, 'jason': {i: 0 for i in ids}}})
    for tag, b in (('as saved', b0), ('none carried', empty)):
        if b is None:
            print('skip %s %s: %s' % (os.path.basename(path), tag, err))
            continue
        for choice in CASES:
            edits = {'consumables': choice}
            total += 1
            ref, rerr = sg_apply(b, edits)
            got, cerr = c_apply(b, edits)
            ok = (cerr is not None and code_of(cerr) == code_of(rerr)) if ref is None else got == ref
            failed += not ok
            print('%s %s (%s) %s: SG %s / C %s' % ('ok  ' if ok else 'FAIL', os.path.basename(path), tag, json.dumps(choice)[:80],
                                                  rerr or ('changed' if ref != b else 'same'),
                                                  cerr or ('same bytes' if got == ref else 'differs')), flush=True)
print('%d/%d passed' % (total - failed, total))
sys.exit(1 if failed else 0)
