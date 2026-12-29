#!/usr/bin/env python3
"""Build synthetic GTA VI JSAV fixtures with the SaveGarage 1.63.1 engine as reference.

Usage: python3 make_fixture.py <out_dir>
Writes SARC0000.jsav and SARC0001.jsav (same content). The C test wraps them into ASAV.
This is a host-only test tool; it is not part of the PS5 ELF.
"""
import calendar
import json
import pathlib
import struct
import sys

HERE = pathlib.Path(__file__).resolve().parent
ENGINE = HERE.parents[2] / 'savegarage' / 'src' / 'engine'
sys.path.insert(0, str(ENGINE))

import cheatdata  # noqa: E402
import challenges as C  # noqa: E402
import featurelib as fl  # noqa: E402
import money as M  # noqa: E402
import savedit  # noqa: E402
import world  # noqa: E402


def col(kind, vals):
    return {'$content': kind, '$data': list(vals)}


def code_section(h, payload):
    return json.dumps({fl.CODE: {fl.key(h): payload}}, separators=(',', ':')).encode()


def script_section(h, payload):
    return json.dumps({'$0x24d043f2': {fl.key(h): payload}}, separators=(',', ':')).encode()


def jsav_like(code, script):
    secs = list(code) + list(script)
    out = bytearray(b'JSAV' + struct.pack('<III', 3, len(code), len(script)) + bytes(20 * len(secs)) + bytes(8))
    out += b'{"CodeSaveBlocks":[\r\n'
    ents = []
    for i, (h, text) in enumerate(secs):
        if i:
            out += b'],\r\n"ScriptSaveBlocks":[\r\n' if i == len(code) else b',\r\n'
        ents.append((h, 1, 0, len(out), len(text)))
        out += text
    out += b']\r\n}'
    out += bytes(-len(out) % 16)
    for i, e in enumerate(ents):
        struct.pack_into('<5I', out, 16 + 20 * i, *e)
    return bytes(out)


def group(kind, b, q, o, v):
    return {M.K_ITEM if False else '$0x92f37a48': col('int_array', b),
            '$0x4d20ff5b': col('int_array', q),
            '$0x46be9d78': col('int_array', o),
            '$0x450ce2f0': col(kind, v)}


def stats_section():
    # Base table: 0..7 are the original rows; 8+ are SaveGarage featured stats for
    # the "Max all stats" plan (workouts, buffs, time played, lifetime earned,
    # meditations).  Qual table: 0 = none, 1 = animals, 2 = health, 3 = tasks.
    base_names = ['studied', 'totalprogressmade', 'challengescompleted', 'moneyownednowbank',
                  'moneyownednow', 'moneyownednowsavings', 'moneyownednowpocket', 'moneyownednowstash',
                  'numworkoutscompleted', 0x53f5b035, 'totalplayingtimems', 0xd5188146, 'totalmeditations']
    payload = {
        '$0x085ee24c': group(
            'int32_array',
            [0, 0, 0, 2, 8, 8, 8, 9, 9, 9, 12],
            [1, 1, 1, 0, 0, 0, 0, 2, 2, 2, 0],
            [0, 1, 2, 0, 0, 1, 2, 0, 1, 2, 1],
            [12, 4, 8, 5, 10, 3, 7, 300, 100, 200, 5000]),
        '$0x0d49085d': group(
            'float_array', [1, 10, 10, 10], [0, 0, 0, 0], [0, 0, 1, 2],
            [32.67, 1000000.0, 400000.0, 600000.0]),
        '$0x97232209': group(
            'int64_array',
            [3, 3, 6, 6, 4, 4, 5, 7, 11, 11, 11, 11, 11],
            [0] * 8 + [0, 0, 0, 3, 3],
            [1, 2, 1, 2, 1, 2, 1, 1, 0, 1, 2, 1, 2],
            [10000, 20000, 5000, 100, 15000, 20100, 0, 0, 1050, 500, 550, 200, 150]),
        '$0x50983a95': [fl.h(n) for n in base_names],
        '$0x592f1d24': [0, fl.h('animals'), fl.h('health'), fl.h('tasks')],
        '$0xe93457ea': [fl.h('story000'), M.joaat('charlucia'), M.joaat('charjason')],
    }
    return code_section(M.SEC_STAT, payload)


def world_sections():
    """World sections world.py reads: SimpleVariables clock, Persistence clock,
    ScriptInitialSpawn LastTimeOfDay, PlayerPed health, Look outfits armour."""
    clock = {'$0xc8893d05': 12, '$0xfb8c5018': 34, '$0xae65d6cb': 56,
             '$0xdbcb068b': 25, '$0xbb64a995': 11, '$0x9ebbbabf': 2026}
    epoch = calendar.timegm((2026, 12, 25, 12, 34, 56))
    simple = code_section(0x765fb4e3, dict(clock))
    persist = code_section(0x5399d3f4, dict(clock))
    spawn = script_section(0xec2a7ce9, {'$0x45a134ec': {'$0xdee94c27': {'$0x98775f68': epoch}}})
    ped = code_section(0xe528fe31, {'$0x0834e1d0': 100.0, '$0x4802abf7': 100.0})
    looks = code_section(0x9653b39d, {'$0x32fe6867': [
        {'$0x5e8a4ee1': [
            {'$0x45b925e3': 0.0, '$0x9f8e2fa0': 50.0},
            {'$0x45b925e3': 20.0, '$0x9f8e2fa0': 50.0},
        ]},
        {'$0x5e8a4ee1': [
            {'$0x45b925e3': 10.0, '$0x9f8e2fa0': 100.0},
        ]},
    ]})
    return [(0x765fb4e3, simple), (0x5399d3f4, persist), (0xec2a7ce9, spawn),
            (0xe528fe31, ped), (0x9653b39d, looks)]


def inventory(cash, bank, ammo, cigs, name):
    box, slot, _cap = M.CHECKING_BOXES[1]          # the 85,000 checking box
    rows = [
        (100, 0, M.joaat('sp_player'), M.joaat('slotid_none'), 1),
        (201, 0, M.MONEY_CAT, M.CASH_SLOT, cash),
        (101, 0, M.joaat('bank_checking'), M.joaat('slotid_banks'), 1),
        (102, 1, box, M.BOX_SLOT, 1),
        (200, 2, M.MONEY_CAT, slot, bank),
        (300, 0, M.joaat('ammo_pistol'), M.joaat('slotid_ammo'), ammo),
        (301, 0, M.joaat('consumable_pocket_cigarettes_001'), M.joaat('slotid_pocket'), cigs),
    ]
    n = len(rows)
    inv = {
        M.K_MAIN: {
            M.K_GUID: col('int64_array', [r[0] for r in rows]),
            M.K_PARENT: col('int_array', [r[1] for r in rows]),
            M.K_ITEM: col('int_array', [r[2] for r in rows]),
            M.K_SLOT: col('int_array', [r[3] for r in rows]),
            M.K_QTY: col('int64_array', [r[4] for r in rows]),
            M.K_FLAG: [False] * n,
        },
        M.K_ITEMS: col('int_array', [(k << 4) | 1 for k in range(n)]),
        M.K_PARENTS: col('int64_array', [100, 101, 102]),
    }
    return inv


def inventory_section():
    invs = [inventory(5000, 10000, 12, 20, 'lucia'), inventory(100, 20000, 5, 40, 'jason')]
    payload = {'$0x7a47cb05': {'$0xd3f59a5e': {'$0x789bdd41': invs}}}
    return json.dumps(payload, separators=(',', ':')).encode()


def challenges_section():
    recs = []
    for tr in sorted(C.CHEAT_IDS):
        recs.append({'$type': 1423554252,
                     fl.key('pSaveParam'): json.loads(C.EMPTY_PARAM),
                     fl.key('challengeId'): {'$data': '0x%08x' % tr},
                     fl.key('isComplete'): False})
    payload = {fl.key('savedChallengeSets'): [{
        '$type': 2748525082,
        fl.key('challengeSetId'): {'$data': '0x%08x' % C.CHEAT_SET},
        fl.key('savedChallenges'): recs,
    }]}
    return code_section(C.SEC, payload)


def unlock_section(sec_hash, ids):
    states = [0] * len(ids)
    payload = {
        C.K_UNLOCK_IDS: col('int_array', ids),
        C.K_UNLOCK_STATES: col('char_array', states),
        '$0x56585b94': 0,
    }
    return code_section(sec_hash, payload)


def ledger_section():
    chk = {
        M.K_ENTRY: 310, M.K_OWNER: 0xc0000002,
        '$0xf0e40798': {'$data': '0x00000000'}, '$0x37f7ebed': {'$data': '0x00000000'},
        '$0xd876c338': {'$data': '0x00000000'}, '$0xcfcdc72c': 0, '$0x706a1287': 0,
        M.K_DELTA: -156, M.K_BALANCE: 10000,
    }
    payload = {'$0x45a134ec': {M.LEDGER_PENDING: [], M.LEDGER_CHECKING: [chk], M.LEDGER_SAVINGS: []}}
    return script_section(M.SEC_LEDGER, payload)


def main():
    if len(sys.argv) != 2:
        print('usage: make_fixture.py <out_dir>', file=sys.stderr)
        return 2
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    ids = [c[1] for c in cheatdata.CHEATS]
    code = [
        (M.SEC_STAT, stats_section()),
        (M.SEC_INV, inventory_section()),
        (C.SEC, challenges_section()),
        (0x6df5d2cf, unlock_section(0x6df5d2cf, ids[:36])),
        (0x7f587594, unlock_section(0x7f587594, ids[36:] + [cheatdata.STORY_MARKER])),
    ] + world_sections()
    script = [(M.SEC_LEDGER, ledger_section())]
    jsav = jsav_like(code, script)
    # Sanity: the SaveGarage engine reads the fixture as written.
    assert len(C.read_cheats(jsav)['cheats']) == 62
    assert len(M.scan(jsav)['items']) >= 4
    wr = world.read(jsav)
    assert wr['clock']['hour'] == 12 and wr['health'] == 100.0
    assert wr['armour'] == 30.0 and wr['armourMax'] == 200.0
    ids = [f['id'] for f in savedit.featured(savedit.section(jsav, M.SEC_STAT))]
    assert 'challenges' in ids and 'workouts' in ids and 'time_played' in ids and 'earned_tasks' in ids
    for name in ('SARC0000.jsav', 'SARC0001.jsav'):
        (out / name).write_bytes(jsav)
        print(f'{out / name}: {len(jsav)} bytes')


if __name__ == '__main__':
    sys.exit(main())
