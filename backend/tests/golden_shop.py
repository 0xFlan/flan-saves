#!/usr/bin/env python3
"""Golden tests for the shop cosmetics (removeItems: items.remove) and the nail salon (nails.py): Flan Saves' C engine
(g6tool japply) vs Save Garage's savedit.apply, byte for byte. Each save is also tested after Save Garage gives it
every catalogue nail polish (the "Add everything" state nails.py exists for).

  python3 -I golden_shop.py G6TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...]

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
import items  # noqa: E402
import money  # noqa: E402
import nails  # noqa: E402
import savedit  # noqa: E402

work = tempfile.mkdtemp(prefix='g6shop-')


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


def cases(b):
    out = []
    r = nails.read(b)
    for who, c in r['characters'].items():
        for kind, k in c['kinds'].items():
            if k['rows']:
                out.append({'nails': {who: {kind: k['rows'][-1]['id']}}})
                out.append({'nails': {who: {kind: k['rows'][0]['id']}}})
            out.append({'nails': {who: {kind: 'none'}}})
        out.append({'nails': {who: {'manicure': 'deadbeef'}}})
    out.append({'nails': {'niko': {'manicure': 'none'}}})
    st = items.removable_status(b)
    for who, s in st.items():
        ids = [x for x in s.get('items', []) if (items.ITEMS.get(int(x, 16)) or {}).get('k') not in ('tattoo', 'piercing')]
        if ids:
            out.append({'removeItems': {'remove': [{'owner': who, 'item': ids[0]}]}})
            out.append({'removeItems': {'remove': [{'owner': who, 'item': x} for x in ids]}})
    out.append({'removeItems': {'remove': [{'owner': 'lucia', 'item': '%08x' % next(
        h for h, e in items.ITEMS.items() if e['k'] == 'clothing')}]}})
    return out


nail_ids = ['%08x' % h for h, e in items.ITEMS.items() if e['k'] in ('nail_polish', 'toenail_polish') and 'L' in e['c']]
total = failed = 0
for path in saves:
    b0 = open(path, 'rb').read()
    full, err = sg_apply(b0, {'items': {'add': [{'owner': 'lucia', 'item': x} for x in nail_ids]}})
    for tag, b in (('as saved', b0), ('every nail polish', full)):
        if b is None:
            print('skip %s %s: %s' % (os.path.basename(path), tag, err))
            continue
        for edits in cases(b):
            total += 1
            ref, rerr = sg_apply(b, edits)
            got, cerr = c_apply(b, edits)
            ok = (cerr is not None and code_of(cerr) == code_of(rerr)) if ref is None else got == ref
            failed += not ok
            print('%s %s (%s) %s: SG %s / C %s' % ('ok  ' if ok else 'FAIL', os.path.basename(path), tag, json.dumps(edits)[:90],
                                                  rerr or ('changed' if ref != b else 'same'),
                                                  cerr or ('same bytes' if got == ref else 'differs')), flush=True)
print('%d/%d passed' % (total - failed, total))
sys.exit(1 if failed else 0)
