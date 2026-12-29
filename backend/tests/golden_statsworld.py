#!/usr/bin/env python3
"""Golden tests for character attributes: Flan Saves' C engine (statsworld_tool) vs Save Garage's player.apply,
levels.apply and growth.apply, byte for byte (or both refusing with the same code).

  python3 golden_statsworld.py STATSWORLD_TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...]

Port of Save Garage player.py / levels.py / growth.py (GPL-3.0 with its NOTICE terms; see GTA6-NOTICE.txt). Saves are
personal data: keep them out of the repository.
"""
import json
import os
import subprocess
import sys
import tempfile

tool, engine, saves = sys.argv[1], sys.argv[2], sys.argv[3:]
sys.path.insert(0, engine)
import featurelib as fl  # noqa: E402
import growth  # noqa: E402
import levels  # noqa: E402
import player  # noqa: E402

MODS = {'player': player, 'levels': levels, 'growth': growth}
work = tempfile.mkdtemp(prefix='g6sw-')


def c_apply(b, key, choice):
    src, dst, ed = (os.path.join(work, x) for x in ('in.jsav', 'out.jsav', 'e.json'))
    open(src, 'wb').write(b)
    json.dump({key: choice}, open(ed, 'w'))
    if os.path.exists(dst):
        os.remove(dst)
    r = subprocess.run([tool, 'apply', src, ed, dst], capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr.strip().replace('error: ', '')
    return open(dst, 'rb').read(), None


def sg_apply(b, key, choice):
    try:
        return MODS[key].apply(b, choice)[0], None
    except fl.FeatureError as e:
        return None, str(e).split(':')[0]
    except Exception as e:  # noqa: BLE001
        return None, type(e).__name__


def cases(b):
    out = []
    for who in ('lucia', 'jason'):
        out += [('player', {who: {'skills': 99}}), ('player', {who: {'skills': 0}}), ('player', {who: {'meter': 'full'}}),
                ('player', {who: {'meter': 'full', 'skills': 75}}), ('player', {who: {'profile': -25.0}}),
                ('player', {who: {'profile': 4.0}}), ('player', {who: {'vest': True}}), ('player', {who: {'wearVest': True}}),
                ('player', {who: {'profileLevel': 2}}), ('player', {who: {'skills': 1000}})]
    out += [('player', {'relationship': 69}), ('player', {'relationship': 100}), ('player', {'lucia': {'skills': 99}, 'jason': {'skills': 99}})]
    for who in ('lucia', 'jason'):
        for a, top in (('muscle', levels.CHAR_MAX[who]['muscle']), ('cardio', levels.CHAR_MAX[who]['cardio']),
                       ('focus', levels.CHAR_MAX[who]['focus'])):
            out += [('levels', {who: {a: top}}), ('levels', {who: {a: 0}}), ('levels', {who: {a: 1}})]
        out += [('levels', {who: {'body': levels.CHAR_MAX[who]['muscle']}}), ('levels', {who: {'muscle': 9}})]
    gr = growth.read(b) if hasattr(growth, 'read') else None
    caps = []
    if gr:
        for c in gr.get('characters', []):
            for q in list((c.get('capacities') or {}).keys())[:6]:
                caps.append((c['key'], q))
    for who, q in caps:
        out += [('growth', {who: {q: 100}}), ('growth', {who: {q: 50}})]
    out += [('growth', {'lucia': {'nope': 5}})]
    return out


total = failed = 0
for path in saves:
    b = open(path, 'rb').read()
    cs = cases(b)
    for key, choice in cs:
        total += 1
        ref, rerr = sg_apply(b, key, choice)
        got, cerr = c_apply(b, key, choice)
        if ref is None:
            ok = cerr is not None and cerr.split(':')[0] == rerr
        else:
            ok = got == ref
        if not ok:
            failed += 1
            print('FAIL %s %s %s: SG %s / C %s' % (os.path.basename(path), key, json.dumps(choice), rerr or 'ok',
                                                    cerr or ('differs' if got is not None else '?')), flush=True)
    print('%s: %d cases' % (os.path.basename(path), len(cs)), flush=True)
print('%d/%d passed' % (total - failed, total))
sys.exit(1 if failed else 0)
