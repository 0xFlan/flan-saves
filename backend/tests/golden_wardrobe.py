#!/usr/bin/env python3
"""Golden tests for the wardrobe: Flan Saves' C engine (wardrobe_tool) vs Save Garage's items.apply (the Wardrobe's
own adds, worn_guard=True), removeclothes.apply, outfits.apply, outfiteditor.apply and equip.apply.

  python3 -I golden_wardrobe.py WARDROBE_TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...] [--only items,outfits,...] [-v]

Each case runs the same edit through both engines (the parts in savedit.apply's order, under money.edit_start) and
requires byte-identical JSAV, or that both refuse with the same code. Chained cases apply a first edit with Save Garage
and then compare the second. Saves are personal data: keep them out of the repository.
"""
import json
import os
import random
import subprocess
import sys
import tempfile

args = list(sys.argv[1:])
verbose = '-v' in args
if verbose:
    args.remove('-v')
only = None
if '--only' in args:
    i = args.index('--only')
    only = set(args[i + 1].split(','))
    del args[i:i + 2]
tool, engine, saves = args[0], args[1], args[2:]
sys.path.insert(0, engine)
import equip  # noqa: E402
import featurelib as fl  # noqa: E402
import items  # noqa: E402
import money  # noqa: E402
import outfitdata as D  # noqa: E402
import outfiteditor as OE  # noqa: E402
import outfits as O  # noqa: E402
import removeclothes  # noqa: E402

work = tempfile.mkdtemp(prefix='g6wardrobe-')
rng = random.Random(1226)
WHO = ('lucia', 'jason')


def code_of(e):
    return str(e).split(':')[0].strip()


def sg_apply(b, edits):
    """savedit.apply's order for the wardrobe parts, under money.edit_start."""
    items0 = money.item_counts(b)
    try:
        with money.edit_start({w: items0[n] for n, w in enumerate(WHO) if n in items0}):
            if edits.get('removeClothing'):
                b, _ = removeclothes.apply(b, edits['removeClothing'])
            ch = edits.get('items')
            if edits.get('clothingAll'):
                c = edits['clothingAll']
                who = None if c.get('who', 'both') == 'both' else c['who']
                extra = items.clothing_choice(who, c.get('story', False), c.get('watches', False))['add']
                ch = {'add': (ch or {}).get('add', []) + extra}
            if ch:
                b, _ = items.apply(b, ch, worn_guard=True)
            looks0 = b
            if edits.get('outfitEditor'):
                if edits.get('outfits'):
                    _a, clears, places = O._choice(edits['outfits'])
                    norm = OE._norm(edits['outfitEditor'])
                    for who, (slots, *_f) in norm.items():
                        if set(slots) & (set(clears.get(who, ())) | set(places.get(who, {}).values())):
                            raise fl.FeatureError('outfit_slot_twice')
                b, _ = OE.apply(b, edits['outfitEditor'])
            if edits.get('outfits'):
                b, _ = O.apply(b, edits['outfits'])
            if edits.get('equip'):
                b, _ = equip.apply(b, edits['equip'], evidence=looks0)
        return b, None
    except fl.FeatureError as e:
        return None, str(e)


def c_apply(b, edits):
    src, dst, ed = os.path.join(work, 'in.jsav'), os.path.join(work, 'out.jsav'), os.path.join(work, 'e.json')
    open(src, 'wb').write(b)
    items0 = money.item_counts(b)
    json.dump(dict(edits, editStart=[items0.get(0, 0), items0.get(1, 0)]), open(ed, 'w'))
    if os.path.exists(dst):
        os.remove(dst)
    r = subprocess.run([tool, 'apply', src, ed, dst], capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr.strip().replace('error: ', '')
    return open(dst, 'rb').read(), None


def case(b, edits):
    ref, rerr = sg_apply(b, edits)
    got, cerr = c_apply(b, edits)
    if ref is None:
        ok = cerr is not None and code_of(cerr) == code_of(rerr)
        return ok, 'both refuse (%s / %s)' % (rerr, cerr)
    if got is None:
        return False, 'C refused: %s' % cerr
    if ref == b and got == b:
        return True, 'no change'
    return got == ref, ('changed' if ref != b else 'no change') if got == ref else 'bytes differ (%d vs %d)' % (len(got), len(ref))


def clothing_of(who):
    return [e['id'] for e in items.itemcatalog.ITEMS if e['l'] == 4 and items.WHO_CODE[who] in e['c']]


def kind_of(who, kinds):
    return [e['id'] for e in items.itemcatalog.ITEMS if e['k'] in kinds and items.WHO_CODE[who] in e['c']]


def cases_items(b):
    out = []
    st = items.clothing_status(b)
    for who in WHO:
        cl = clothing_of(who)
        out.append(('items one %s' % who, {'items': {'add': [{'owner': who, 'item': rng.choice(cl)}]}}))
        for k in (5, 40, 300):
            out.append(('items %d %s' % (k, who), {'items': {'add': [{'owner': who, 'item': x} for x in rng.sample(cl, k)]}}))
        for kinds in (('makeup',), ('nail_polish', 'toenail_polish'), ('tattoo',), ('grillz',), ('piercing',),
                      ('phone_case', 'phone_tint', 'phone_wallpaper', 'phone_ringtone'), ('hair',)):
            ids = kind_of(who, kinds)
            if ids:
                out.append(('items %s %s' % ('/'.join(kinds), who), {'items': {'add': [{'owner': who, 'item': x} for x in rng.sample(ids, min(6, len(ids)))]}}))
                out.append(('items one %s %s' % (kinds[0], who), {'items': {'add': [{'owner': who, 'item': rng.choice(ids)}]}}))
        # the garments the outfit worn holds (WORN NOW) and ones already owned
        worn = items.worn_kits(b).get(who) or ()
        wl = ['%08x' % h for h in worn if h in items.ITEMS and items.ITEMS[h]['k'] == 'clothing']
        if wl:
            out.append(('items worn pieces %s' % who, {'items': {'add': [{'owner': who, 'item': x} for x in wl] + [{'owner': who, 'item': cl[0]}]}}))
        for story, watches in ((False, False), (True, False), (False, True), (True, True)):
            out.append(('clothingAll %s story=%s watches=%s' % (who, story, watches),
                        {'clothingAll': {'who': who, 'story': story, 'watches': watches}}))
    out.append(('clothingAll both', {'clothingAll': {'who': 'both', 'story': False, 'watches': False}}))
    out.append(('clothingAll both story watches', {'clothingAll': {'who': 'both', 'story': True, 'watches': True}}))
    mix = [{'owner': w, 'item': x} for w in WHO for x in rng.sample(clothing_of(w), 50) + rng.sample(kind_of(w, ('makeup', 'tattoo', 'hair')), 3)]
    rng.shuffle(mix)
    out.append(('items mixed both', {'items': {'add': mix}}))
    # refusals
    lc = [e['id'] for e in items.itemcatalog.ITEMS if e['l'] == 4 and e['c'] == 'L']
    out.append(('refuse other character', {'items': {'add': [{'owner': 'jason', 'item': lc[0]}]}}))
    out.append(('refuse not in catalogue', {'items': {'add': [{'owner': 'lucia', 'item': 'deadbeef'}]}}))
    out.append(('refuse bad hex', {'items': {'add': [{'owner': 'lucia', 'item': 'xyz'}]}}))
    out.append(('refuse bad owner', {'items': {'add': [{'owner': 'niko', 'item': lc[0]}]}}))
    out.append(('refuse bad key', {'items': {'add': [], 'drop': []}}))
    out.append(('item with 0x', {'items': {'add': [{'owner': 'lucia', 'item': '0x' + lc[1]}]}}))
    out.append(('item twice', {'items': {'add': [{'owner': 'lucia', 'item': lc[2]}, {'owner': 'lucia', 'item': lc[2]}]}}))
    return out


def cases_remove(b):
    out = []
    st = removeclothes.status(b)
    for who in WHO:
        s = st[who]
        if 'problem' in s:
            continue
        offered = s['items']
        if offered:
            out.append(('remove one %s' % who, {'removeClothing': {'remove': [{'owner': who, 'item': offered[0]}]}}))
            out.append(('remove 20 %s' % who, {'removeClothing': {'remove': [{'owner': who, 'item': x} for x in rng.sample(offered, min(20, len(offered)))]}}))
        out.append(('remove all %s' % who, {'removeClothing': {'all': [who]}}))
        out.append(('remove wornFix %s' % who, {'removeClothing': {'wornFix': [who]}}))
        kept = [e['id'] for e in items.itemcatalog.ITEMS if 'story' in e['tg'] and e['l'] == 4 and items.WHO_CODE[who] in e['c'] and not e.get('shop')]
        out.append(('refuse remove story %s' % who, {'removeClothing': {'remove': [{'owner': who, 'item': kept[0]}]}}))
        out.append(('refuse remove makeup %s' % who, {'removeClothing': {'remove': [{'owner': who, 'item': kind_of(who, ('makeup', 'tattoo'))[0]}]}}))
        notown = [x for x in clothing_of(who) if int(x, 16) not in items._State(items.guns._inventories(fl.Save(b).text(money.SEC_INV))[1][items.NTH[who]], who).have]
        out.append(('remove not owned %s' % who, {'removeClothing': {'remove': [{'owner': who, 'item': notown[0]}]}}))
    out.append(('remove all both', {'removeClothing': {'all': ['lucia', 'jason']}}))
    out.append(('refuse remove empty', {'removeClothing': {}}))
    out.append(('refuse remove bad', {'removeClothing': {'all': ['niko']}}))
    out.append(('remove then add', {'removeClothing': {'all': ['lucia']}, 'clothingAll': {'who': 'lucia'}}))
    return out


def cases_outfits(b):
    out = []
    r = O.read(b)
    for c in r['characters']:
        who = c['key']
        ids = [o['id'] for o in c['outfits']]
        bundled = [o['id'] for o in c['outfits'] if not o.get('story')]
        story = [o['id'] for o in c['outfits'] if o.get('story')]
        used = [s['slot'] for s in c['outfitSlots'] or [] if not s['empty']]
        listed_used = [s for s in used if s != '%08x' % O.HIDDEN]
        for oid in bundled:
            out.append(('outfit %s' % oid, {'outfits': {who: [oid]}}))
        for oid in rng.sample(story, min(12, len(story))):
            out.append(('story outfit %s' % oid, {'outfits': {who: [oid]}}))
        out.append(('outfits all %s' % who, {'outfits': {who: 'all'}}))
        # clear every slot, then fill all with bundled outfits: every slot gets one
        out.append(('outfits clear all + all %s' % who, {'outfits': {who: {'add': 'all', 'clear': list(D.OUTFIT_SLOTS)}}}))
        out.append(('outfits clear all %s' % who, {'outfits': {who: {'clear': list(D.OUTFIT_SLOTS)}}}))
        for s in listed_used[:6]:
            oid = rng.choice(bundled)
            out.append(('outfit replace %s in %s' % (oid, s), {'outfits': {who: {'add': [oid], 'clear': [s], 'place': {oid: s}}}}))
        picks = rng.sample(bundled, min(10, len(bundled)))
        out.append(('outfits clear+10 %s' % who, {'outfits': {who: {'add': picks, 'clear': list(D.OUTFIT_SLOTS)}}}))
        out.append(('outfits story clear+5 %s' % who, {'outfits': {who: {'add': rng.sample(story, 5), 'clear': listed_used[:5]}}}))
        # every slot, one by one, with a place
        for s in D.OUTFIT_SLOTS:
            if s == '%08x' % O.HIDDEN:
                continue
            oid = rng.choice(bundled + story)
            out.append(('outfit into %s' % s, {'outfits': {who: {'add': [oid], 'clear': [s], 'place': {oid: s}}}}))
        out.append(('refuse place hidden %s' % who, {'outfits': {who: {'add': [bundled[0]], 'place': {bundled[0]: '%08x' % O.HIDDEN}}}}))
        out.append(('refuse place not added %s' % who, {'outfits': {who: {'add': [bundled[0]], 'place': {bundled[1]: D.OUTFIT_SLOTS[0]}}}}))
        out.append(('refuse game slot clear %s' % who, {'outfits': {who: {'clear': [D.SLOTS[0]]}}}))
        out.append(('refuse bad slot %s' % who, {'outfits': {who: {'clear': ['zz']}}}))
    out.append(('refuse other character outfit', {'outfits': {'lucia': [[o['id'] for o in D.OUTFITS if o['who'] == 'jason'][0]]}}))
    out.append(('retired pick', {'outfits': {'lucia': ['l-ca6379ea']}}))
    out.append(('both all', {'outfits': {'lucia': 'all', 'jason': 'all'}}))
    out.append(('both clear+all', {'outfits': {'lucia': {'add': 'all', 'clear': list(D.OUTFIT_SLOTS)}, 'jason': {'add': 'all', 'clear': list(D.OUTFIT_SLOTS)}}}))
    out.append(('refuse bad key', {'outfits': {'niko': 'all'}}))
    return out


GROUPS = {'items': cases_items, 'remove': cases_remove, 'outfits': cases_outfits}


def chains(b):
    """A second edit on a save Save Garage edited first."""
    out = []
    for who in WHO:
        out.append(('chain add-all then remove-all %s' % who, {'clothingAll': {'who': who}}, {'removeClothing': {'all': [who]}}))
        out.append(('chain add-all then add again %s' % who, {'clothingAll': {'who': who}}, {'clothingAll': {'who': who, 'story': True}}))
        out.append(('chain clear then outfits %s' % who, {'outfits': {who: {'clear': list(D.OUTFIT_SLOTS)}}}, {'outfits': {who: 'all'}}))
        out.append(('chain remove then outfits %s' % who, {'removeClothing': {'all': [who]}}, {'outfits': {who: {'add': 'all', 'clear': list(D.OUTFIT_SLOTS)}}}))
    return out


failed = total = 0
for path in saves:
    b = open(path, 'rb').read()
    cs = []
    for g, fn in GROUPS.items():
        if only and g not in only:
            continue
        cs += [(g, n, e, None) for n, e in fn(b)]
    if not only or 'chains' in only:
        cs += [('chains', n, a, z) for n, a, z in chains(b)]
    passed = 0
    for g, name, first, second in cs:
        total += 1
        if second is None:
            ok, detail = case(b, first)
        else:
            mid, err = sg_apply(b, first)
            if mid is None:
                ok, detail = False, 'first step refused by Save Garage: %s' % err
            else:
                ok, detail = case(mid, second)
        if ok:
            passed += 1
            if verbose:
                print('ok   %s: %s (%s)' % (os.path.basename(path), name, detail))
        else:
            failed += 1
            print('FAIL %s: %s (%s)' % (os.path.basename(path), name, detail))
    print('%s: %d/%d passed' % (os.path.basename(path), passed, len(cs)))
print('%d/%d passed' % (total - failed, total))
sys.exit(1 if failed else 0)
