#!/usr/bin/env python3
"""Verify the C editor's stage outputs against the SaveGarage 1.63.1 engine (oracle).

Usage: python3 verify_fixture.py <out_dir>
Extracts the JSAV of <out_dir>/stage0.asav .. stage8.asav with /tmp/extract_jsav
and compares each stage with what SaveGarage's own engine produces.
"""
import json
import pathlib
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
ENGINE = HERE.parents[2] / 'savegarage' / 'src' / 'engine'
sys.path.insert(0, str(ENGINE))

import challenges as C  # noqa: E402
import featurelib as fl  # noqa: E402
import money as M  # noqa: E402
import savedit  # noqa: E402
import world as W  # noqa: E402


def extract(asav, jsav):
    subprocess.run(['/tmp/extract_jsav', str(asav), str(jsav)], check=True,
                   stdout=subprocess.DEVNULL)
    return jsav.read_bytes()


def secs(b):
    s = fl.Save(b)
    return {e[0]: t for e, t in zip(s.ents, s.secs)}


def check(cond, msg):
    if not cond:
        raise AssertionError(msg)


def show_diff(name, got, want, hashes):
    gs, ws = secs(got), secs(want)
    for h in hashes:
        if gs.get(h) == ws.get(h):
            continue
        g, w = gs.get(h, b''), ws.get(h, b'')
        print(f'  {name}: section {h:08x} differs (got {len(g)} bytes, want {len(w)} bytes)')
        for i, (a, c) in enumerate(zip(g, w)):
            if a != c:
                print('    first diff at', i)
                print('    got :', g[max(0, i - 50):i + 70])
                print('    want:', w[max(0, i - 50):i + 70])
                break
        else:
            print('    common prefix equal; one is longer')


def same_sections_except(a, b, except_hashes):
    sa, sb = secs(a), secs(b)
    check(set(sa) == set(sb), 'section set differs')
    bad = [h for h in sa if h not in except_hashes and sa[h] != sb[h]]
    check(not bad, f'unexpected section changes: {[hex(h) for h in bad]}')


def stat_value(b, base, owner, qual=''):
    return fl.Stats(secs(b)[fl.STATS]).value(base, qual, owner)


def inventory_json(b):
    t = secs(b)[M.SEC_INV]
    return json.loads(t)['$0x7a47cb05']['$0xd3f59a5e']['$0x789bdd41']


def ledger_entries(b, key):
    t = secs(b)[M.SEC_LEDGER]
    return json.loads(t)['$0x24d043f2']['$0x6296c122']['$0x45a134ec'][key]


def main():
    if len(sys.argv) != 2:
        print('usage: verify_fixture.py <out_dir>', file=sys.stderr)
        return 2
    out = pathlib.Path(sys.argv[1])
    st = [extract(out / f'stage{n}.asav', out / f'stage{n}.jsav') for n in range(11)]
    for n, b in enumerate(st):
        secs(b)  # every stage must parse as a JSAV with JSON sections

    # stage1: cheats, oracle = challenges.apply_cheats
    oracle, _ = C.apply_cheats(st[0], {'cheats': 'all', 'story_flag': True})
    if oracle != st[1]:
        show_diff('stage1', st[1], oracle, [C.SEC, 0x6df5d2cf, 0x7f587594])
    check(oracle == st[1], 'stage1 cheats != SaveGarage apply_cheats')
    same_sections_except(st[0], st[1], {C.SEC, 0x6df5d2cf, 0x7f587594})
    r = C.read_cheats(st[1])
    check(r['unlocked'] == 62 and r['storyFlag']['set'], 'stage1 cheats not all unlocked / story flag')
    check(all(c['unlocked'] and c['trackerDone'] for c in r['cheats']), 'stage1 cheat trackers not all done')
    print('PASS stage1 cheats (byte-identical to SaveGarage apply_cheats)')

    # stage2: stats, oracle = featurelib.Stats.set + apply
    s = fl.Save(st[1])
    stt = fl.Stats(s.text(fl.STATS))
    check(stt.set('studied', 'animals', 10, 'test', owner='charlucia'), 'oracle set failed')
    txt, _ = stt.apply()
    s.set_text(fl.STATS, txt)
    oracle = s.build()
    if oracle != st[2]:
        show_diff('stage2', st[2], oracle, [fl.STATS])
    check(oracle == st[2], 'stage2 stats != SaveGarage _apply_stats')
    same_sections_except(st[1], st[2], {fl.STATS})
    check(stat_value(st[2], 'studied', 'story000', 'animals') == 18, 'stage2 total stat is not 18')
    check(stat_value(st[2], 'studied', 'charlucia', 'animals') == 10, 'stage2 Lucia stat is not 10')
    check(stat_value(st[2], 'studied', 'charjason', 'animals') == 8, 'stage2 Jason stat changed')
    print('PASS stage2 stats (byte-identical to SaveGarage Stats.set/apply)')

    # stage3: ammo refill, oracle = savedit._apply_ammo on all carried ammo rows
    rows = savedit.ammo(secs(st[2])[M.SEC_INV])
    changes = [{'inv': a['inv'], 'idx': a['idx'], 'value': a['value'], 'newValue': a['full'] or 9999}
               for a in rows if a['value'] != (a['full'] or 9999)]
    oracle, _ = savedit._apply_section(st[2], M.SEC_INV, savedit._apply_ammo, changes, 'ammo')
    if oracle != st[3]:
        show_diff('stage3', st[3], oracle, [M.SEC_INV])
    check(oracle == st[3], 'stage3 ammo != SaveGarage _apply_ammo')
    same_sections_except(st[2], st[3], {M.SEC_INV})
    ammo2 = savedit.ammo(secs(st[3])[M.SEC_INV])
    check(all(a['value'] == (a['full'] or 9999) for a in ammo2), 'stage3 ammo is not full')
    print('PASS stage3 ammo (byte-identical to SaveGarage _apply_ammo)')

    # stage4: consumables (existing rows only). Compare parsed inventory with the expected 1-row change.
    inv3 = inventory_json(st[3])
    inv4 = inventory_json(st[4])
    expected = json.loads(json.dumps(inv3))
    main0 = expected[0][M.K_MAIN]
    items = main0[M.K_ITEM]['$data']
    slots = main0[M.K_SLOT]['$data']
    qty = main0[M.K_QTY]['$data']
    cig = M.joaat('consumable_pocket_cigarettes_001')
    pocket = M.joaat('slotid_pocket')
    found = 0
    for i, (it, sl) in enumerate(zip(items, slots)):
        if it == cig and sl == pocket and qty[i] < 40:
            qty[i] = 40
            found += 1
    check(found == 1, f'expected one cigarettes row to raise, got {found}')
    check(inv4 == expected, 'stage4 consumables inventory JSON is not the expected change')
    same_sections_except(st[3], st[4], {M.SEC_INV})
    print('PASS stage4 consumables (existing rows only; inventory JSON matches expected)')

    # stage5: cash edit, oracle = money.patch
    oracle, _ = M.patch(st[4], [{'inv': 0, 'idx': 1, 'value': 5000, 'newValue': 12345}])
    if oracle != st[5]:
        show_diff('stage5', st[5], oracle, [M.SEC_INV, M.SEC_STAT, M.SEC_LEDGER])
    check(oracle == st[5], 'stage5 cash != SaveGarage money.patch')
    scan5 = M.scan(st[5])
    check(next(x for x in scan5['items'] if x['inv'] == 0 and x['kind'] == 'cash')['value'] == 12345,
          'stage5 cash item is not 12345')
    check(stat_value(st[5], 'moneyownednowpocket', 'charlucia') == 12345, 'stage5 cash stat wrong')
    check(stat_value(st[5], 'moneyownednow', 'charlucia') == 22345, 'stage5 combined stat wrong')
    check(stat_value(st[5], 'moneyownednowpocket', 'charjason') == 100, 'stage5 Jason cash stat changed')
    print('PASS stage5 cash (byte-identical to SaveGarage money.patch)')

    # stage6: bank edit, oracle = money.patch
    oracle, _ = M.patch(st[5], [{'inv': 0, 'idx': 4, 'value': 10000, 'newValue': 60000}])
    if oracle != st[6]:
        show_diff('stage6', st[6], oracle, [M.SEC_INV, M.SEC_STAT, M.SEC_LEDGER])
    check(oracle == st[6], 'stage6 bank != SaveGarage money.patch')
    scan6 = M.scan(st[6])
    check(next(x for x in scan6['items'] if x['inv'] == 0 and x['kind'] == 'bank')['value'] == 60000,
          'stage6 bank item is not 60000')
    check(stat_value(st[6], 'moneyownednowbank', 'charlucia') == 60000, 'stage6 bank stat wrong')
    check(stat_value(st[6], 'moneyownednow', 'charlucia') == 72345, 'stage6 combined stat wrong')
    ent = ledger_entries(st[6], M.LEDGER_CHECKING)[-1]
    check(ent[M.K_BALANCE] == 60000 and ent[M.K_DELTA] == -156 + 50000, 'stage6 checking ledger wrong')
    print('PASS stage6 bank (byte-identical to SaveGarage money.patch incl. stats mirrors + ledger)')

    # stage7: clamp to existing capacity, oracle = money.patch (both clamp to 85,000)
    oracle, _ = M.patch(st[6], [{'inv': 0, 'idx': 4, 'value': 60000, 'newValue': 90000}])
    if oracle != st[7]:
        show_diff('stage7', st[7], oracle, [M.SEC_INV, M.SEC_STAT, M.SEC_LEDGER])
    check(oracle == st[7], 'stage7 clamp != SaveGarage money.patch')
    scan7 = M.scan(st[7])
    check(next(x for x in scan7['items'] if x['inv'] == 0 and x['kind'] == 'bank')['value'] == 85000,
          'stage7 bank item is not clamped to 85000')
    check(stat_value(st[7], 'moneyownednowbank', 'charlucia') == 85000, 'stage7 bank stat wrong')
    check(stat_value(st[7], 'moneyownednow', 'charlucia') == 97345, 'stage7 combined stat wrong')
    print('PASS stage7 bank clamp (byte-identical to SaveGarage money.patch)')

    # stage8: restore of the pre-cheat snapshot must be byte-identical to the original JSAV
    check(st[8] == st[0], 'stage8 restore is not byte-identical to the original JSAV')
    print('PASS stage8 restore (byte-identical to original)')

    # stage9: world edits (time of day, health, armour), oracle = world.apply
    world_sections = {0x765fb4e3, 0x5399d3f4, 0xec2a7ce9, 0xe528fe31, 0x9653b39d}
    oracle, _ = W.apply(st[8], {'time': {'hour': 21, 'minute': 30}, 'health': 250, 'armour': 'full'})
    if oracle != st[9]:
        show_diff('stage9', st[9], oracle, sorted(world_sections))
    check(oracle == st[9], 'stage9 world != SaveGarage world.apply')
    same_sections_except(st[8], st[9], world_sections)
    wr = W.read(st[9])
    check(wr['clock']['hour'] == 21 and wr['clock']['minute'] == 30 and wr['clock']['second'] == 0,
          'stage9 clock wrong: %r' % (wr['clock'],))
    check(wr['health'] == 250.0 and wr['armour'] == 200.0 and wr['armourMax'] == 200.0,
          'stage9 health/armour wrong: %r' % (wr,))
    print('PASS stage9 world (byte-identical to SaveGarage world.apply)')

    # stage10: Max all stats, oracle = SaveGarage's featured plans applied with _apply_stats
    feat = savedit.featured(savedit.section(st[9], M.SEC_STAT))
    changes = []
    for f in feat:
        if f['category'] == 'progress' or f['max'] is None:
            continue
        entries = f['entries']
        for e in entries:
            if e['type'] == 'bool' or (e['owner'] == 0 and any(x['owner'] != 0 for x in entries)):
                continue
            if not isinstance(e['value'], (int, float)):
                continue
            if e['value'] < f['max']:
                changes.append({'group': e['group'], 'row': e['row'], 'base': e['base'], 'qual': e['qual'],
                                'owner': e['owner'], 'value': e['value'], 'newValue': f['max'], 'label': f['label']})
    check(len(changes) == 9, 'stage10 expected 9 raised values, got %d: %r' % (len(changes), [c['label'] for c in changes]))
    oracle, _ = savedit._apply_section(st[9], M.SEC_STAT, savedit._apply_stats, changes, 'stats')
    if oracle != st[10]:
        show_diff('stage10', st[10], oracle, [M.SEC_STAT])
    check(oracle == st[10], 'stage10 max_stats != SaveGarage _apply_stats plan')
    same_sections_except(st[9], st[10], {M.SEC_STAT})
    check(stat_value(st[10], 'challengescompleted', 'story000') == 80, 'stage10 challengescompleted not 80')
    check(stat_value(st[10], 'numworkoutscompleted', 'charlucia') == 9999 and
          stat_value(st[10], 'numworkoutscompleted', 'story000') == 19998, 'stage10 workouts wrong')
    check(stat_value(st[10], 'totalplayingtimems', 'charlucia') == 2145600000.0 and
          stat_value(st[10], 'totalplayingtimems', 'story000') == 4291200000.0, 'stage10 time played wrong')
    check(stat_value(st[10], 'totalmeditations', 'charlucia') == 5000, 'stage10 above-limit value changed')
    check(stat_value(st[10], '0xd5188146', 'charlucia', 'tasks') == 99999999 and
          stat_value(st[10], '0xd5188146', 'charjason', 'tasks') == 99999999 and
          stat_value(st[10], '0xd5188146', 'charlucia') == 100000299 and
          stat_value(st[10], '0xd5188146', 'charjason') == 100000399 and
          stat_value(st[10], '0xd5188146', 'story000') == 200000698, 'stage10 lifetime earned totals wrong')
    print('PASS stage10 max_stats (byte-identical to SaveGarage featured plan via _apply_stats)')

    print('ALL STAGES VERIFIED AGAINST SAVEGARAGE 1.63.1 ENGINE')
    return 0


if __name__ == '__main__':
    sys.exit(main())
