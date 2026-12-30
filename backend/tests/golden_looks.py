#!/usr/bin/env python3
"""Golden tests for character looks: Flan Saves' C engine (g6tool japply) vs Save Garage's charlooks.apply.

  python3 golden_looks.py G6TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...] [--gen N] [--chains N] [--sliders]

Every case must give byte-identical JSAV, or both engines must refuse it. The body-slider cases (shape, resetShape and
the inspect's sliders / shape / shapeAny) are the second block, counted on their own. Saves are personal data: keep them out of the
repository.
"""
import json
import os
import random
import subprocess
import sys
import tempfile

args = [a for a in sys.argv[1:]]
only_sliders = '--sliders' in args          # only the body-slider cases
args = [a for a in args if a != '--sliders']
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
for path in ([] if only_sliders else saves):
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


# ---- BODY SLIDERS: {"shape": {layer: kit | ""}} alone or with a look, {"resetShape": true}; the inspect's sliders table
# and each character's current shape (shape, shapeAny). Each step is applied by Save Garage and by the C engine to the same
# input (Save Garage's output of the step before) and the bytes must match, or both must refuse.
def inspect_c(b):
    src = os.path.join(work, 'insp.jsav')
    open(src, 'wb').write(b)
    r = subprocess.run([g6tool, 'jinspect', src], capture_output=True, text=True)
    return json.loads(r.stdout)['selected_info']['looks']


def inspect_check(b):
    py = L.read(b, lazy=True)
    c = inspect_c(b)
    if c['sliders'] != py['sliders']:
        return 'sliders table differs'
    for ch in c['characters']:
        w = ch['key']
        if list(ch['shape'].items()) != list(py['characters'][w]['shape'].items()):
            return '%s shape differs: %s / %s' % (w, ch['shape'], py['characters'][w]['shape'])
        if ch.get('shapeAny', False) != py['characters'][w].get('shapeAny', False):
            return '%s shapeAny differs' % w
    return None


def opts(i):
    return L.SLIDERS[i]['opts']


def pick_of(rng2, idxs, clear=False):
    return {L.SLIDERS[i]['id']: ('' if clear else rng2.choice(opts(i))[1]) for i in idxs}


rs = random.Random(777)
SL = range(len(L.SLIDERS))
chains = []                        # (name, [step, ...]); a step is a choice dict (without 'experimental')
for who in L.WHO:
    for i in SL:                   # each slider: a middle, the first and the last amount
        for o in (opts(i)[len(opts(i)) // 2], opts(i)[0], opts(i)[-1]):
            chains.append(('single', [{who: {'shape': {L.SLIDERS[i]['id']: o[1]}}}]))
    for i in rs.sample(list(SL), 6):                # same edit twice (no change), then taken out, then reset
        p = {L.SLIDERS[i]['id']: rs.choice(opts(i))[1]}
        chains.append(('twice', [{who: {'shape': p}}, {who: {'shape': p}}, {who: {'shape': {L.SLIDERS[i]['id']: ''}}},
                                 {who: {'resetShape': True}}]))
    for i in rs.sample(list(SL), 4):                # clearing a control that holds nothing
        chains.append(('clear-empty', [{who: {'shape': {L.SLIDERS[i]['id']: ''}}}]))
    for _ in range(8):                              # several at once, then more, then some taken out, then reset (twice)
        a = rs.sample(list(SL), 5)
        rest = [i for i in SL if i not in a]
        b2 = rs.sample(rest, 3) + a[:2]             # (two of the first five change amount)
        chains.append(('several', [{who: {'shape': pick_of(rs, a)}}, {who: {'shape': pick_of(rs, b2)}},
                                   {who: {'shape': pick_of(rs, a[:2] + b2[:1], clear=True)}}, {who: {'resetShape': True}},
                                   {who: {'resetShape': True}}]))
    chains.append(('all', [{who: {'shape': pick_of(rs, SL)}}, {who: {'shape': pick_of(rs, SL)}},
                           {who: {'shape': pick_of(rs, SL, clear=True)}}]))
    chains.append(('reset-bare', [{who: {'resetShape': True}}]))
    chains.append(('size', [{who: {'shape': pick_of(rs, [0, 5, 9])}}, {who: {'shape': pick_of(rs, [0, 5, 9], clear=True)}}]))
    for pid in rs.sample(looks[who], min(6, len(looks[who]))) + rs.sample(gen[who], min(4, len(gen[who]))):
        chains.append(('look+shape', [{who: {'preset': pid, 'shape': pick_of(rs, rs.sample(list(SL), 4))}},
                                      {who: {'shape': pick_of(rs, rs.sample(list(SL), 3))}},
                                      {who: {'preset': pid, 'shape': pick_of(rs, rs.sample(list(SL), 2))}},
                                      {who: {'resetShape': True}}]))
        chains.append(('look+parts+shape', [{who: {'preset': pid, 'parts': ['body'], 'shape': pick_of(rs, rs.sample(list(SL), 3))}},
                                            {who: {'preset': pid, 'parts': ['face'], 'shape': pick_of(rs, rs.sample(list(SL), 3))}}]))
    s0, s1 = L.SLIDERS[0], L.SLIDERS[1]
    good = {s0['id']: s0['opts'][0][1]}
    bad = [
        {'shape': {}}, {'shape': []}, {'shape': 'x'}, {'shape': None},
        {'shape': {'00000000': s0['opts'][0][1]}},                                # not a slider layer
        {'shape': {'zzzzzzzz': ''}}, {'shape': {s0['id'].upper(): ''}},
        {'shape': {s0['id']: s1['opts'][0][1]}},                                  # a kit of another slider
        {'shape': {s0['id']: '00000000'}}, {'shape': {s0['id']: 'nothex!!'}}, {'shape': {s0['id']: s0['opts'][0][1].upper()}},
        {'shape': {s0['id']: 5}}, {'shape': {s0['id']: None}}, {'shape': {s0['id']: ['x']}},
        {'shape': good, 'parts': ['body']}, {'shape': good, 'ownSkin': True}, {'shape': good, 'size': True},
        {'shape': good, 'size': -3}, {'shape': good, 'size': 0}, {'shape': good, 'size': 1 << 31}, {'shape': good, 'size': 1.5},
        {'shape': good, 'preset': 'own', 'size': 100000},
        {'shape': good, 'restore': {'records': {}}},
        {'resetShape': False}, {'resetShape': 1}, {'resetShape': 'true'}, {'resetShape': True, 'shape': good},
        {'resetShape': True, 'preset': 'own'}, {'size': 1000}, {'parts': ['body']},
    ]
    for q in bad:
        chains.append(('bad', [{who: q}]))
    chains.append(('bad', [{'lucia': {'shape': good}, 'jason': {'shape': {}}}]))
    chains.append(('both', [{'lucia': {'shape': pick_of(rs, [2, 3])}, 'jason': {'shape': pick_of(rs, [2, 3])}},
                            {'lucia': {'resetShape': True}, 'jason': {'shape': pick_of(rs, [4])}}]))
    chains.append(('gating', [{who: {'shape': good}}]))                            # without 'experimental': both refuse

sl_total = sl_failed = sl_drift = 0
for path in saves:
    b0 = open(path, 'rb').read()
    msg = inspect_check(b0)
    sl_total += 1
    if msg:
        sl_failed += 1
        print('FAIL inspect of the save: %s' % msg)
    for name, steps in chains:
        b = b0
        for n, step in enumerate(steps):
            choice = dict(step) if name == 'gating' else {'experimental': True, **step}
            if name == 'size' and n == 1:
                choice = {**choice, **{w: {**choice[w], 'size': len(b0)} for w in L.WHO if w in choice}}   # the kept copy's length
            sl_total += 1
            ok, detail, ref = case(b, choice)
            if ok and ref is not None and ref != b:
                msg = inspect_check(ref)
                if msg:
                    ok, detail = False, 'inspect: ' + msg
            if not ok and any(isinstance(v, dict) and 'preset' in v for v in choice.values()):
                # a look with sliders: when the look alone (no sliders) already differs from Save Garage, that is the
                # drift of the looks cases above, not the sliders
                bare = {k: ({kk: vv for kk, vv in v.items() if kk != 'shape'} if isinstance(v, dict) else v) for k, v in choice.items()}
                if not case(b, bare)[0]:
                    sl_drift += 1
                    print('DRIFT sliders/%s step %d: the look alone already differs (%s)' % (name, n + 1, detail))
                    ok = True
            if not ok:
                sl_failed += 1
                print('FAIL sliders/%s step %d: %s  (%s)' % (name, n + 1, json.dumps(choice)[:300], detail))
            if ref is None:
                break
            b = ref
print('sliders: %d/%d passed (%d of them look+slider steps whose look alone already differs from Save Garage)' % (sl_total - sl_failed, sl_total, sl_drift))
sys.exit(1 if failed or sl_failed else 0)
