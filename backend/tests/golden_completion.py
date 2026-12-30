#!/usr/bin/env python3
"""Golden tests for the Completion parts: Flan Saves' C engine (g6tool japply, {"completion": {...}}) vs Save Garage's
savedit.apply, byte for byte (or both refusing with the same code). Parts not ported yet must be refused
(not_offered) by the C engine; they are listed, not failed.

  python3 -I golden_completion.py G6TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...]

Port of Save Garage (GPL-3.0 with its NOTICE terms; see GTA6-NOTICE.txt). Saves are personal data: keep them out of
the repository.
"""
import json
import os
import subprocess
import sys
import tempfile

tool, engine, saves = sys.argv[1], sys.argv[2], sys.argv[3:]
sys.path.insert(0, engine)
import featurelib as fl  # noqa: E402
import money  # noqa: E402
import savedit  # noqa: E402

work = tempfile.mkdtemp(prefix='g6cmp-')


def code_of(e):
    return str(e).split(':')[0].strip()


def sg_apply(b, edits):
    try:
        return savedit.apply(b, edits)[0], None
    except (money.SaveError, fl.FeatureError) as e:
        return None, str(e)


def c_apply(b, edits):
    src, dst, ed = (os.path.join(work, x) for x in ('in.jsav', 'out.jsav', 'e.json'))
    open(src, 'wb').write(b)
    json.dump(edits, open(ed, 'w'))
    if os.path.exists(dst):
        os.remove(dst)
    r = subprocess.run([tool, 'japply', src, ed, dst], capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr.strip().replace('error: ', '')
    return open(dst, 'rb').read(), None


CASES = [
    {'compendium': {'groups': ['animals']}}, {'compendium': {'groups': ['weapons']}},
    {'compendium': {'groups': ['animals', 'weapons'], 'flag': 3}},
    {'compendium': {'groups': ['vehicles'], 'unverified_ok': True}}, {'compendium': {'groups': ['vehicles']}},
    {'compendium': {'groups': 'animals'}},
    {'discovery': {'categories': 'all'}}, {'discovery': {'categories': 'all', 'mode': 'bits'}},
    {'discovery': {'categories': 'all', 'include_not_started': False}},
    {'challenges': {'categories': 'all'}}, {'challenges': {'categories': ['combat']}},
    {'cheats': {'cheats': 'all'}}, {'cheats': {'cheats': 'all', 'story_flag': True}},
    {'awards': {'awards': 'all'}},
    {'gyms': {'gyms': 'all'}},
    {'activities': {'spots': 'all', 'character': 'lucia'}}, {'activities': {'spots': 'all', 'character': 'jason'}},
    {'robberies': {}}, {'robberies': {'lines': 'all'}}, {'robberies': {'lines': ['bankjobs', 'vaults']}},
    {'robberies': {'lines': 'all', 'stickups': 'convenience_liquor', 'vaults': 'known'}},
    {'fencing': {'lines': 'all', 'character': 'lucia'}},
    {'hoops': {'hoops': 'all'}}, {'hoops': {'hoops': 'all', 'scored': False}},
    {'hoops': {'hoops': 'all', 'county_counters': 'skip', 'map': 'skip'}},
    {'vehicles': {'count': 'min'}}, {'vehicles': {'count': 'all'}}, {'vehicles': {'count': 'all', 'held': True, 'flag': 3}},
    {'tasks': {'counter_only': True}},
    {'compendium': {'groups': ['animals']}, 'gyms': {'gyms': 'all'}, 'hoops': {'hoops': 'all'}, 'cheats': {'cheats': 'all'}},
    {'activities2': {'lines': 'all', 'level': 'counter'}}, {'activities2': {'lines': 'all', 'level': 'counter', 'unverified_ok': True}},
    {'activities2': {'lines': 'all', 'unverified_ok': True}}, {'activities2': {'lines': 'all'}},
    {'activities2': {'lines': ['videogames', 'races', 'shootingranges', 'drones']}},
    {'activities2': {'lines': ['races'], 'level': 'counter'}}, {'activities2': {'lines': ['racechallenges', 'pool', 'minigolf'], 'unverified_ok': True}},
    {'activities2': {'lines': ['racechallenges', 'pool', 'minigolf']}},
    {'activities2': {'lines': ['bret'], 'unverified_ok': True}}, {'activities2': {'lines': ['bret']}},
    {'activities2': {'lines': ['vc'], 'unverified_ok': True}}, {'activities2': {'lines': ['vc']}},
    {'activities2': {'lines': ['races', 'vc'], 'unverified_ok': True, 'level': {'races': 'counter'}}},
    {'activities2': {'lines': ['shootingranges'], 'courses': ['griffin3pointrange/beginner', 'rodgersalienrange/master']}},
    {'activities2': {'lines': ['shootingranges'], 'courses': ['nope']}},
    {'activities2': {'lines': ['shootingranges'], 'medals': {'griffinhookrange/advanced': 'gold'}}},
    {'activities2': {'lines': ['shootingranges'], 'medals': {'griffinhookrange/advanced': 'silver'}}},
    {'activities2': {'lines': ['shootingranges'], 'medals': {'griffinhookrange/advanced': 'silver'}, 'experimental': True}},
    {'activities2': {'lines': ['shootingranges'], 'medals': {'griffinhookrange/advanced': 'none', 'griffinlooprange/beginner': 'bronze'}, 'experimental': True}},
    {'activities2': {'extras': ['unlocks']}}, {'activities2': {'extras': ['x']}}, {'activities2': {'lines': ['nope']}},
    {'activities2': {'lines': 'all', 'level': 'x'}}, {'activities2': {'lines': ['races'], 'level': {'races': 'counter'}}},
    {'gangs': {'counter_only': True}}, {'gangs': {}}, {'gangs': {'x': 1}}, {'gangs': {'clear_found': 'all'}},
    {'gangs': {'clear_found': 'all', 'experimental': True}}, {'gangs': {'clear_found': 'all', 'experimental': True, 'counter_only': True}},
    {'gangs': {'clear_found': ['96c8a5c5', '0xD07A0139'], 'experimental': True}}, {'gangs': {'clear_found': ['2e7a0f25'], 'experimental': True}},
    {'gangs': {'clear_found': ['d07a0139', 'zzz'], 'experimental': True}}, {'gangs': {'clear_found': 'x', 'experimental': True}},
    {'gangs': {'clear_found': [], 'experimental': True}}, {'gangs': {'clear_found': ['d07a0139'], 'experimental': True, 'counter_only': True}},
    {'collectibles': {'categories': 'all', 'card_items': 'skip', 'watch_items': 'skip'}}, {'collectibles': {'categories': 'all'}},
    {'collectibles': {'categories': 'all', 'card_items': 'skip'}}, {'collectibles': {'categories': ['magazines']}},
    {'collectibles': {'categories': ['cards'], 'card_items': 'skip'}}, {'collectibles': {'categories': ['cards']}},
    {'collectibles': {'categories': ['cards'], 'card_items': 'give', 'card_character': 'lucia'}},
    {'collectibles': {'categories': ['watches'], 'watch_items': 'skip'}}, {'collectibles': {'categories': ['watches']}},
    {'collectibles': {'categories': ['magazines', 'cards'], 'card_items': 'skip', 'magazines': ['cars', 'bddb04f2'], 'cards': ['00f01fa2', '0x02d39699']}},
    {'collectibles': {'categories': ['magazines'], 'magazines': ['nope']}}, {'collectibles': {'categories': ['nope']}},
    {'collectibles': {'categories': 'magazines'}}, {'collectibles': {'categories': ['bookswaps']}},
    {'collectibles': {'categories': ['bookswaps'], 'experimental': ['bookswaps']}},
    {'collectibles': {'categories': ['styles'], 'experimental': ['styles'], 'watch_items': 'skip'}},
    {'collectibles': {'categories': ['magazinestyles'], 'experimental': ['magazinestyles']}},
    {'collectibles': {'categories': ['flamingos'], 'experimental': ['flamingos']}},
    {'collectibles': {'categories': ['scantargets'], 'experimental': ['scantargets']}},
    {'collectibles': {'categories': ['underwater'], 'experimental': ['scantargets']}},
    {'collectibles': {'categories': ['unidentified'], 'experimental': ['unidentified']}},
    {'collectibles': {'categories': ['kenton'], 'experimental': ['kenton']}}, {'collectibles': {'categories': ['extras'], 'experimental': ['extras']}},
    {'collectibles': {'categories': ['everything'], 'experimental': ['everything'], 'card_items': 'skip', 'watch_items': 'skip'}},
    {'collectibles': {'categories': ['playlists'], 'experimental': ['playlists']}},
    {'collectibles': {'categories': ['flamingoplaylists'], 'experimental': ['flamingoplaylists']}},
    {'collectibles': {'categories': [], 'repair': ['wyman_shells'], 'experimental': ['wymanshells']}},
    {'collectibles': {'categories': [], 'repair': ['wyman_shells']}}, {'collectibles': {'categories': [], 'repair': ['nope']}},
    {'collectibles': {'categories': [], 'repair': ['hideout_watches'], 'experimental': ['hideoutwatches']}},
    {'collectibles': {'categories': [], 'repair': ['kenton_back'], 'experimental': ['kentonback']}},
    {'collectibles': {'categories': ['kenton'], 'repair': ['kenton_back'], 'experimental': ['kenton', 'kentonback']}},
    {'collectibles': {'categories': [], 'repair': ['magazine_styles_back'], 'experimental': ['magstylesback'], 'magstyle_groups': 'all'}},
    {'collectibles': {'categories': [], 'repair': ['magazine_styles_unlock'], 'experimental': ['magstyleunlock']}},
    {'collectibles': {'categories': [], 'repair': ['cards_back'], 'experimental': ['cardsback'], 'card_sets': 'all'}},
    {'collectibles': {'categories': [], 'repair': ['card_items'], 'card_character': 'jason'}},
    {'collectibles': {'categories': ['magazines', 'cards'], 'card_items': 'skip', 'experimental': 'x'}},
        {'collectibles': {'categories': 'all', 'card_items': 'skip'}}, {'shopIntros': {'experimental': True, 'mark': 'all'}},
    {'shopIntros': {'mark': 'all'}}, {'shopIntros': {'experimental': True, 'mark': 'some'}}, {'shopIntros': {'x': 1}},
    {'encounters': {'experimental': True, 'families': ['3a4319f1']}}, {'encounters': {'experimental': True, 'families': ['8cb946ac', '3a4319f1']}},
    {'encounters': {'families': ['3a4319f1']}}, {'encounters': {'experimental': True, 'families': ['deadbeef']}},
    {'encounters': {'experimental': True, 'families': []}}, {'encounters': {'experimental': True, 'families': 'all'}},
    {'heistPrep': {'intel': True}}, {'heistPrep': {'towers': 2}}, {'heistPrep': {'towers': 3}}, {'heistPrep': {'towers': 3, 'intel': True}},
    {'heistPrep': {'towers': 1}}, {'heistPrep': {'towers': 4}}, {'heistPrep': {'towers': True}}, {'heistPrep': {'intel': 1}},
    {'restock': {'experimental': True, 'all': True}}, {'restock': {'all': True}}, {'restock': {'experimental': True}},
    {'restock': {'experimental': True, 'all': 1}}, {'restock': {'experimental': True, 'all': True, 'x': 1}}, {'restock': True},
    {'restock': {'experimental': 'yes', 'all': True}}, {'restock': {}},
    {'rangeRewards': {'experimental': True, 'give': 'all'}}, {'rangeRewards': {'give': 'all'}}, {'rangeRewards': {'give': 'x'}},
    {'rangeRewards': {}}, {'rangeRewards': {'experimental': True}}, {'rangeRewards': {'experimental': True, 'give': None}},
    {'rangeRewards': {'experimental': True, 'give': 'all', 'x': 1}}, {'rangeRewards': True}, {'rangeRewards': {'give': 1}},
    {'rangeRewards': {'experimental': 1, 'give': 'all'}},
    {'activities2': {'lines': ['shootingranges'], 'unverified_ok': True}, 'rangeRewards': {'experimental': True, 'give': 'all'}},
    {'activities2': {'lines': ['shootingranges'], 'unverified_ok': True}, 'rangeRewards': {'give': 'all'}},
    {'restock': {'experimental': True, 'all': True}, 'encounters': {'experimental': True, 'families': ['3a4319f1']}},
    {'styleScans': {'experimental': True, 'sets': ['hairjason']}},
    {'styleScans': {'experimental': True, 'sets': ['beards']}},
    {'styleScans': {'experimental': True, 'sets': ['hairlucia']}},
    {'styleScans': {'experimental': True, 'sets': ['makeup']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo001']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo002']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo003']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo004']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo005']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo006']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo007']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo008']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo009']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo010']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo011']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo012']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo013']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo014']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo015']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo016']}},
    {'styleScans': {'experimental': True, 'sets': ['tattoo017']}},
    {'styleScans': {'experimental': True, 'sets': ['playlist_sniper']}},
    {'styleScans': {'experimental': True, 'sets': ['playlist_vault']}},
    {'styleScans': {'experimental': True, 'sets': ['hairjason', 'beards', 'hairlucia', 'makeup', 'tattoo001', 'tattoo002', 'tattoo003', 'tattoo004', 'tattoo005', 'tattoo006', 'tattoo007', 'tattoo008', 'tattoo009', 'tattoo010', 'tattoo011', 'tattoo012', 'tattoo013', 'tattoo014', 'tattoo015', 'tattoo016', 'tattoo017', 'playlist_sniper', 'playlist_vault']}},
    {'styleScans': {'experimental': True, 'sets': ['playlist_vault', 'playlist_sniper']}},
    {'styleScans': {'experimental': True, 'sets': ['hairjason', 'hairjason', 'tattoo009']}},
    {'styleScans': {'sets': ['beards']}}, {'styleScans': {'experimental': True, 'sets': []}},
    {'styleScans': {'experimental': True, 'sets': ['nope']}}, {'styleScans': {'experimental': True, 'sets': 'all'}},
    {'styleScans': {'experimental': True, 'sets': ['makeup'], 'x': 1}}, {'styleScans': {'experimental': True, 'sets': [7]}},
    {'styleScans': {'experimental': True, 'sets': ['beards']}, 'collectibles': {'categories': ['magazinestyles'], 'experimental': ['magazinestyles']}},
    {'raceTrials': {'experimental': True, 'trials': {'gellhornracewayambienttimetrial': {'medal': 'gold'}}}},
    {'raceTrials': {'experimental': True, 'trials': {'gellhornracewayambienttimetrial': {'time': 190000}}}},
    {'raceTrials': {'experimental': True, 'trials': {'gellhornracewayambienttimetrial': {'time': 190000, 'medal': 'gold'}}}},
    {'raceTrials': {'experimental': True, 'trials': {'gellhornracewayambienttimetrial': {'time': 201000, 'medal': 'silver'}}}},
    {'raceTrials': {'experimental': True, 'trials': {'5f1c728d': {'medal': 'bronze'}}}},
    {'raceTrials': {'experimental': True, 'trials': {'5f1c728d': {'medal': 'gold', 'time': 18000}, 'gellhornracewayambienttimetrial': {'medal': 'gold'}, 'hamletbackyardbmx': {'score': 3500, 'medal': 'gold'}}}},
    {'raceTrials': {'experimental': True, 'trials': {'hamletbackyardbmx': {'score': 99999}}}},
    {'raceTrials': {'experimental': True, 'trials': {'hamletbackyardbmx': {'score': 0}}}},
    {'raceTrials': {'experimental': True, 'trials': {'hamletbackyardbmx': {'time': 3000}}}},
    {'raceTrials': {'experimental': True, 'trials': {'mudclubswamprun': {'medal': 'gold'}}}},
    {'raceTrials': {'experimental': True, 'trials': {'mudclubswamprun': {'time': 30000}}}},
    {'raceTrials': {'experimental': True, 'trials': {'mountkalagadownhillmtb': {'medal': 'gold'}}}},
    {'raceTrials': {'experimental': True, 'trials': {'mountkalagadownhillmtb': {'time': 60000}}}},
    {'raceTrials': {'experimental': True, 'trials': {'mudclubairtime': {'medal': 'gold'}}}},
    {'raceTrials': {'experimental': True, 'trials': {'gellhornracewayambienttimetrial': {'time': 999}}}},
    {'raceTrials': {'experimental': True, 'trials': {'gellhornracewayambienttimetrial': {'time': 3600000}}}},
    {'raceTrials': {'experimental': True, 'trials': {'gellhornracewayambienttimetrial': {'time': 190000.0}}}},
    {'raceTrials': {'experimental': True, 'trials': {'gellhornracewayambienttimetrial': {'time': True}}}},
    {'raceTrials': {'experimental': True, 'trials': {'gellhornracewayambienttimetrial': {'medal': 'platinum'}}}},
    {'raceTrials': {'experimental': True, 'trials': {'gellhornracewayambienttimetrial': {}}}},
    {'raceTrials': {'experimental': True, 'trials': {'gellhornracewayambienttimetrial': {'medal': 'gold', 'x': 1}}}},
    {'raceTrials': {'experimental': True, 'trials': {'nope': {'medal': 'gold'}}}},
    {'raceTrials': {'experimental': True, 'trials': {'83bc934e': {'medal': 'gold'}}}},
    {'raceTrials': {'trials': {'gellhornracewayambienttimetrial': {'medal': 'gold'}}}},
    {'raceTrials': {'experimental': True}},
    {'raceTrials': {'experimental': True, 'trials': {}}},
    {'raceTrials': {'experimental': True, 'recount': True}},
    {'raceTrials': {'recount': True}},
    {'raceTrials': {'experimental': True, 'recount': False}},
    {'raceTrials': {'experimental': True, 'recount': True, 'trials': {'gellhornracewayambienttimetrial': {'medal': 'gold'}}}},
    {'raceTrials': {'experimental': True, 'recount': True, 'trials': {'5f1c728d': {'medal': 'silver'}}}},
    {'raceTrials': {'experimental': True, 'trials': ['gellhornracewayambienttimetrial']}},
    {'raceTrials': {'experimental': True, 'trials': {'gellhornracewayambienttimetrial': {'medal': 'gold'}}, 'x': 1}},
    {'raceTrials': {'experimental': True, 'trials': {'5f1c728d': {'medal': 'gold'}}}, 'activities2': {'lines': ['racechallenges'], 'unverified_ok': True}},
    {'trackRaces': {'experimental': True, 'tracks': ['mudclub']}},
    {'trackRaces': {'experimental': True, 'tracks': ['gellhornboone']}},
    {'trackRaces': {'experimental': True, 'tracks': ['gellhornmore']}},
    {'trackRaces': {'experimental': True, 'tracks': ['longloopccw']}},
    {'trackRaces': {'experimental': True, 'tracks': ['gellhornsuper']}},
    {'trackRaces': {'experimental': True, 'tracks': ['ambrosia']}},
    {'trackRaces': {'experimental': True, 'tracks': ['animalcrackers']}},
    {'trackRaces': {'experimental': True, 'tracks': ['ambrosia', 'animalcrackers']}},
    {'trackRaces': {'experimental': True, 'tracks': ['animalcrackers', 'ambrosia', 'ambrosia']}},
    {'trackRaces': {'tracks': ['ambrosia']}},
    {'trackRaces': {'experimental': True}},
    {'trackRaces': {'experimental': True, 'tracks': []}},
    {'trackRaces': {'experimental': True, 'tracks': 'ambrosia'}},
    {'trackRaces': {'experimental': True, 'tracks': ['nope']}},
    {'trackRaces': {'experimental': True, 'tracks': [3]}},
    {'trackRaces': {'experimental': True, 'tracks': ['ambrosia'], 'x': 1}},
    {'trackRaces': {'experimental': True, 'times': {'longloopccw': 60000}}},
    {'trackRaces': {'experimental': True, 'times': {'gellhornsuper': 90000}}},
    {'trackRaces': {'experimental': True, 'times': {'ambrosia': 60000}}},
    {'trackRaces': {'experimental': True, 'times': {'longloopccw': 999}}},
    {'trackRaces': {'experimental': True, 'times': {'longloopccw': 60000.0}}},
    {'trackRaces': {'experimental': True, 'times': []}},
    {'trackRaces': {'experimental': True, 'tracks': ['ambrosia'], 'times': {}}},
    {'trackRaces': {'experimental': True, 'tracks': ['animalcrackers']}, 'activities2': {'lines': ['races'], 'unverified_ok': True}},
]

total = failed = gaps = 0
for path in saves:
    b = open(path, 'rb').read()
    for comp in CASES:
        edits = {'completion': comp}
        total += 1
        ref, rerr = sg_apply(b, edits)
        got, cerr = c_apply(b, edits)
        if cerr and cerr.startswith('not_offered') and 'not ported yet' in cerr:
            gaps += 1
            print('GAP  %s %s: %s' % (os.path.basename(path), json.dumps(comp)[:90], cerr), flush=True)
            continue
        if ref is None:
            ok = cerr is not None and code_of(cerr) == code_of(rerr)
        else:
            ok = got == ref
        failed += not ok
        print('%s %s %s: SG %s / C %s' % ('ok  ' if ok else 'FAIL', os.path.basename(path), json.dumps(comp)[:90],
                                          rerr or ('changed' if ref != b else 'same'),
                                          cerr or ('same bytes' if got == ref else 'differs')), flush=True)
print('%d/%d passed, %d not ported yet' % (total - failed - gaps, total - gaps, gaps))
sys.exit(1 if failed else 0)
