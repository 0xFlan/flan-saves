#!/usr/bin/env python3
"""Garage data for Flan Saves, generated from Save Garage's engine (GPL-3.0; see GTA6-NOTICE.txt).

    python3 -I tools/gen_garage.py SAVE_GARAGE_ENGINE_DIR

Writes
  backend/src/CMP/gta6_garage_data.inc   the tables the C garage engine reads (gta6_garage*.c): models, properties,
                                         edition cars, police variants, standouts, plate words, compendium pages, and a
                                         deflated blob with every record build (stock part lists, donor records) and
                                         child-row list an add writes
  backend/tools/out/garage_catalog.json  the catalogue Flan Saves shows (vehicles, police looks, standouts, properties,
                                         edition cars, trunk catalogue), the static half of garage.read()

Every build is evaluated here with Save Garage's own functions (_donor, _police_build, _standout_build, ARMED,
_vehicle_child_rows), as an add would use it, so the C side only ports what depends on the save (GUIDs, serials, record
ids and numbers, plates, the footer word, the rows' parents).
"""
import json
import os
import struct
import sys
import zlib

ENGINE = os.path.abspath(sys.argv[1])
sys.path.insert(0, ENGINE)
import garage as G  # noqa: E402
import garagearmed as garm  # noqa: E402
import garagepolice as gp  # noqa: E402
import garagepolicevariants as gpv  # noqa: E402
import garageplates as gpl  # noqa: E402
import standout  # noqa: E402
import vehicles_compendium as vc  # noqa: E402
import checklist  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, '..', '..'))
M32 = 0xffffffff

TAGS = {'garage_seen': 0, 'garage_unseen': 1, 'edition': 2}
KINDS = ['garage', 'safehouse', 'story', 'impound', 'unavailable', 'edition', 'property']

# ---- builds and child-row lists, deduplicated
builds, build_ix = [], {}
lists, list_ix = [], {}


def add_list(rows):
    if rows is None:
        return -1
    key = tuple((r[0] & M32, r[1] & M32, bool(r[2])) for r in rows)
    if key not in list_ix:
        list_ix[key] = len(lists)
        lists.append(key)
    return list_ix[key]


def add_build(d):
    """A build as Save Garage hands it to _record_raw_bytes: stock (spec, model, preset, words) or donor (raw bytes)."""
    if d is None:
        return -1
    flags = 1 if d.get('keep_plate_words') else 0
    if d.get('kind') == 'stock':
        parts = d.get('parts')
        if parts is not None:
            words = tuple(p & M32 for p in parts)
        else:
            b = bytes.fromhex(d['parts_hex'])
            words = struct.unpack('<%dI' % (len(b) // 4), b)
        ch = add_list(d.get('children')) if d.get('children') is not None else -1
        key = ('s', d['spec'] & M32, d['model'] & M32, d.get('preset', 0) & M32, flags, words, ch)
    else:
        raw = bytes.fromhex(d['hex'])
        if zlib.crc32(raw) & M32 != d['crc']:
            raise SystemExit('donor crc')
        model = struct.unpack_from('<I', raw, 20)[0]
        ch = -1
        key = ('d', struct.unpack_from('<I', raw, 16)[0], model, d.get('preset', 0) & M32, flags, raw, ch)
    if key not in build_ix:
        build_ix[key] = len(builds)
        builds.append(key)
    return build_ix[key]


def src_code(d):
    if d is None:
        return 0
    s = d.get('source')
    return {'native': 1, 'gamedata': 2}.get(s, 3)


# ---- models
F_SPECIAL, F_HELD, F_CALLABLE, F_CALLABLE_EXP, F_SLOT_CAR, F_EDITION_EXP, F_POLICE_PARTS, F_PSPEC_PS5, F_D_UPGRADES, \
    F_CYCLE, F_PAGE, F_NOT_OFFERED, F_CRASH, F_CRASH_SPEC, F_CRASH_CALL, F_AIRCRAFT = (1 << i for i in range(16))
models = []
for mh, m in G.MODELS.items():
    d = G._donor(mh, False)
    flags = 0
    flags |= F_SPECIAL if mh in G.SPECIAL_VEHICLES else 0
    flags |= F_HELD if mh in G.HELD_BACK else 0
    flags |= F_CALLABLE if mh in G.CALLABLE else 0
    flags |= F_CALLABLE_EXP if mh in G.CALLABLE_EXP else 0
    flags |= F_SLOT_CAR if mh in G.SLOT_CARS else 0
    flags |= F_EDITION_EXP if mh in G.EDITION_EXPERIMENTAL else 0
    flags |= F_POLICE_PARTS if gp.police_parts(mh) else 0
    flags |= F_PSPEC_PS5 if mh in G.POLICE_SPEC_PS5 else 0
    flags |= F_D_UPGRADES if d is not None and d['upgrades'] else 0
    flags |= F_CYCLE if m['gameClass'] == 'VC_CYCLE' else 0
    flags |= F_CRASH if mh in G.CRASH_WARN_MODELS else 0
    flags |= F_CRASH_SPEC if mh in G.CRASH_WARN_POLICE_SPEC else 0
    flags |= F_CRASH_CALL if mh in G.CRASH_WARN_CALL else 0
    flags |= F_AIRCRAFT if mh in G.AIRCRAFT else 0
    name = m['name']
    ckey, cq, ccap = 0, 0, 0
    if name and name in vc.PAGE_OF:
        flags |= F_PAGE
        if name in vc.NOT_OFFERED:
            flags |= F_NOT_OFFERED
        ckey = vc.key_of(name)
        cq = vc.PAGE_OF[name][1]
        ccap = vc.CAPS.get(cq, -1)
    try:
        pol = G._police_build(mh)
    except Exception:
        pol = None
    models.append({
        'hash': mh, 'item': m['item'] & M32, 'name': name, 'label': G.model_label(mh), 'class': m['class'],
        'tag': TAGS[m['tag']], 'trunk': m['trunk'] or 0, 'edition': m['edition'] or '', 'flags': flags,
        'src': src_code(d), 'b_plain': add_build(d), 'b_police': add_build(pol),
        'b_armed': add_build(G._tracker_free(garm.ARMED[mh])) if mh in garm.ARMED else -1,
        'c_plain': add_list(G._vehicle_child_rows(mh)) if name or True else -1,
        'c_police': add_list(G._vehicle_child_rows(mh, True)) if pol is not None or gp.mod_rows(mh) else -1,
        'pspec': G.POLICE_SPEC.get(mh, 0) & M32, 'ckey': ckey, 'cq': cq, 'ccap': ccap,
        'tracker_slot': G.J('slotid_vmod_%s_base_tracker' % name) if name else 0,
        'corder': vc.ORDER.index(name) if name in vc.ORDER else -1,
    })

# ---- edition cars
editions = []
for mh, e in G.EDITIONS.items():
    editions.append({'model': mh, 'name': e['model'], 'edition': e['edition'], 'slot': e['slot'], 'serial': e['serial'],
                     'garage': e['garage'], 'kit': e['kit'], 'kit_slot': G.J('slotid_vmod_%s_base_kits' % e['model']),
                     'registration': e['registration'], 'trunk': e['trunk'], 'bits': e['delivered_bits'],
                     'preset': e['delivered_preset'] & M32, 'build': add_build(G._donor(mh, True))})

# ---- police variants
variants = []
for v in gpv.VARIANTS:
    mh = v['model']
    b = G._police_build(mh, v['key']) if mh in G.MODELS else None
    variants.append({'key': v['key'], 'model': mh, 'build': add_build(b),
                     'child': add_list(G._vehicle_child_rows(mh, True, v['key'])) if b is not None else -1,
                     'exp': 1 if v.get('experimental') else 0, 'label': v['label'],
                     'sig': add_list([(w, 0, False) for w in v['signature']])})

# ---- standouts
standouts = []
for (mh, preset), recipe in standout.offered():
    try:
        row = G._standout_build(mh, preset, recipe)
        b = add_build(row)
        name = row['name']
    except Exception:
        b, name = -1, ''
    standouts.append({'model': mh, 'preset': preset, 'build': b, 'called': 1 if standout.called(mh, preset) else 0,
                      'name': name})

# ---- properties
props = []
for pid, p in G.PROPERTIES.items():
    props.append({'id': pid, 'kind': KINDS.index(p['kind']), 'storage': p['storage'] & M32,
                  'containers': [tuple((x if x is not None else 0xffffffff) & M32 for x in c) for c in p['containers']],
                  'state': -1 if p['state'] is None else p['state'], 'counted': int(bool(p['counted'])),
                  'sold': int(bool(p['sold'])), 'story': int(bool(p['storyGiven'])), 'label': G.property_label(pid),
                  'unown': G._unown_refusal(pid) or ''})
if max(len(p['containers']) for p in props) > 4:
    raise SystemExit('too many containers')

# ---- checklist lines (overall figure)
lines = [(checklist.fl.h(ln['qual']), ln['weight']) for ln in checklist.LINES]

# ---- blob: builds and lists
out = []
boffs, loffs = [], []
data = []
for key in builds:
    boffs.append(len(data))
    kind, spec, model, preset, flags, payload, ch = key
    if kind == 's':
        data += [0, model, spec, preset, flags, len(payload), 0, ch & M32] + list(payload)
    else:
        raw = payload
        pad = raw + b'\0' * (-len(raw) % 4)
        data += [1, model, spec, preset, flags, len(raw), zlib.crc32(raw) & M32, ch & M32] + \
            list(struct.unpack('<%dI' % (len(pad) // 4), pad))
boffs.append(len(data))
ldata = []
for rows in lists:
    loffs.append(len(ldata))
    for item, slot, eq in rows:
        ldata += [item, slot, 1 if eq else 0]
loffs.append(len(ldata))
words = [0x52474736, len(builds), len(lists), len(data), len(ldata)] + boffs + loffs + data + ldata
raw = struct.pack('<%dI' % len(words), *words)
z = zlib.compress(raw, 9)


def cstr(s):
    return '"' + (s or '').replace('\\', '\\\\').replace('"', '\\"').replace('\n', ' ') + '"'


inc = os.path.join(REPO, 'backend/src/CMP/gta6_garage_data.inc')
with open(inc, 'w') as f:
    w = f.write
    w('/* Generated by backend/tools/gen_garage.py from Save Garage (GPL-3.0, see GTA6-NOTICE.txt). Do not edit. */\n')
    w('#define G6G_BLOB_RAW_LEN %du\n#define G6G_BLOB_Z_LEN %du\n' % (len(raw), len(z)))
    w('static const unsigned char G6G_BLOB_Z[%d] = {\n' % len(z))
    for i in range(0, len(z), 24):
        w(','.join(str(c) for c in z[i:i + 24]) + ',\n')
    w('};\n')
    w('/* {hash, item, name, label, class, edition, tag, trunk, flags, src, b_plain, b_police, b_armed, c_plain, c_police,'
      ' police spec, compendium key, page, cap, tracker slot, compendium order} */\n')
    w('static const g6g_model_t G6G_MODELS[%d] = {\n' % len(models))
    for m in models:
        w('    {0x%08xu, 0x%08xu, %s, %s, %s, %s, %d, %d, 0x%xu, %d, %d, %d, %d, %d, %d, 0x%08xu, 0x%08xu, 0x%08xu, %d, 0x%08xu, %d},\n' % (
            m['hash'], m['item'], cstr(m['name']), cstr(m['label']), cstr(m['class']), cstr(m['edition']), m['tag'],
            m['trunk'], m['flags'], m['src'], m['b_plain'], m['b_police'], m['b_armed'], m['c_plain'], m['c_police'],
            m['pspec'], m['ckey'], m['cq'], m['ccap'], m['tracker_slot'], m['corder']))
    w('};\n')
    w('static const g6g_edition_t G6G_EDITIONS[%d] = {\n' % len(editions))
    for e in editions:
        w('    {0x%08xu, %s, %s, 0x%08xu, 0x%08xu, 0x%08xu, 0x%08xu, 0x%08xu, 0x%08xu, %d, %d, 0x%08xu, %d},\n' % (
            e['model'], cstr(e['name']), cstr(e['edition']), e['slot'], e['serial'], e['garage'], e['kit'], e['kit_slot'],
            e['registration'], e['trunk'], e['bits'], e['preset'], e['build']))
    w('};\n')
    w('static const g6g_variant_t G6G_VARIANTS[%d] = {\n' % len(variants))
    for v in variants:
        w('    {0x%08xu, 0x%08xu, %d, %d, %d, %d, %s},\n' % (v['key'], v['model'], v['build'], v['child'], v['exp'],
                                                         v['sig'], cstr(v['label'])))
    w('};\n')
    w('static const g6g_standout_t G6G_STANDOUTS[%d] = {\n' % len(standouts))
    for s in standouts:
        w('    {0x%08xu, 0x%08xu, %d, %d, %s},\n' % (s['model'], s['preset'], s['build'], s['called'], cstr(s['name'])))
    w('};\n')
    w('static const g6g_property_t G6G_PROPERTIES[%d] = {\n' % len(props))
    for p in props:
        cs = ', '.join('{0x%08xu, 0x%08xu, %d, 0x%08xu, %d}' % (c[0], c[1], c[2], c[3], c[4] if c[4] != M32 else -1)
                       for c in p['containers'])
        w('    {0x%08xu, %d, 0x%08xu, %d, {%s}, %d, %d, %d, %d, %s, %s},\n' % (
            p['id'], p['kind'], p['storage'], len(p['containers']), cs, p['state'], p['counted'], p['sold'], p['story'],
            cstr(p['label']), cstr(p['unown'])))
    w('};\n')
    ptw = sorted(gpl.PLATE_TEXT_WORDS)
    w('static const uint32_t G6G_PLATE_TEXT_WORDS[%d] = {\n' % len(ptw))
    for i in range(0, len(ptw), 8):
        w('    ' + ', '.join('0x%08xu' % x for x in ptw[i:i + 8]) + ',\n')
    w('};\n')
    w('static const struct { uint32_t qual; int weight; } G6G_LINES[%d] = {\n' % len(lines))
    for q, wt in lines:
        w('    {0x%08xu, %d},\n' % (q, wt))
    w('};\n')
    w('static const uint32_t G6G_POLICE_MARKERS[%d] = {%s};\n' % (
        len(gp.POLICE_MARKERS), ', '.join('0x%08xu' % x for x in gp.POLICE_MARKERS)))
    w('#define G6G_N_MODELS %d\n#define G6G_N_EDITIONS %d\n#define G6G_N_VARIANTS %d\n#define G6G_N_STANDOUTS %d\n'
      '#define G6G_N_PROPERTIES %d\n#define G6G_N_PLATE_TEXT_WORDS %d\n#define G6G_N_LINES %d\n' % (
          len(models), len(editions), len(variants), len(standouts), len(props), len(ptw), len(lines)))

# ---- the catalogue Flan Saves shows (garage.read()'s static half)
police = set(G.police_models())
cat = []
for mh, m in G.MODELS.items():
    if mh in G.HELD_BACK:
        continue
    d = G._donor(mh, False)
    cat.append({'model': '%08x' % mh, 'name': m['name'], 'label': G.model_label(mh), 'class': m['class'], 'tag': m['tag'],
                'trunk': m['trunk'], 'edition': m['edition'] or None, 'special': mh in G.SPECIAL_VEHICLES and d is not None,
                'noRecord': G._record_mode({'model': mh, 'edition': False, 'record': 'auto'}) == 'none',
                'policeLook': mh in police,
                'policeVariants': [{'id': '%08x' % x['key'], 'label': x['label'], 'experimental': bool(x.get('experimental'))}
                                   for x in gpv.of_model(mh) if G._police_build(mh, x['key']) is not None],
                'policeSpec': mh in G.POLICE_SPEC and d is not None, 'policeSpecTested': mh in G.POLICE_SPEC_PS5,
                'gameBuild': bool(d and d.get('source') == 'gamedata'),
                'donor': {'source': d['source'], 'words': d['words'], 'bytes': d['bytes']} if d else None,
                'editionCar': G.EDITIONS[mh]['edition'] if mh in G.EDITIONS else None,
                'callable': mh in G.CALLABLE and d is not None, 'callableExp': mh in G.CALLABLE_EXP and d is not None,
                'slotCar': mh in G.SLOT_CARS, 'armed': mh in garm.ARMED and mh in G.CALLABLE and d is not None,
                'crashWarn': mh in G.CRASH_WARN_MODELS, 'crashWarnSpec': mh in G.CRASH_WARN_POLICE_SPEC,
                'crashWarnCall': mh in G.CRASH_WARN_CALL})
catalog = {
    'generatedFrom': 'Save Garage engine (GPL-3.0)',
    'catalogue': cat,
    'policeLooks': G.police_looks(),
    'special': [{'model': '%08x' % mh, 'tested': mh in G.SPECIAL_PS5_TESTED} for mh in G.SPECIAL_VEHICLES
                if G._donor(mh, False) is not None],
    'editionCars': [{'model': '%08x' % mh, 'name': e['model'], 'label': G.model_label(mh), 'edition': e['edition'],
                     'garage': '%08x' % e['garage'], 'garageLabel': G.property_label(e['garage']),
                     'experimental': mh in G.EDITION_EXPERIMENTAL, 'garageOnly': mh in G.EDITION_GARAGE_ONLY}
                    for mh, e in G.EDITIONS.items()],
    'properties': [{'id': '%08x' % pid, 'kind': p['kind'], 'label': G.property_label(pid), 'name': p['name'],
                    'experimental': p['kind'] in G.EXPERIMENTAL_KINDS, 'counted': p['counted'], 'sold': p['sold'],
                    'storyGiven': p['storyGiven'],
                    'garages': [{'garage': 'garage_0%d' % G.GARAGES[c[3]], 'ambient': c[1] == G.S_AMBIENT}
                                for c in p['containers'] if c[3] in G.GARAGES]} for pid, p in G.PROPERTIES.items()],
    'standouts': [{'model': '%08x' % s['model'], 'preset': '%08x' % s['preset'], 'name': s['name'],
                   'called': bool(s['called']), 'kind': standout.kind(s['model'], s['preset'])}
                  for s in standouts if s['build'] >= 0],
    'trunkCatalog': {k: v for k, v in G.TRUNK_CATALOG.items()},
    'plates': {'length': G.PLATE_LEN, 'half': G.PLATE_HALF, 'gap': G.PLATE_GAP, 'chars': G.PLATE_CHARS,
               'donor': G.DONOR_PLATE},
    'upgrades': [{'id': k, 'label': G.UPGRADES[k]['label'], 'detail': G.UPGRADES[k]['detail']} for k in G.UPGRADE_ORDER],
    'crashWarnText': G.CRASH_WARN_TEXT, 'crashWarnCallText': G.CRASH_WARN_CALL_TEXT,
}
os.makedirs(os.path.join(HERE, 'out'), exist_ok=True)
with open(os.path.join(HERE, 'out', 'garage_catalog.json'), 'w') as f:
    json.dump(catalog, f, indent=1, sort_keys=False)
print('models %d, builds %d, lists %d, variants %d, standouts %d, properties %d, blob %d -> %d deflated' % (
    len(models), len(builds), len(lists), len(variants), len(standouts), len(props), len(raw), len(z)))

# ---- the same catalogue for the Flan Saves app (save-editor/src/garage_catalog.inc): models, edition cars, properties
def cstr(x):
    return '"' + (x or '').replace('\\', '\\\\').replace('"', '\\"') + '"'


app = os.path.join(REPO, 'save-editor', 'src', 'garage_catalog.inc')
classes = sorted({c['class'] or 'Other' for c in cat})
app_models = sorted(cat, key=lambda c: (classes.index(c['class'] or 'Other'), c['label'].lower(), c['model']))
with open(app, 'w') as f:
    f.write('// Generated by backend/tools/gen_garage.py from Save Garage (GPL-3.0, see backend/GTA6-NOTICE.txt). Do not edit.\n')
    f.write('// models {model, label, class, flags (1 needs experimental, 2 crash warning, 4 crash when called, 8 edition,\n')
    f.write('// 16 police look)}; editions {model, label, edition, garage label, experimental}; properties {id, label, kind,\n')
    f.write('// spots, experimental}\n')
    f.write('static const char *const kGarClasses[%d] = {%s};\n' % (len(classes), ', '.join(cstr(c) for c in classes)))
    f.write('static const GarModel kGarModels[%d] = {\n' % len(app_models))
    for c in app_models:
        flags = (1 if c['tag'] == 'garage_unseen' or c.get('gameBuild') or c.get('noRecord') else 0) | \
                (2 if c.get('crashWarn') else 0) | (4 if c.get('crashWarnCall') else 0) | \
                (8 if c['tag'] == 'edition' else 0) | (16 if c.get('policeLook') else 0)
        f.write('    {0x%su, %s, %d, %d},\n' % (c['model'], cstr(c['label']), classes.index(c['class'] or 'Other'), flags))
    f.write('};\n')
    eds = catalog['editionCars']
    f.write('static const GarEdition kGarEditions[%d] = {\n' % len(eds))
    for e in eds:
        f.write('    {0x%su, %s, %s, %s, %d},\n' % (e['model'], cstr(e['label']), cstr(e['edition']), cstr(e['garageLabel']),
                                               int(e['experimental'])))
    f.write('};\n')
    pr = catalog['properties']
    f.write('static const GarProperty kGarProperties[%d] = {\n' % len(pr))
    for p in pr:
        spots = sum(int(g['garage'][-1]) for g in p['garages'] if not g['ambient'])
        f.write('    {0x%su, %s, %s, %d, %d},\n' % (p['id'], cstr(p['label'] or p['name']), cstr(p['kind']), spots,
                                               int(p['experimental'])))
    f.write('};\n')
print('app catalogue: %d models, %d edition cars, %d properties -> %s' % (len(app_models), len(eds), len(pr),
                                                                       os.path.relpath(app)))
