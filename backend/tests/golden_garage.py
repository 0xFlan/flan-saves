#!/usr/bin/env python3
"""Golden tests for the garage: Flan Saves' C engine (garage_tool) vs Save Garage's garage.apply / garage.read.

  python3 -I golden_garage.py GARAGE_TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...] [--quick] [--only PREFIX]

Every apply case must give byte-identical JSAV, or both engines must refuse it with the same code. The inspect JSON is
compared field by field with garage.read() (the save-dependent fields Flan Saves shows). Saves are personal data: keep
them out of the repository.

Build the tool:
  cc -std=gnu11 -O2 -Wall -I backend/src -I backend/src/CMP -o garage_tool backend/tests/garage_tool.c \\
     backend/src/CMP/gta6_jsav.c backend/src/CMP/gta6_json.c backend/src/CMP/gta6_common.c \\
     backend/src/CMP/gta6_garage*.c backend/src/miniz_tinfl.c
"""
import json
import os
import random
import subprocess
import sys
import tempfile

args = list(sys.argv[1:])
quick = '--quick' in args
if quick:
    args.remove('--quick')
only = None
if '--only' in args:
    i = args.index('--only')
    only = args[i + 1]
    del args[i:i + 2]
tool, engine, saves = args[0], args[1], args[2:]
sys.path.insert(0, engine)
import garage as G  # noqa: E402
import featurelib as fl  # noqa: E402

work = tempfile.mkdtemp(prefix='g6garage-')
rng = random.Random(1226)


def c_apply(b, choice):
    src, dst, ch = os.path.join(work, 'in.jsav'), os.path.join(work, 'out.jsav'), os.path.join(work, 'c.json')
    open(src, 'wb').write(b)
    json.dump(choice, open(ch, 'w'))
    if os.path.exists(dst):
        os.remove(dst)
    r = subprocess.run([tool, 'apply', src, ch, dst], capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr.strip().replace('error: ', '')
    return open(dst, 'rb').read(), None


def sg_apply(b, choice):
    try:
        out, _ = G.apply(b, choice)
        return out, None
    except fl.FeatureError as e:
        return None, str(e)


def code(e):
    return (e or '').split(':')[0].strip()


stats = {'pass': 0, 'fail': 0, 'gap': 0}
fails = []


def case(name, b, choice, then=None):
    if only and not name.startswith(only):
        return None
    if then is not None:
        mid, err = sg_apply(b, choice)
        if mid is None:
            return None
        b, choice = mid, then
    ref, rerr = sg_apply(b, choice)
    got, cerr = c_apply(b, choice)
    if ref is None:
        ok = got is None and code(cerr) == code(rerr)
        detail = 'both refuse (%s / %s)' % (rerr, cerr)
    elif got is None:
        ok, detail = False, 'C refused: %s (SG wrote %s)' % (cerr, 'no change' if ref == b else 'changes')
        if code(cerr) == 'not_supported_yet':
            stats['gap'] += 1
            fails.append(('GAP', name, detail))
            return False
    else:
        ok = got == ref
        detail = 'no change' if ok and ref == b else ('' if ok else 'bytes differ (%d vs %d)' % (len(got), len(ref)))
    stats['pass' if ok else 'fail'] += 1
    if not ok:
        fails.append(('FAIL', name, detail))
    return ok


def inspect_check(path, b):
    r = subprocess.run([tool, 'inspect', path], capture_output=True, text=True)
    if r.returncode:
        stats['fail'] += 1
        fails.append(('FAIL', 'inspect', r.stderr))
        return
    mine = json.loads(r.stdout)
    ref = G.read(b)
    bad = []
    for k in ('items', 'itemsFree', 'freeSpots', 'propertiesOwned', 'problem', 'size'):
        if mine.get(k) != ref.get(k):
            bad.append((k, mine.get(k), ref.get(k)))
    if [dict(x) for x in mine['spots']] != ref['spots']:
        bad.append(('spots', len(mine['spots']), len(ref['spots'])))
    vk = ('model', 'item', 'label', 'where', 'storage', 'guid', 'tracked', 'modded', 'slotModel', 'owner', 'policeLook',
          'policeVariant', 'policeVariantLabel', 'property', 'spot', 'spotId', 'record', 'key', 'plate', 'plateEdit',
          'plateWhy', 'plateState', 'plateTested', 'plateReverts', 'upgradeEdit', 'upgradeWhy', 'upgrades', 'nameWords',
          'trunkGame', 'repairCost', 'modEdit', 'modWhy', 'mods', 'paintFinish')
    if len(mine['vehicles']) != len(ref['vehicles']):
        bad.append(('vehicles', len(mine['vehicles']), len(ref['vehicles'])))
    for a, z in zip(mine['vehicles'], ref['vehicles']):
        for k in vk:
            want = z.get(k)
            if k == 'repairCost':
                want = z.get('repairCost')
                if want is None:
                    continue
            got = a.get(k)
            if got != want:
                bad.append(('vehicle %s %s' % (a['guid'], k), got, want))
        tr = z['trunk']
        if (a['trunk']['size'], a['trunk']['item'], a['trunk']['guid'], a['trunk']['slots']) != \
                (tr['size'], tr['item'], tr['guid'], len(tr['slots'])):
            bad.append(('vehicle %s trunk' % a['guid'], a['trunk'], tr))
    # the car editor's catalogue: the slots, the options of the save's own models, the part names and the finishes
    for k in ('slots', 'models', 'names', 'groups'):
        if mine['mods'].get(k) != ref['mods'].get(k):
            bad.append(('mods %s' % k, '...', '...'))
    if mine['paintFinishes'] != ref['paintFinishes']:
        bad.append(('paintFinishes', '...', '...'))
    refp = {p['id']: p for p in ref['properties']}
    for p in mine['properties']:
        q = refp[p['id']]
        for k in ('kind', 'label', 'owned', 'layoutOk', 'experimental', 'catalog', 'counted', 'sold', 'storyGiven'):
            if p[k] != q[k]:
                bad.append(('property %s %s' % (p['id'], k), p[k], q[k]))
    refe = {e['model']: e for e in ref['editionCars']}
    for e in mine['editionCars']:
        if e['owned'] != refe[e['model']]['owned']:
            bad.append(('edition %s' % e['model'], e['owned'], refe[e['model']]['owned']))
    if bad:
        stats['fail'] += 1
        for x in bad[:20]:
            fails.append(('FAIL', 'inspect %s' % os.path.basename(path), repr(x)))
    else:
        stats['pass'] += 1


for path in saves:
    b = open(path, 'rb').read()
    base = os.path.basename(path)
    before = dict(stats)
    inspect_check(path, b)
    r = G.read(b)
    owned_props = {p['id'] for p in r['properties'] if p['owned']}
    all_props = [p for p in r['properties']]
    free_garage = [p['id'] for p in all_props if not p['owned'] and p['kind'] == 'garage']
    cat = [c for c in r['catalogue']]
    cars = r['vehicles']
    # ---- properties
    for p in all_props:
        exp = p['experimental']
        case('give %s %s' % (base, p['id']), b, {'properties': {'give': [p['id']]}, 'experimental': exp})
        if not exp:
            case('give-noexp %s %s' % (base, p['id']), b, {'properties': {'give': [p['id']]}})
        if p['sold'] and not p['owned']:
            case('give-noledger %s %s' % (base, p['id']), b, {'properties': {'give': [p['id']], 'ledger': False}})
    if len(free_garage) >= 2:
        case('give-two %s' % base, b, {'properties': {'give': free_garage[:2]}})
        case('give-all %s' % base, b, {'properties': {'give': [p['id'] for p in all_props]}, 'experimental': True})
    case('give-unknown %s' % base, b, {'properties': {'give': ['12345678']}})
    case('give-again %s' % base, b, {'properties': {'give': free_garage[:1]}}, then={'properties': {'give': free_garage[:1]}})
    # ---- adds into a garage given in the same edit (the saves have no free spot)
    host = free_garage[0] if free_garage else None
    host3 = next((p['id'] for p in all_props if not p['owned'] and p['kind'] == 'garage' and
                  any(g['garage'] == 'garage_03' for g in p['garages'])), host)
    models = [c for c in cat]
    if quick:
        models = rng.sample(models, min(40, len(models)))
    for c in models:
        mh = c['model']
        give = {'properties': {'give': [host3]}} if host3 else {}
        case('add %s %s' % (base, mh), b, dict(give, add=[{'model': mh, 'spot': '%s:0' % host3}]))
        case('add-exp %s %s' % (base, mh), b, dict(give, add=[{'model': mh, 'spot': '%s:0' % host3}], experimental=True))
        case('add-auto %s %s' % (base, mh), b, dict(give, add=[{'model': mh}], experimental=True))
        if not quick:
            case('add-none %s %s' % (base, mh), b, dict(give, add=[{'model': mh, 'spot': '%s:1' % host3, 'record': 'none'}],
                                                         experimental=True))
            case('add-donor %s %s' % (base, mh), b, dict(give, add=[{'model': mh, 'record': 'donor'}], experimental=True))
            case('add-plate %s %s' % (base, mh), b, dict(give, add=[{'model': mh, 'plate': 'FLAN 01'}], experimental=True))
        if c['policeLook']:
            case('police %s %s' % (base, mh), b, dict(give, add=[{'model': mh, 'police': True}]))
        for pv in c['policeVariants']:
            case('variant %s %s %s' % (base, mh, pv['id']), b,
                 dict(give, add=[{'model': mh, 'police': True, 'variant': pv['id']}], experimental=True))
            case('variant-noexp %s %s %s' % (base, mh, pv['id']), b,
                 dict(give, add=[{'model': mh, 'police': True, 'variant': pv['id']}]))
        if c['policeSpec']:
            case('pspec %s %s' % (base, mh), b, dict(give, add=[{'model': mh, 'policeSpec': True}], experimental=True))
            case('pspec-noexp %s %s' % (base, mh), b, dict(give, add=[{'model': mh, 'policeSpec': True}]))
        if c['callable'] or c['callableExp']:
            case('call %s %s' % (base, mh), b, dict(give, add=[{'model': mh, 'slotModel': r['slotDefault'],
                                                                  'spot': '%s:2' % host3}], experimental=True))
            if c['armed']:
                case('call-armed %s %s' % (base, mh), b, dict(give, add=[{'model': mh, 'slotModel': r['slotDefault'],
                                                                            'armed': True}], experimental=True))
    for e in r['editionCars']:
        case('edition %s %s' % (base, e['model']), b, {'add': [{'model': e['model'], 'edition': True}]})
        case('edition-exp %s %s' % (base, e['model']), b, {'add': [{'model': e['model'], 'edition': True}], 'experimental': True})
        case('edition-donor %s %s' % (base, e['model']), b,
             {'add': [{'model': e['model'], 'edition': True, 'record': 'donor'}], 'experimental': True})
    sts = r['standouts'] if not quick else rng.sample(r['standouts'], 20)
    for so in sts:
        give = {'properties': {'give': [host3]}} if host3 else {}
        case('standout %s %s/%s' % (base, so['model'], so['preset']), b,
             dict(give, add=[{'model': so['model'], 'standout': so['preset'], 'spot': '%s:1' % host3}], experimental=True))
    # several cars in one edit, and an add then the same add again (no-op)
    if host3:
        pick = [c['model'] for c in cat if c['tag'] == 'garage_seen' and not c['noRecord']][:3]
        multi = {'properties': {'give': [host3]}, 'add': [{'model': m} for m in pick]}
        case('multi %s' % base, b, multi)
        case('multi-again %s' % base, b, multi, then=multi)
        case('multi-spot-clash %s' % base, b, {'properties': {'give': [host3]},
                                               'add': [{'model': pick[0], 'spot': host3 + ':0'},
                                                       {'model': pick[1], 'spot': host3 + ':0'}]})
    case('add-nofree %s' % base, b, {'add': [{'model': cat[200]['model']}]})
    case('add-unknown %s' % base, b, {'add': [{'model': '12345678'}]})
    case('add-badspot %s' % base, b, {'add': [{'model': cat[150]['model'], 'spot': 'zz'}]})
    # ---- remove, replace
    for v in cars:
        if v['key']:
            case('remove-key %s %s' % (base, v['guid']), b, {'remove': [v['key']]})
        case('remove-guid %s %s' % (base, v['guid']), b, {'remove': ['guid:' + v['guid']]})
        if v['spotId']:
            case('remove-spot %s %s' % (base, v['guid']), b, {'remove': [v['spotId']]})
            for c in rng.sample([c for c in cat if c['tag'] == 'garage_seen'], 3 if quick else 6):
                case('replace %s %s %s' % (base, v['guid'], c['model']), b,
                     {'replace': [{'key': v['spotId'], 'model': c['model']}]})
            pol = next((c for c in cat if c['policeLook']), None)
            if pol:
                case('replace-police %s %s' % (base, v['guid']), b,
                     {'replace': [{'key': v['spotId'], 'model': pol['model'], 'police': True}]})
    case('remove-absent %s' % base, b, {'remove': ['12345678']})
    # add then remove (inverse), remove then add the same model back
    if host3:
        m0 = [c['model'] for c in cat if c['tag'] == 'garage_seen' and not c['noRecord']][5]
        out, _ = sg_apply(b, {'properties': {'give': [host3]}, 'add': [{'model': m0}]})
        if out is not None:
            rr = G.read(out)
            added = [v for v in rr['vehicles'] if v['model'] == m0 and v['property'] == host3]
            if added:
                case('add-then-remove %s' % base, out, {'remove': [added[0]['key']]})
    # ---- plates, upgrades
    for v in cars:
        if v['plateEdit'] and v['key']:
            for txt in ('FLAN 1', 'AB CD', 'NZTEST', 'PARTYGRL', 'ABC  DEF', 'X', '        ', 'bad!', 'ABCDEFGHI'):
                case('plate %s %s %r' % (base, v['key'], txt), b,
                     {'plates': [{'key': v['key'], 'from': v['plate'] or '', 'to': txt}], 'experimental': txt.strip() == ''})
            case('plate-stale %s %s' % (base, v['key']), b, {'plates': [{'key': v['key'], 'from': 'NOPE', 'to': 'AB CD'}]})
        elif v['key']:
            case('plate-ro %s %s' % (base, v['key']), b, {'plates': [{'key': v['key'], 'from': '', 'to': 'AB CD'}]})
        if v['key']:
            case('upgrade %s %s' % (base, v['key']), b, {'upgrades': [{'key': v['key'], 'add': ['turbo', 'transmission', 'nitrous']}]})
            case('upgrade-nitrous %s %s' % (base, v['key']), b, {'upgrades': [{'key': v['key'], 'add': ['nitrous']}]})
    # chained: plate then plate, plate + upgrade in one edit
    ed = [v for v in cars if v['plateEdit'] and v['key'] and v['upgradeEdit']]
    if ed:
        v = ed[0]
        case('plate-chain %s' % base, b, {'plates': [{'key': v['key'], 'from': v['plate'] or '', 'to': 'AB CD'}]},
             then={'plates': [{'key': v['key'], 'from': 'AB   CD', 'to': 'ZZ 9'}]})
        case('plate+upgrade %s' % base, b, {'plates': [{'key': v['key'], 'from': v['plate'] or '', 'to': 'AB CD'}],
                                            'upgrades': [{'key': v['key'], 'add': ['nitrous', 'turbo']}]})
    # ---- the car editor: mods and paint finishes (experimental)
    mcat = r['mods']['models']
    for v in cars:
        if not v['key'] or v['model'] not in mcat:
            if v['key']:
                case('mods-ro %s %s' % (base, v['key']), b, {'mods': [{'key': v['key'], 'set': {'bumper_f': None}}], 'experimental': True})
            continue
        slots = mcat[v['model']]
        if not v['modEdit']:
            case('mods-ro %s %s' % (base, v['key']), b, {'mods': [{'key': v['key'], 'set': {slots[0]['slot']: None}}], 'experimental': True})
            case('finish-ro %s %s' % (base, v['key']), b, {'finishes': [{'key': v['key'], 'finish': r['paintFinishes']['items'][0]['item']}],
                                                          'experimental': True})
            continue
        cur = v['mods']['slots']
        other_model = next(m for m in mcat if m != v['model']) if len(mcat) > 1 else None
        for sl in slots:
            name = sl['slot']
            now = cur.get(name, {}).get('part')
            opts = [w for w in sl['options'] if w != now]
            picks = opts[:2] + opts[-1:] if not quick else opts[:1] + opts[-1:]
            for w in picks:
                case('mods-set %s %s %s %s' % (base, v['key'], name, w), b, {'mods': [{'key': v['key'], 'set': {name: w}}], 'experimental': True})
            if opts:
                case('mods-noexp %s %s %s' % (base, v['key'], name), b, {'mods': [{'key': v['key'], 'set': {name: opts[0]}}]})
                case('mods-list %s %s %s' % (base, v['key'], name), b, {'mods': [{'key': v['key'], 'set': [[name, opts[0]]]}], 'experimental': True})
                case('mods-again %s %s %s' % (base, v['key'], name), b, {'mods': [{'key': v['key'], 'set': {name: opts[0]}}], 'experimental': True},
                     then={'mods': [{'key': v['key'], 'set': {name: opts[0]}}], 'experimental': True})
                case('mods-then-none %s %s %s' % (base, v['key'], name), b, {'mods': [{'key': v['key'], 'set': {name: opts[0]}}], 'experimental': True},
                     then={'mods': [{'key': v['key'], 'set': {name: None}}], 'experimental': True})
                case('mods-then-other %s %s %s' % (base, v['key'], name), b, {'mods': [{'key': v['key'], 'set': {name: opts[0]}}], 'experimental': True},
                     then={'mods': [{'key': v['key'], 'set': {name: opts[-1]}}], 'experimental': True})
            case('mods-none %s %s %s' % (base, v['key'], name), b, {'mods': [{'key': v['key'], 'set': {name: None}}], 'experimental': True})
            wrong = next((w for o in slots if o['slot'] != name for w in o['options'] if w not in sl['options']), None)
            if wrong:
                case('mods-wrongslot %s %s %s' % (base, v['key'], name), b, {'mods': [{'key': v['key'], 'set': {name: wrong}}], 'experimental': True})
            if other_model:
                foreign = next((w for o in mcat[other_model] if o['slot'] == name for w in o['options'] if w not in sl['options']), None)
                if foreign:
                    case('mods-othercar %s %s %s' % (base, v['key'], name), b, {'mods': [{'key': v['key'], 'set': {name: foreign}}], 'experimental': True})
        many = {}
        for sl in slots:
            opts = [w for w in sl['options'] if w != cur.get(sl['slot'], {}).get('part')]
            if opts and len(many) < 6:
                many[sl['slot']] = opts[-1]
        if many:
            case('mods-many %s %s' % (base, v['key']), b, {'mods': [{'key': v['key'], 'set': many}], 'experimental': True})
        case('mods-unknown-slot %s %s' % (base, v['key']), b, {'mods': [{'key': v['key'], 'set': {'nope': None}}], 'experimental': True})
        case('mods-unknown-part %s %s' % (base, v['key']), b, {'mods': [{'key': v['key'], 'set': {slots[0]['slot']: '12345678'}}], 'experimental': True})
        case('mods-by-hash %s %s' % (base, v['key']), b, {'mods': [{'key': v['key'], 'set': {slots[0]['hash']: None}}], 'experimental': True})
        case('mods-tracker %s %s' % (base, v['key']), b, {'mods': [{'key': v['key'], 'set': {slots[0]['slot']: 'bcd8a25f'}}], 'experimental': True})
        case('mods-stale %s %s' % (base, v['key']), b, {'mods': [{'key': '12345678', 'set': {slots[0]['slot']: None}}], 'experimental': True})
        for it in r['paintFinishes']['items']:
            case('finish %s %s %s' % (base, v['key'], it['item']), b, {'finishes': [{'key': v['key'], 'finish': it['item']}], 'experimental': True})
            if it is r['paintFinishes']['items'][0]:
                case('finish-noexp %s %s' % (base, v['key']), b, {'finishes': [{'key': v['key'], 'finish': it['item']}]})
                case('finish-then-other %s %s' % (base, v['key']), b, {'finishes': [{'key': v['key'], 'finish': it['item']}], 'experimental': True},
                     then={'finishes': [{'key': v['key'], 'finish': r['paintFinishes']['items'][-1]['item']}], 'experimental': True})
        case('finish-unknown %s %s' % (base, v['key']), b, {'finishes': [{'key': v['key'], 'finish': '12345678'}], 'experimental': True})
    for bad in ({'mods': 'x'}, {'mods': [{'key': '00000000', 'set': {}}]}, {'mods': [{'key': 'zz', 'set': {'bumper_f': None}}]},
                {'mods': [{'key': '12345678'}]}, {'mods': [{'key': '12345678', 'set': {}, 'extra': 1}]},
                {'mods': [{'key': '12345678', 'set': {'bumper_f': None}, 'force': 'y'}]},
                {'mods': [{'key': '12345678', 'set': [['bumper_f', None], ['bumper_f', None]]}]},
                {'finishes': [{'key': '12345678'}]}, {'finishes': 'x'}, {'finishes': [{'key': '12345678', 'finish': 'zz'}]}):
        case('refuse-mods %s %s' % (base, json.dumps(bad)), b, dict(bad, experimental=True))
    # refusals of the request shape
    for bad in ({'bogus': 1}, {'engine': True}, {'add': 'x'}, {'add': [{'model': cat[0]['model'], 'spot': 5}]},
                {'experimental': 'yes'}, {'plates': [{'key': 'zz', 'from': '', 'to': 'A'}]},
                {'upgrades': [{'key': '12345678', 'add': ['brakes']}]}, {'remove': ['guid:00']},
                {'replace': [{'key': '12345678'}]}):
        case('refuse %s %s' % (base, json.dumps(bad)), b, bad)
    d = {k: stats[k] - before[k] for k in stats}
    print('%s: %d passed, %d failed, %d gaps' % (base, d['pass'], d['fail'], d['gap']))

for kind, name, detail in fails[:200]:
    print('%s %s: %s' % (kind, name, detail))
print('%d/%d passed (%d not ported yet)' % (stats['pass'], stats['pass'] + stats['fail'] + stats['gap'], stats['gap']))
sys.exit(1 if stats['fail'] else 0)
