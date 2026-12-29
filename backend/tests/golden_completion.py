#!/usr/bin/env python3
"""Golden tests for the Completion parts: Flan Saves' C engine (g6tool japply, {"completion": {...}}) vs Save Garage's
savedit.apply, byte for byte (or both refusing with the same code). Parts not ported yet must be refused
(not_offered) by the C engine; they are listed, not failed.

  python3 -I golden_completion.py G6TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...]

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

work = tempfile.mkdtemp(prefix='g6cmp-')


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


CASES = [
    {'compendium': {'groups': ['animals']}}, {'compendium': {'groups': ['weapons']}},
    {'compendium': {'groups': ['animals', 'weapons'], 'flag': 3}},
    {'compendium': {'groups': ['vehicles'], 'unverified_ok': True}}, {'compendium': {'groups': ['vehicles']}},
    {'compendium': {'groups': 'animals'}},
    {'discovery': {'categories': 'all'}}, {'discovery': {'categories': 'all', 'mode': 'bits'}},
    {'discovery': {'categories': 'all', 'include_not_started': False}},
    {'challenges': {'categories': 'all'}}, {'challenges': {'categories': ['combat']}},
    {'cheats': {'cheats': 'all'}}, {'cheats': {'cheats': 'all', 'story_flag': True}},
    {'awards': {'awards': 'all'}},
    {'gyms': {'gyms': 'all'}},
    {'activities': {'spots': 'all', 'character': 'lucia'}}, {'activities': {'spots': 'all', 'character': 'jason'}},
    {'robberies': {}}, {'robberies': {'lines': 'all'}}, {'robberies': {'lines': ['bankjobs', 'vaults']}},
    {'robberies': {'lines': 'all', 'stickups': 'convenience_liquor', 'vaults': 'known'}},
    {'fencing': {'lines': 'all', 'character': 'lucia'}},
    {'hoops': {'hoops': 'all'}}, {'hoops': {'hoops': 'all', 'scored': False}},
    {'hoops': {'hoops': 'all', 'county_counters': 'skip', 'map': 'skip'}},
    {'vehicles': {'count': 'min'}}, {'vehicles': {'count': 'all'}}, {'vehicles': {'count': 'all', 'held': True, 'flag': 3}},
    {'tasks': {'counter_only': True}},
    {'compendium': {'groups': ['animals']}, 'gyms': {'gyms': 'all'}, 'hoops': {'hoops': 'all'}, 'cheats': {'cheats': 'all'}},
    {'activities2': {'lines': 'all', 'level': 'counter'}}, {'gangs': {'counter_only': True}},
    {'collectibles': {'categories': 'all', 'card_items': 'skip'}}, {'shopIntros': {'experimental': True, 'mark': 'all'}},
    {'shopIntros': {'mark': 'all'}}, {'shopIntros': {'experimental': True, 'mark': 'some'}}, {'shopIntros': {'x': 1}},
    {'encounters': {'experimental': True, 'families': ['3a4319f1']}}, {'encounters': {'experimental': True, 'families': ['8cb946ac', '3a4319f1']}},
    {'encounters': {'families': ['3a4319f1']}}, {'encounters': {'experimental': True, 'families': ['deadbeef']}},
    {'encounters': {'experimental': True, 'families': []}}, {'encounters': {'experimental': True, 'families': 'all'}},
    {'heistPrep': {'intel': True}}, {'heistPrep': {'towers': 2}}, {'heistPrep': {'towers': 3}}, {'heistPrep': {'towers': 3, 'intel': True}},
    {'heistPrep': {'towers': 1}}, {'heistPrep': {'towers': 4}}, {'heistPrep': {'towers': True}}, {'heistPrep': {'intel': 1}},
]

total = failed = gaps = 0
for path in saves:
    b = open(path, 'rb').read()
    for comp in CASES:
        edits = {'completion': comp}
        total += 1
        ref, rerr = sg_apply(b, edits)
        got, cerr = c_apply(b, edits)
        if cerr and cerr.startswith('not_offered') and 'not ported yet' in cerr:
            gaps += 1
            print('GAP  %s %s: %s' % (os.path.basename(path), json.dumps(comp)[:90], cerr), flush=True)
            continue
        if ref is None:
            ok = cerr is not None and code_of(cerr) == code_of(rerr)
        else:
            ok = got == ref
        failed += not ok
        print('%s %s %s: SG %s / C %s' % ('ok  ' if ok else 'FAIL', os.path.basename(path), json.dumps(comp)[:90],
                                          rerr or ('changed' if ref != b else 'same'),
                                          cerr or ('same bytes' if got == ref else 'differs')), flush=True)
print('%d/%d passed, %d not ported yet' % (total - failed - gaps, total - gaps, gaps))
sys.exit(1 if failed else 0)
