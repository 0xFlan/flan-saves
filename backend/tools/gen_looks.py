#!/usr/bin/env python3
"""Character looks data for Flan Saves, generated from Save Garage's engine (GPL-3.0; see GTA6-NOTICE.txt).

    python3 -I tools/gen_looks.py SAVE_GARAGE_ENGINE_DIR

Writes
  backend/src/CMP/gta6_looks_blob.inc   the looks data (deflated, zlib header) the C engine reads (gta6_looks.c)
  save-editor/src/looks_catalog.inc     the list of looks Flan Saves shows (names, kinds, parts, portraits' model hashes)

Everything a look write needs that doesn't depend on the save comes out of Save Garage's own tables and functions,
evaluated here once: each look's kits per group, its worn pieces, its render-cache entries, and for every kit the
classifications charlooks.py makes of it (role, group, grooming, barber kind, hairstyle, ...). The C engine ports the
part that reads the save (records, worn record, render cache, pointers, the barber hairstyle row).
"""
import os
import random
import struct
import sys
import zlib

ENGINE = os.path.abspath(sys.argv[1])
sys.path.insert(0, ENGINE)
import barber as BB  # noqa: E402
import charlooks as L  # noqa: E402
import charlooksdata as C  # noqa: E402
import charlooksworn as CW  # noqa: E402
import featurelib as fl  # noqa: E402
import hairdata  # noqa: E402
import items  # noqa: E402
import storyhair as SH  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, '..', '..'))

ROLE_NAMES = ['', 'head', 'eyes', 'eyecaps', 'teeth', 'brows', 'lashes', 'overlay', 'complexion', 'decal', 'hair',
              'haircolour', 'hands', 'feet', 'build', 'shape', 'tattoo', 'bodydecal', 'skinset']
GROUPS = ['', 'face', 'hair', 'body']
GROOM = ['', 'brows', 'lashes', 'overlay']
BKIND = ['', 'style', 'colour', 'beard', 'beardColour', 'shade', 'brows', 'lashes', 'otherColour']
SRC = ['game', 'gen', 'save', 'story', 'own', 'community', 'pick']
WHO = ('lucia', 'jason')

F_GEN, F_CW, F_CONFIRMED, F_COMMUNITY, F_FACEONLY, F_SKINUNSURE, F_TESTED, F_PLAYERS, F_RECIPE, F_SAVE, F_PEOPLE = (
    1 << i for i in range(11))


def role_id(r):
    if r is None:
        return 0
    if r not in ROLE_NAMES:
        raise SystemExit('unknown role %r' % r)
    return ROLE_NAMES.index(r)


def h(k):
    return k if isinstance(k, int) else int(k, 16)


# ---- the universe of kits every classification is made for (anything else classifies as nothing)
universe = set()
for who in WHO:
    universe |= {h(k) for k in C.OWN[who]}
universe |= {h(k) for k in L.ROLES}
universe |= {h(k) for k in L._PRESET_KITS}
universe |= set(L._HAIR) | set(L._FACE) | set(L._BEARD)
universe |= set(items.ITEMS)
universe |= {h(k) for k in L.ALL_CACHE}
universe |= {h(k) for k in L.WORN_KITS} | {h(k) for k in L.PIECE_KITS} | {h(k) for k in L.LOOK_TATTOOS}
universe |= {h(k) for k in L.KEEP_KITS}
universe |= set(BB.BROW_IDS) | set(BB.LASH_IDS) | set(BB.BEARD_KITS) | set(BB.BC_ITEMS) | set(BB.BC_SUBS)
universe |= {h(x) for x in BB.ALL_STYLES} | {h(x) for x in BB.ALL_COLOURS} | {h(x) for x in BB.LOOK_HAIR}
universe |= set(hairdata.STYLES) | set(hairdata.COLOURS) | set(SH.STORY_STYLE_IDS) | {SH.STORY_COLOUR}
for p in L.PRESETS.values():
    for g in ('face', 'hair', 'body', 'outfit', 'worn', 'looked', 'zone', 'after'):
        for x in p.get(g) or []:
            universe.add(h(x[0] if isinstance(x, (list, tuple)) else x))
for d in CW.LOOKS.values():
    universe |= {h(k) for k in d['zone'] + d['after']}
universe.discard(0)

piece_slots = {}
for (who, _pid), d in L.LOOK_PIECES.items():
    piece_slots.setdefault(who, set()).update(d['slots'])


def attr(who, kit):
    k = '%08x' % kit
    a = role_id(C.OWN[who].get(k))
    a |= role_id(L.ROLES.get(k)) << 5
    a |= GROUPS.index(L.group_of(who, k) or '') << 10
    a |= GROOM.index(L.grooming(who, k) or '') << 12
    a |= BKIND.index(L._bkind(who, k) or '') << 14
    a |= int(L.shop_piercing(k)) << 18
    a |= int(L.is_style_kit(who, k)) << 19
    a |= int(SH.is_style(kit)) << 20
    a |= GROUPS.index(L._PRESET_KITS.get(k) or '') << 21
    a |= int(k in L.WORN_KITS) << 23
    a |= int(k in L.PIECE_KITS) << 24
    a |= int(k in L.CW_CACHE) << 25
    a |= int(k in L.KEEP_KITS) << 26
    a |= int(k in L.OWN_KEEP[who]) << 27
    slots = piece_slots.get(who)
    e = items.ITEMS.get(kit)
    a |= int(bool(slots and e and e.get('s') in slots and items.WHO_CODE[who] in e.get('c', ''))) << 28
    a |= int(k in L.LOOK_TATTOOS) << 29
    return a


kits = sorted(universe)
attrs = {who: [attr(who, k) for k in kits] for who in WHO}

# every classification of a kit outside the universe is nothing (else the table would be wrong for it)
rng = random.Random(7)
for _ in range(20000):
    k = rng.getrandbits(32)
    if k in universe or k == 0:
        continue
    for who in WHO:
        if attr(who, k):
            raise SystemExit('kit %08x outside the universe classifies as %x for %s' % (k, attr(who, k), who))

cache_keys = sorted(h(k) for k in L.ALL_CACHE)
cache_index = {k: i for i, k in enumerate(cache_keys)}

states = sorted({h(s) for p in L.PRESETS.values() for g in ('face', 'hair', 'body', 'outfit', 'worn', 'pieces')
                 for _, s in p.get(g) or []} | {L.P.KIT_BASE})
state_index = {s: i for i, s in enumerate(states)}

pair_kit, pair_state = [], []


def put_list(xs):
    start = len(pair_kit)
    for x in xs:
        if isinstance(x, (list, tuple)):
            k, s = x
        else:
            k, s = x, L.BASE
        pair_kit.append(h(k))
        pair_state.append(state_index[h(s)])
    return start, len(xs)


strings = bytearray(b'\0')
string_at = {'': 0}


def put_str(s):
    s = s or ''
    if s not in string_at:
        string_at[s] = len(strings)
        strings.extend(s.encode('utf-8') + b'\0')
    return string_at[s]


extra_cache = []        # (kit, bytes) of community looks' own entries
presets = []
catalog = {w: [] for w in WHO}
for (who, pid), p in L.PRESETS.items():
    flags = 0
    flags |= F_GEN if p.get('gen') else 0
    flags |= F_CW if p.get('cw') else 0
    flags |= F_CONFIRMED if p.get('confirmed') else 0
    flags |= F_COMMUNITY if p.get('community') else 0
    flags |= F_FACEONLY if p.get('faceOnly') else 0
    flags |= F_SKINUNSURE if L.skin_unsure(p) else 0
    flags |= F_TESTED if L.proven(p) else 0
    flags |= F_PLAYERS if L.player_confirmed(p) else 0
    flags |= F_RECIPE if L.recipe_of(p) else 0
    flags |= F_SAVE if p.get('save') else 0
    flags |= F_PEOPLE if p.get('kind') == 'people' else 0
    src = p.get('src') or 'game'
    if src not in SRC:
        raise SystemExit('unknown src %r' % src)
    lists = []
    for g in ('face', 'hair', 'body', 'outfit', 'worn', 'looked', 'zone', 'after', 'pieces'):
        lists.append(put_list(p.get(g) or []))
    cc_start = len(extra_cache)
    if p.get('community'):
        for k, v in (p.get('cache') or {}).items():
            extra_cache.append((h(k), v))
    model = p.get('model') or ''
    mhash = fl.joaat(model) if model and not model.startswith('0x') else (int(model, 16) if model else 0)
    presets.append((WHO.index(who), flags, SRC.index(src), put_str(pid), put_str(p.get('name')), put_str(p.get('about')),
                    mhash, lists, (cc_start, len(extra_cache) - cc_start)))
    parts = [g for g in L.PARTS if p.get(g) and (g != 'outfit' or p.get('cw') or p.get('pieces'))]
    note = (L.LOOK_NOTES.get((who, pid)) or {}).get('note') or ''
    pc = L.player_confirmed(p)
    outfit_kits = [k for k in p.get('outfit') or [] if k[1] in L.OUTFIT_STATES]
    catalog[who].append({
        'id': pid, 'name': p.get('name') or pid, 'about': p.get('about') or '', 'model': mhash, 'flags': flags,
        'src': src, 'parts': parts, 'note': note, 'players': (pc or {}).get('note', '') if pc else '',
        'face': len(p.get('face') or []), 'hair': len(p.get('hair') or []), 'body': len(p.get('body') or []),
        'outfit': len(p.get('outfit') or []), 'npcOnly': len(L.npc_only(who, outfit_kits)),
        'hairName': next((SH.name(h(k)) for k, _ in p.get('hair') or [] if SH.is_style(h(k)) and SH.name(h(k))), '')})

cw_lists = [(put_list(d['zone']), put_list(d['after'])) for d in CW.LOOKS.values()]

# ---- the blob
out = bytearray()


def u32s(xs):
    out.extend(struct.pack('<%dI' % len(xs), *xs))


def align():
    while len(out) % 4:
        out.append(0)


out.extend(b'G6LK')
u32s([1, len(kits), len(cache_keys), len(states), len(pair_kit), len(presets), len(cw_lists), len(extra_cache)])
u32s(kits)
u32s(attrs['lucia'])
u32s(attrs['jason'])
u32s([cache_index.get(k, 0xffffffff) for k in kits])
offs, blob = [], bytearray()
for k in cache_keys:
    offs.append(len(blob))
    blob.extend(L.ALL_CACHE['%08x' % k])
offs.append(len(blob))
u32s(offs)
eoffs, eblob = [], bytearray()
for k, v in extra_cache:
    eoffs.append(len(eblob))
    eblob.extend(v)
eoffs.append(len(eblob))
u32s([k for k, _ in extra_cache])
u32s(eoffs)
u32s(states)
u32s(pair_kit)
out.extend(struct.pack('<%dH' % len(pair_state), *pair_state))
align()
for who, flags, src, pid, name, about, mhash, lists, cc in presets:
    u32s([who, flags, src, pid, name, about, mhash])
    for s, n in lists:
        u32s([s, n])
    u32s(list(cc))
for (zs, zn), (as_, an) in cw_lists:
    u32s([zs, zn, as_, an])
u32s([len(blob), len(eblob), len(strings)])
out.extend(blob)
align()
out.extend(eblob)
align()
out.extend(strings)
align()

z = zlib.compress(bytes(out), 9)
inc = os.path.join(REPO, 'backend/src/CMP/gta6_looks_blob.inc')
with open(inc, 'w') as f:
    f.write('/* Generated by backend/tools/gen_looks.py from Save Garage (GPL-3.0, see GTA6-NOTICE.txt). Do not edit. */\n')
    f.write('#define G6_LOOKS_RAW_LEN %du\n#define G6_LOOKS_Z_LEN %du\n' % (len(out), len(z)))
    f.write('static const unsigned char G6_LOOKS_Z[%d] = {\n' % len(z))
    for i in range(0, len(z), 24):
        f.write(','.join(str(c) for c in z[i:i + 24]) + ',\n')
    f.write('};\n')


def cstr(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"').replace('\n', ' ') + '"'


PART_BIT = {'face': 1, 'hair': 2, 'body': 4, 'outfit': 8}
cat = os.path.join(REPO, 'save-editor/src/looks_catalog.inc')
with open(cat, 'w') as f:
    f.write('// Generated by backend/tools/gen_looks.py from Save Garage (GPL-3.0, see backend/GTA6-NOTICE.txt). Do not edit.\n')
    f.write('// {id, name, about, note, players, hair name, model hash, flags, src, parts, face, hair, body, outfit, npcOnly}\n')
    for who in WHO:
        rows = catalog[who]
        f.write('static const LookInfo kLooks_%s[%d] = {\n' % (who, len(rows)))
        for r in rows:
            f.write('    {%s, %s, %s, %s, %s, %s, 0x%08xu, 0x%xu, %d, %d, %d, %d, %d, %d, %d},\n' % (
                cstr(r['id']), cstr(r['name']), cstr(r['about']), cstr(r['note']), cstr(r['players']),
                cstr(r['hairName']), r['model'], r['flags'], SRC.index(r['src']),
                sum(PART_BIT[g] for g in r['parts']), r['face'], r['hair'], r['body'], r['outfit'], r['npcOnly']))
        f.write('};\n')

print('kits %d, cache %d (%d bytes), presets %d, pairs %d, blob %d -> %d deflated' % (
    len(kits), len(cache_keys), len(blob), len(presets), len(pair_kit), len(out), len(z)))
