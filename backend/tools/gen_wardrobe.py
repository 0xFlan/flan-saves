#!/usr/bin/env python3
"""Wardrobe data for Flan Saves, generated from Save Garage's engine (GPL-3.0; see GTA6-NOTICE.txt).

    python3 -I tools/gen_wardrobe.py SAVE_GARAGE_ENGINE_DIR

Writes
  backend/src/CMP/gta6_wardrobe_blob.inc   the wardrobe tables (deflated, zlib header) gta6_wardrobe.c reads
  backend/tools/out/wardrobe_catalog.json  what Flan Saves' Wardrobe browser shows (names, categories, slots, tags,
                                           the saved outfits), for the lead to place in the app

Nothing is hand-copied: every table comes out of Save Garage's own modules (itemcatalog, items, outfitdata, outfits,
equip, outfiteditor, wearstates, garmentdata, gamelabels, tryonpieces, garmentdrops, gamewardrobeitems, charlooks,
storyhair, garmentnames, itemnames), evaluated here once. The C engine ports the logic that reads the save.

Blob layout (all little-endian u32): "G6WD", version, table count, then per table: count, width, count*width words.
The table order is TABLES below; gta6_wardrobe.c names them with the same indices.
"""
import json
import os
import re
import struct
import sys
import zlib

ENGINE = os.path.abspath(sys.argv[1])
sys.path.insert(0, ENGINE)
import charlooks as L  # noqa: E402
import charlooksdata as CD  # noqa: E402
import equip  # noqa: E402
import featurelib as fl  # noqa: E402
import gamelabels  # noqa: E402
import gamewardrobeitems  # noqa: E402
import garmentdata  # noqa: E402
import garmentdrops  # noqa: E402
import garmentnames  # noqa: E402
import hairdata  # noqa: E402
import itemcatalog  # noqa: E402
import itemnames  # noqa: E402
import items  # noqa: E402
import outfitdata as D  # noqa: E402
import outfiteditor as OE  # noqa: E402
import outfits as O  # noqa: E402
import storyhair as SH  # noqa: E402
import tryonpieces  # noqa: E402
import wearstates  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, '..', '..'))
WHO = ('lucia', 'jason')
KINDS = ['', 'clothing', 'nail_polish', 'hair', 'makeup', 'piercing', 'tattoo', 'grillz', 'toenail_polish',
         'phone_wallpaper', 'phone_case', 'phone_ringtone', 'phone_tint', 'weapon', 'weapon_kit', 'attachment', 'camo',
         'finish']
CATS = ['', 'bags', 'bottoms', 'cosmetics', 'gear', 'glasses', 'hair', 'hats', 'jewellery', 'other', 'phone', 'piercings',
        'shoes', 'tattoos', 'tops', 'underwear', 'weapons']
F_STORY, F_WATCH, F_ITEMDB, F_BASE, F_SHOP, F_OWNER_ONLY, F_GAME = (1 << i for i in range(10, 17))


def h(x):
    return x if isinstance(x, int) else int(x, 16)


tables = []


def table(rows, width):
    for r in rows:
        if len(r) != width:
            raise SystemExit('bad row %r' % (r,))
    tables.append((width, rows))
    return len(tables) - 1


# 0 CAT: the catalogue in its own order: id, slot, flags (kind, list, who, tags)
cat = []
for e in itemcatalog.ITEMS:
    k = KINDS.index(e['k'])
    who = (1 if 'L' in e['c'] else 0) | (2 if 'J' in e['c'] else 0)
    f = k | (e['l'] << 5) | (who << 8)
    tg = e.get('tg', ())
    f |= (F_STORY if 'story' in tg else 0) | (F_WATCH if 'watch' in tg else 0) | (F_ITEMDB if 'itemdb' in tg else 0)
    f |= (F_BASE if e.get('b') else 0) | (F_SHOP if e.get('shop') else 0) | (F_GAME if 'game' in tg else 0)
    f |= F_OWNER_ONLY if int(e['id'], 16) in items.OWNER_ONLY else 0
    f |= CATS.index(e['cat']) << 20
    cat.append((int(e['id'], 16), h(e['s']), f))
T_CAT = table(cat, 3)

# 1 OUTFITS, 2 KITS, 3 OWNED_ONLY pieces, 4 STR (the ids)
strpool = bytearray()
outs, kits, oo = [], [], []
for o in D.OUTFITS:
    ko, io, oo_o = len(kits), len(strpool), len(oo)
    for g, s in o['kits']:
        kits.append((h(g), h(s)))
    strpool += o['id'].encode()
    for g in O.OWNED_ONLY.get(o['id'], ()):
        oo.append((h(g),))
    outs.append((WHO.index(o['who']), h(o['slot']), h(o['label']), o['flag'], 1 if o.get('story') else 0,
                 1 if o['name'] else 0, ko, len(o['kits']), io, len(o['id']), oo_o, len(oo) - oo_o))
T_OUTFITS = table(outs, 12)
T_KITS = table(kits, 2)
T_OO = table(oo, 1)
while len(strpool) % 4:
    strpool += b'\0'
T_STR = table([(x,) for x in struct.unpack('<%dI' % (len(strpool) // 4), bytes(strpool))], 1)

# 5 SLOTS: the 31 slot keys in the save's order, 1 for the 11 outfit slots
T_SLOTS = table([(h(s), 1 if s in D.OUTFIT_SLOTS else 0) for s in D.SLOTS], 2)

# 6 WEAR (wearstates.GAME), 7 WSTATES
wear, wst = [], []
WK = {'item': 1, 'model': 2, 'mixed': 3}
for wi, who in enumerate(WHO):
    for g, (k, sts) in sorted(wearstates.GAME[who].items()):
        wear.append((wi, h(g), WK[k], len(wst), len(sts)))
        wst += [(h(s),) for s in sts]
T_WEAR = table(wear, 5)
T_WSTATES = table(wst, 1)

# 8 FAMILY (outfiteditor._family: the colours of one model), only families of two or more
OE._family(0)
fams = {}
for g, v in OE._FAMILY.items():
    if len(v) > 1:
        fams.setdefault(tuple(sorted(v)), None)
fam_ids = {f: i + 1 for i, f in enumerate(sorted(fams))}
T_FAMILY = table(sorted((g, fam_ids[f]) for f in fam_ids for g in f), 2)

# 9 GKIND (equip.garment_kind), 10 KINDSTATES (equip.kind_states per character), 11 SEENBY (equip.STATES_SEEN_BY)
universe = set(items.ITEMS) | {h(x) for x in garmentdata.FOUND}
for who in WHO:
    universe |= {h(g) for g in wearstates.GAME[who]}
universe |= {g for g, _ in kits}
kind_names = sorted({k for k in (equip.garment_kind(g) for g in universe) if k})
gk = sorted((g, kind_names.index(equip.garment_kind(g)) + 1) for g in universe if equip.garment_kind(g))
T_GKIND = table(gk, 2)
ks, kst = [], []
for wi, who in enumerate(WHO):
    equip.kind_states(who, 0)
    for kd, sts in sorted(equip._KINDS[who].items()):
        ks.append((wi, kind_names.index(kd) + 1, len(kst), len(sts)))
        kst += [(s,) for s in sts]
T_KINDSTATES = table(ks, 4)
T_KSTATES = table(kst, 1)
seen = []
for wi, who in enumerate(WHO):
    for sl, d in sorted(equip.STATES_SEEN_BY.get(who, {}).items()):
        for s in sorted(d):
            seen.append((wi, sl, h(s)))
T_SEENBY = table(seen, 3)

# 13 STATES (equip.STATES), 14 OWNER_LABELS, 15 TRYON_WHO, 16 ONE_BODY, 17 DROPPED, 18 DROPPED_OK, 19 NO_SHOW
T_STATES = table(sorted((s,) for s in equip.STATES), 1)
T_OWNER_LABELS = table(sorted((h(x),) for x in gamelabels.OWNER_LABELS), 1)
tw = {}
for x, v in tryonpieces.BY_ID.items():
    if v.get('who'):
        tw[h(x)] = v['who']
for x, v in items.TRY_ON.items():
    if v.get('who'):
        tw[h(x)] = v['who']
T_TRYON = table(sorted((g, WHO.index(w)) for g, w in tw.items()), 2)
T_ONE_BODY = table(sorted((g, WHO.index(w)) for g, w in OE.ONE_BODY.items()), 2)
T_DROPPED = table(sorted((g,) for g in garmentdrops.DROPPED), 1)
T_DROPPED_OK = table(sorted((h(g),) for g in tryonpieces.DROPPED_OK), 1)
T_NO_SHOW = table(sorted((g,) for g in tryonpieces.NO_SHOW_INT), 1)

# 20 OWNED_ONLY_G (outfits.owned_only per character, over the item database's garments)
ow = []
for wi, who in enumerate(WHO):
    for x in sorted(gamewardrobeitems.GAME_ITEMS):
        if O.owned_only(x, who):
            ow.append((wi, h(x)))
T_OWNED_ONLY_G = table(ow, 2)

# 21 HEADS (charlooks.is_head), 22 HAIRK (items.look_styles' hair test), per character, over the look tables
lk = set()
for who in WHO:
    lk |= {h(k) for k in CD.OWN[who]}
lk |= {h(k) for k in L.ROLES} | set(hairdata.STYLES) | {h(x) for x in SH.STORY_STYLE_IDS} | set(items.ITEMS)
lk |= {h(x) for x in garmentdata.FOUND}
heads, hairk = [], []
for wi, who in enumerate(WHO):
    for k in sorted(lk):
        x = '%08x' % k
        if L.is_head(who, x):
            heads.append((wi, k))
        if (L.ROLES.get(x) or CD.OWN[who].get(x)) == 'hair' or SH.is_style(k):
            hairk.append((wi, k))
T_HEADS = table(heads, 2)
T_HAIRK = table(hairk, 2)

# 23 PS5_SEEN, 24 HIDES, 25 TIGHTS, 26 UNDIES, 27 VEST (player.VEST per character), 28 NAMED_SLOT
import player as P  # noqa: E402
T_PS5 = table(sorted((wi, g, s) for wi, who in enumerate(WHO) for g, s in OE.PS5_SEEN[who]), 3)
T_HIDES = table(sorted((wi, g) for wi, who in enumerate(WHO) for g in equip.HIDES[who]), 2)
T_TIGHTS = table(sorted((g,) for g in OE.TIGHTS), 1)
T_UNDIES = table(sorted((g,) for g in OE.UNDIES), 1)
T_VEST = table([(P.VEST[w], P.VEST_SLOT) for w in WHO], 2)
T_NAMED_SLOT = table(sorted(equip.NAMED_SLOT.items()), 2)

# the constants gta6_wardrobe.c checks against Save Garage (the C file names them; a mismatch stops the generator)
CONST = {'BASE': equip.BASE, 'GENERIC': OE.GENERIC, 'HIDDEN': O.HIDDEN, 'LIMIT': O.LIMIT, 'MAX_KITS': OE.MAX_KITS,
         'OUTFIT_LABEL': O.OUTFIT_LABEL, 'WORN_RECORD': OE.WORN_RECORD, 'KIND_MIN': equip.KIND_MIN,
         'SLOT_UNDER_LOWER': OE.SLOT_UNDER_LOWER, 'ITEM_MAX': items.ITEM_MAX, 'ITEM_HEADROOM': items.ITEM_HEADROOM,
         'WARDROBE': items.WARDROBE, 'WARDROBE_SLOT': items.WARDROBE_SLOT, 'PHONE': items.PHONE,
         'PHONE_SLOT': items.PHONE_SLOT, 'HAIR_STYLE_SLOT': items.HAIR_STYLE_SLOT,
         'HAIR_COLOUR_SLOT': items.HAIR_COLOUR_SLOT, 'GAME_UNHELD': 0xfa12e791}
assert sorted(items.BEARD_SLOTS) == [0x104ddb0a, 0x1eeeb258, 0xda736954]
assert O.RETIRED == {'l-ca6379ea': ('lucia', 'Officer XXX')}
T_CONST = table([(v,) for v in CONST.values()], 1)

# ---- the blob
words = [struct.pack('<4sII', b'G6WD', 1, len(tables))]
for width, rows in tables:
    words.append(struct.pack('<II', len(rows), width))
    words.append(struct.pack('<%dI' % (len(rows) * width), *[v & 0xffffffff for r in rows for v in r]))
raw = b''.join(words)
z = zlib.compress(raw, 9)
inc = os.path.join(REPO, 'backend', 'src', 'CMP', 'gta6_wardrobe_blob.inc')
with open(inc, 'w') as f:
    f.write('/* Generated by backend/tools/gen_wardrobe.py from Save Garage (GPL-3.0, see GTA6-NOTICE.txt). Do not edit. */\n')
    f.write('#define G6_WD_RAW_LEN %du\n#define G6_WD_Z_LEN %du\n#define G6_WD_TABLES %d\n' % (len(raw), len(z), len(tables)))
    for name, v in CONST.items():
        f.write('#define G6_WD_%s 0x%08xu\n' % (name, v))
    f.write('static const unsigned char G6_WD_Z[%d] = {\n' % len(z))
    for i in range(0, len(z), 24):
        f.write(','.join(str(c) for c in z[i:i + 24]) + ',\n')
    f.write('};\n')

# ---- the catalogue the Flan Saves browser shows
slot_names = {fl.joaat(n): n for n in tuple(itemnames.SLOT_NAMES) + equip.EXTRA_SLOTS}
out_items = []
for e in itemcatalog.ITEMS:
    if e['k'] in items.GEAR_KINDS:
        continue
    x = int(e['id'], 16)
    parts = garmentnames.parts(x)
    out_items.append({'id': e['id'], 'kind': e['k'], 'cat': e['cat'], 'who': e['c'], 'slot': e['s'],
                      'slotName': slot_names.get(h(e['s'])), 'name': garmentnames.label(x) or e.get('t') or e.get('n'),
                      'words': parts[0] if parts else None, 'style': parts[1] if parts else None,
                      'colour': parts[2] if parts else None, 'tags': e.get('tg', []),
                      **({'internal': e['n']} if e.get('n') else {}), **({'shop': e['shop']} if e.get('shop') else {})})
out_outfits = []
for o in D.OUTFITS:
    out_outfits.append({'id': o['id'], 'who': o['who'], 'name': o['name'] or O.label_name(int(o['label'], 16)),
                        'label': o['label'], 'src': o['src'], 'story': bool(o.get('story')),
                        'tested': o['src'] == 'leonida' or bool(o.get('tested')), 'pieces': len(o['kits']),
                        **({'title': o['title'], 'group': o['group'], 'chapter': o['chapter']} if o.get('story') else {}),
                        'notes': list(o.get('notes', ()))})
os.makedirs(os.path.join(HERE, 'out'), exist_ok=True)
with open(os.path.join(HERE, 'out', 'wardrobe_catalog.json'), 'w') as f:
    json.dump({'source': 'Save Garage (GPL-3.0, see GTA6-NOTICE.txt), generated by backend/tools/gen_wardrobe.py',
               'categories': itemcatalog.TYPES if isinstance(itemcatalog.TYPES, dict) else None, 'tags': itemcatalog.TAGS,
               'cats': CATS[1:], 'items': out_items, 'outfits': out_outfits,
               'outfitSlots': list(D.OUTFIT_SLOTS), 'hiddenSlot': '%08x' % O.HIDDEN, 'limit': O.LIMIT,
               'itemMax': items.ITEM_MAX, 'itemLimit': items.ITEM_LIMIT, 'itemHeadroom': items.ITEM_HEADROOM},
              f, separators=(',', ':'))
print('blob %d bytes raw, %d deflated, %d tables; catalogue %d items, %d outfits'
      % (len(raw), len(z), len(tables), len(out_items), len(out_outfits)))
print('tables:', {n: i for n, i in globals().items() if n.startswith('T_')})

# ---- the same catalogue for the Flan Saves app (save-editor/src/wardrobe_catalog.inc): garments and saved outfits
APP_CATS = ['tops', 'bottoms', 'shoes', 'hats', 'glasses', 'jewellery', 'underwear', 'bags', 'other']
TAG_BITS = {'story': 1, 'watch': 2, 'edited': 4, 'itemdb': 8, 'gamedata': 16}


def cstr(x):
    return '"' + (x or '').replace('\\', '\\\\').replace('"', '\\"') + '"'


app = os.path.join(HERE, '..', '..', 'save-editor', 'src', 'wardrobe_catalog.inc')
garments = [e for e in out_items if e['kind'] == 'clothing' and e['cat'] in APP_CATS]
garments.sort(key=lambda e: (APP_CATS.index(e['cat']), (e['words'] or e['name']).lower(), e['style'] or 0, e['colour'] or 0, e['id']))
with open(app, 'w') as f:
    f.write('// Generated by backend/tools/gen_wardrobe.py from Save Garage (GPL-3.0, see backend/GTA6-NOTICE.txt). Do not edit.\n')
    f.write('// garments {id, who (1 Lucia, 2 Jason), category, tags (1 story, 2 watch, 4 edited, 8 itemdb, 16 gamedata,\n')
    f.write('// 32 shop), style, colour, name}; outfits {id, who (0 Lucia, 1 Jason), name, story, tested, pieces, note}\n')
    f.write('static const char *const kWdCats[%d] = {%s};\n' % (len(APP_CATS), ', '.join(cstr(c.capitalize()) for c in APP_CATS)))
    f.write('static const WdGarment kWdGarments[%d] = {\n' % len(garments))
    for e in garments:
        who = (1 if 'L' in e['who'] else 0) | (2 if 'J' in e['who'] else 0)
        tags = sum(b for t, b in TAG_BITS.items() if t in e['tags']) | (32 if e.get('shop') else 0)
        f.write('    {0x%su, %d, %d, %d, %d, %d, %s},\n' % (e['id'], who, APP_CATS.index(e['cat']), tags, e['style'] or 0,
                                                       e['colour'] or 0, cstr(e['words'] or e['name'])))
    f.write('};\n')
    f.write('static const WdOutfit kWdOutfits[%d] = {\n' % len(out_outfits))
    variant = {o['id']: o.get('variant') for o in D.OUTFITS}
    names = {}
    for o in out_outfits:
        names.setdefault((o['who'], o['name']), []).append(o['id'])
    shown = {}
    for (who, name), ids in names.items():
        for n, oid in enumerate(ids):
            v = variant.get(oid)
            shown[oid] = name if len(ids) == 1 else '%s (%s)' % (name, v.replace('_', ' ').capitalize() if v else 'look %d' % (n + 1))
    for o in sorted(out_outfits, key=lambda o: (o['who'] != 'lucia', o['story'], shown[o['id']].lower())):
        f.write('    {%s, %d, %s, %d, %d, %d, %s},\n' % (cstr(o['id']), 0 if o['who'] == 'lucia' else 1, cstr(shown[o['id']]),
                                                    int(o['story']), int(o['tested']), o['pieces'],
                                                    cstr('; '.join(o['notes'])[:120])))
    f.write('};\n')
    # the shop cosmetics (hair, make-up, nail polish, grillz): names for the Salon and Shop items lists
    COS = {'nail_polish': 2, 'hair': 3, 'makeup': 4, 'grillz': 7, 'toenail_polish': 8}   # gta6_wardrobe.c K_* codes
    cos = sorted((e for e in out_items if e['kind'] in COS), key=lambda e: e['id'])
    f.write('static const WdCosmetic kWdCosmetics[%d] = {\n' % len(cos))
    for e in cos:
        f.write('    {0x%su, %d, %s},\n' % (e['id'], COS[e['kind']], cstr(e['name'] or e['words'] or e['id'])))
    f.write('};\n')
print('app catalogue: %d garments, %d outfits, %d cosmetics -> %s' % (len(garments), len(out_outfits), len(cos), os.path.relpath(app)))
