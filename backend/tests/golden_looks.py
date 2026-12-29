#!/usr/bin/env python3
"""Golden tests for character looks: Flan Saves' C engine (g6tool japply) vs Save Garage's charlooks.apply.

  python3 golden_looks.py G6TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...] [--gen N] [--chains N]

Every case must give byte-identical JSAV, or both engines must refuse it. Saves are personal data: keep them out of the
repository.
"""
import json
import os
import random
import subprocess
import sys
import tempfile

args = [a for a in sys.argv[1:]]
opt = {}
for k in ('--gen', '--chains'):
    if k in args:
        i = args.index(k)
        opt[k] = int(args[i + 1])
        del args[i:i + 2]
g6tool, engine, saves = args[0], args[1], args[2:]
sys.path.insert(0, engine)
import charlooks as L  # noqa: E402
import featurelib as fl  # noqa: E402

work = tempfile.mkdtemp(prefix='g6looks-')
rng = random.Random(1225)


def c_apply(b, edits):
    src, dst, ed = os.path.join(work, 'in.jsav'), os.path.join(work, 'out.jsav'), os.path.join(work, 'e.json')
    open(src, 'wb').write(b)
    json.dump(edits, open(ed, 'w'))
    if os.path.exists(dst):
        os.remove(dst)
    r = subprocess.run([g6tool, 'japply', src, ed, dst], capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr.strip().replace('error: ', '')
    return open(dst, 'rb').read(), None


def sg_apply(b, choice):
    try:
        out, _ = L.apply(b, choice)
        return out, None
    except fl.FeatureError as e:
        return None, str(e)


def case(b, choice):
    """-> (ok, detail, sg output)"""
    ref, rerr = sg_apply(b, choice)
    got, cerr = c_apply(b, {'looks': choice})
    if ref is None:
        return cerr is not None and cerr.split(':')[0] == rerr, 'both refuse (%s / %s)' % (rerr, cerr), None
    if got is None:
        return False, 'C refused: %s' % cerr, ref
    if ref == b and got == b:
        return True, 'no change', ref
    return got == ref, '' if got == ref else 'bytes differ', ref


looks = {w: [pid for (x, pid), p in L.PRESETS.items() if x == w and not p.get('gen') and not L.recipe_of(p)] for w in L.WHO}
gen = {w: [pid for (x, pid), p in L.PRESETS.items() if x == w and p.get('gen')] for w in L.WHO}
ngen = opt.get('--gen', 30)
nchains = opt.get('--chains', 12)
failed = total = 0
for path in saves:
    b = open(path, 'rb').read()
    cases = []
    for who in L.WHO:
        for pid in looks[who] + rng.sample(gen[who], min(ngen, len(gen[who]))):
            p = L.PRESETS[(who, pid)]
            cases.append(({'experimental': True, who: {'preset': pid}}, None))
            for parts in (['face'], ['hair'], ['body'], ['face', 'hair'], ['outfit']):
                if all(p.get(g) for g in parts):
                    cases.append(({'experimental': True, who: {'preset': pid, 'parts': parts}}, None))
            if L.skin_unsure(p):
                cases.append(({'experimental': True, who: {'preset': pid, 'ownSkin': True}}, None))
    cases.append(({'experimental': True, 'lucia': {'preset': 'vicki'}, 'jason': {'preset': rng.choice(gen['jason'])}}, None))
    cases.append(({'experimental': True, 'jason': {'preset': 'hitman'}}, None))      # a recipe: Save Garage writes it, we refuse
    for _ in range(nchains):
        who = rng.choice(L.WHO)
        a = rng.choice(looks[who] + gen[who])
        c = rng.choice(looks[who] + gen[who] + ['own'])
        cases.append(({'experimental': True, who: {'preset': a}}, {'experimental': True, who: {'preset': c}}))
        cases.append(({'experimental': True, who: {'preset': a}}, {'experimental': True, who: {'preset': 'own'}}))
    # the kept copy of the own look, as read() keeps it (the recipe's 'whole' left out: no recipe is written here),
    # put back after a look
    own = L.read(b, lazy=True)['characters']
    copies = {w: {k: v for k, v in (own[w]['own'] or {}).items() if k != 'whole'} for w in L.WHO if own[w]['own']}
    for who, copy in copies.items():
        for pid in rng.sample(looks[who], min(6, len(looks[who]))) + rng.sample(gen[who], min(6, len(gen[who]))):
            cases.append(({'experimental': True, who: {'preset': pid}}, {'experimental': True, who: {'restore': copy}}))
        cases.append(({'experimental': True, who: {'restore': copy}}, None))   # nothing to put back
    for first, second in cases:
        total += 1
        if second is None:
            ok, detail, _ = case(b, first)
            name = json.dumps(first)
        else:
            mid, err = sg_apply(b, first)
            if mid is None:
                total -= 1
                continue
            ok, detail, _ = case(mid, second)
            name = json.dumps(first) + ' then ' + json.dumps(second)
        if 'hitman' in name and not ok and detail.startswith('C refused: not_offered'):
            ok, detail = True, 'recipe not offered yet'
        if not ok:
            failed += 1
            print('FAIL %s: %s  (%s)' % (os.path.basename(path), name, detail))
    print('%s: %d cases' % (os.path.basename(path), len(cases)))
print('%d/%d passed' % (total - failed, total))
sys.exit(1 if failed else 0)
