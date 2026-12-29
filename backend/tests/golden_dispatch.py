#!/usr/bin/env python3
"""End-to-end golden tests for the whole edit: Flan Saves' C engine (g6tool japply, the dispatcher in gta6_fields.c)
vs Save Garage's savedit.apply, byte for byte (or both refusing with the same code), for edits that mix features.

  python3 -I golden_dispatch.py G6TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...]

'clothingAll' is Flan Saves' shorthand for items.clothing_choice's list (the app sends it instead of thousands of ids);
here it is expanded into items.add for Save Garage. Port of Save Garage (GPL-3.0 with its NOTICE terms; see
GTA6-NOTICE.txt). Saves are personal data: keep them out of the repository.
"""
import json
import os
import subprocess
import sys
import tempfile

args = sys.argv[1:]
extra = []                                       # --edits FILE: an edits object the app built (host/wd_check.cpp)
while '--edits' in args:
    i = args.index('--edits')
    extra.append(json.load(open(args[i + 1])))
    del args[i:i + 2]
tool, engine, saves = args[0], args[1], args[2:]
sys.path.insert(0, engine)
import featurelib as fl  # noqa: E402
import items  # noqa: E402
import money  # noqa: E402
import garage as G  # noqa: E402
import savedit  # noqa: E402

work = tempfile.mkdtemp(prefix='g6disp-')


def code_of(e):
    return str(e).split(':')[0].strip()


def sg_edits(edits):
    e = dict(edits)
    c = e.pop('clothingAll', None)
    if c:
        who = None if c.get('who', 'both') == 'both' else c['who']
        extra = items.clothing_choice(who, c.get('story', False), c.get('watches', False))['add']
        e['items'] = {'add': (e.get('items') or {}).get('add', []) + extra}
    return e


def sg_apply(b, edits):
    try:
        return savedit.apply(b, sg_edits(edits))[0], None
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


def garage_cases(b):
    r = G.read(b)
    props = r['properties']
    free = [p['id'] for p in props if not p['owned'] and p['kind'] == 'garage']
    host3 = next((p['id'] for p in props if not p['owned'] and p['kind'] == 'garage' and
                  any(g['garage'] == 'garage_03' for g in p['garages'])), free[0] if free else None)
    cat = [c['model'] for c in r['catalogue'] if c['tag'] == 'garage_seen' and not c.get('reason')][:3]
    cars = [v for v in r['vehicles'] if v.get('key')]
    out = []
    if host3:
        out.append({'garage': {'properties': {'give': [host3]}, 'add': [{'model': m} for m in cat]}})
        out.append({'garage': {'properties': {'give': [host3]}, 'add': [{'model': cat[0]}]}, 'guns': {'lucia': 'all'},
                    'clothingAll': {'who': 'lucia'}})
        out.append({'removeClothing': {'all': ['jason']}, 'garage': {'properties': {'give': [host3]},
                    'add': [{'model': cat[1], 'spot': host3 + ':1'}]}, 'outfits': {'jason': 'all'}})
    if free:
        out.append({'garage': {'properties': {'give': free[:2]}}, 'world': {'lucia': {'skills': 99}}})
    for v in cars[:2]:
        out.append({'garage': {'remove': [v['key']]}})
    out.append({'garage': {'add': [{'model': '12345678'}]}, 'guns': {'jason': 'all'}})
    return out


def cases(b):
    return garage_cases(b) + [
        {'clothingAll': {'who': 'lucia'}},
        {'clothingAll': {'who': 'both', 'story': True, 'watches': True}},
        {'outfits': {'lucia': 'all'}},
        {'outfits': {'lucia': 'all', 'jason': 'all'}},
        {'removeClothing': {'all': ['lucia']}},
        {'removeClothing': {'wornFix': ['jason']}},
        {'removeClothing': {'all': ['niko']}},
        {'guns': {'lucia': 'all'}, 'clothingAll': {'who': 'lucia'}, 'outfits': {'lucia': 'all'}},
        {'removeClothing': {'all': ['jason']}, 'guns': {'jason': 'all'}, 'clothingAll': {'who': 'jason'}},
        {'removeClothing': {'all': ['lucia', 'jason']}, 'clothingAll': {'who': 'both'}, 'outfits': {'lucia': 'all', 'jason': 'all'}},
        {'money': [], 'outfits': {'jason': 'all'}},
        {'guns': {'jason': 'all'}, 'world': {'jason': {'skills': 99}, 'levels': {'jason': {'muscle': 9}}},
         'outfits': {'jason': 'all'}},
    ]


total = failed = 0
for path in saves:
    b = open(path, 'rb').read()
    cs = extra or cases(b)
    for edits in cs:
        total += 1
        ref, rerr = sg_apply(b, edits)
        got, cerr = c_apply(b, edits)
        if ref is not None and ref == b and cerr and 'names no feature' in cerr:
            ok = True                            # an edit that changes nothing: the C engine refuses it, savedit writes it back
        elif ref is None:
            ok = cerr is not None and code_of(cerr) == code_of(rerr)
        else:
            ok = got == ref
        if not ok:
            failed += 1
        print('%s %s %s: SG %s / C %s' % ('ok  ' if ok else 'FAIL', os.path.basename(path), json.dumps(edits)[:110],
                                          rerr or ('changed' if ref != b else 'same'),
                                          cerr or ('same bytes' if got == ref else 'differs')), flush=True)
print('%d/%d passed' % (total - failed, total))
sys.exit(1 if failed else 0)
