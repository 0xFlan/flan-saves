#!/usr/bin/env python3
"""Dragon's Dogma 2 names for Flan Saves: vocations, weapon skills, augments and items.

    python3 tools/gen_dd2_names.py            -> src/CMP/dd2_names.inc

Sources (names only; IDs are the game's own):
  * items: tools/data/dd2_items.json, merged from xyzkljl1/MyDD2Mod itemID2NameContainingDLC.json (consumables,
    materials, valuables; English names from the game's text) and the HamboneGames DD2 equipment reference
    (weapons and armor by game ID).
  * weapon skills: the app.HumanCustomSkillID order from xyzkljl1/MyDD2Mod SkillDescription (internal names such as
    Job05_HorizontalSlash, with the Japanese names), matched by meaning to the English names on the Fextralife wiki's
    vocation skill lists. The base (rank 1) name is used; the game shows the advanced name once a skill is upgraded.
  * augments: the Fextralife augment table, five per vocation in vocation order (Warfarer two), numbered from 4 in that
    order (1 to 3 are placeholders, like the core skills' Dummy00-02). Checked against a save's own tables: the Arisen
    learned 4-6 and 24-25 (Fighter's and Warrior's first ones), the main pawn 14-17 (Mage's first four), two pawns
    4-8 and 9-13 (every Fighter and every Archer augment).
"""
import json
import os

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', 'src', 'CMP', 'dd2_names.inc')

JOBS = ['None', 'Fighter', 'Archer', 'Mage', 'Thief', 'Warrior', 'Sorcerer', 'Mystic Spearhand', 'Magick Archer',
        'Trickster', 'Warfarer']

# app.HumanCustomSkillID -> (vocation, English name)
SKILLS = {
    1: (1, 'Blink Strike'), 2: (1, 'Airward Slash'), 3: (1, 'Shield Bash'), 4: (1, 'Compass Slash'), 5: (1, 'Springboard'),
    6: (1, 'Shield Summons'), 7: (1, 'Gouging Skewer'), 8: (1, 'Hindsight Slash'), 9: (1, 'Impeccable Guard'),
    10: (1, 'Counter Slash'), 11: (1, 'Perfect Defense'), 12: (1, 'Riotous Fury'),
    13: (2, 'Barrage Shot'), 14: (2, 'Sweep Shot'), 15: (2, 'Dire Arrow'), 16: (2, 'Keen Sight'), 17: (2, 'Exploding Shot'),
    18: (2, 'Drenching Shot'), 19: (2, 'Tarring Shot'), 20: (2, 'Blighting Shot'), 21: (2, 'Torrent Shot'),
    22: (2, 'Whirling Arrow'), 23: (2, 'Heavenly Shot'),
    24: (3, 'Flagration'), 25: (3, 'Levin'), 26: (3, 'Frigor'), 27: (3, 'Spellhold'), 28: (3, 'Palladium'), 29: (3, 'Fire Boon'),
    30: (3, 'Ice Boon'), 31: (3, 'Lightning Boon'), 32: (3, 'Empyrean'), 33: (3, 'Halidom'), 34: (3, 'Celerity'),
    35: (3, 'Argent Tonic'), 36: (3, 'Solemnity'), 37: (3, 'Celestial Paean'),
    38: (4, 'Biting Wind'), 39: (4, 'Helm Splitter'), 40: (4, 'Ensnare'), 41: (4, 'Easy Kill'), 42: (4, 'Formless Feint'),
    43: (4, 'Gut and Run'), 44: (4, 'Enkindled Blades'), 45: (4, 'Smoke Screen'), 46: (4, 'Powder Charge'),
    47: (4, 'Concussive Step'), 48: (4, 'Shadow Cloak'), 49: (4, 'Pilfer'), 101: (4, 'Blades of the Pyre'),
    50: (5, 'Goring Lunge'), 51: (5, 'Rending Sweep'), 52: (5, 'Skyward Sunder'), 53: (5, 'Gale Slash'), 54: (5, 'Surging Strike'),
    55: (5, 'Tidal Fury'), 56: (5, 'Bellow'), 57: (5, 'Knoll Breaker'), 58: (5, 'Savage Lash'), 59: (5, 'Revivify'),
    60: (5, 'Ladder Launch'), 61: (5, 'Arc of Might'),
    62: (6, 'Salamander'), 63: (6, 'Hagol'), 64: (6, 'Thundermine'), 65: (6, 'Decanter'), 66: (6, 'Seism'),
    67: (6, 'Prescient Flare'), 68: (6, 'Meteoron'), 69: (6, 'Maelstrom'),
    70: (7, 'Humble Offringe'), 71: (7, 'Unto Skie'), 72: (7, "Thef's Hond"), 73: (7, "Dragoun's Stabbe"),
    74: (7, 'Mirour Vesture'), 75: (7, 'Seching Blade'), 76: (7, "Skiedragoun's Fangtooth"), 77: (7, 'Magike Sperepelote'),
    78: (7, 'Swift Charge'), 79: (7, 'Wild Furie'),
    80: (8, 'Flamefang Arrow'), 81: (8, 'Irradiant Orb'), 82: (8, 'Frostseeker Bolt'), 83: (8, 'Hailstone Bolt'),
    84: (8, 'Sparkchain Stake'), 85: (8, 'Ricochet Seeker'), 86: (8, 'Vimtaking Arrow'), 87: (8, 'Remedy Arrow'),
    88: (8, 'Bartizan'), 89: (8, 'Sedative Bolt'), 90: (8, 'Sagittate Downpour'), 91: (8, "Martyr's Bolt"),
    92: (9, 'Delusory Screen'), 93: (9, 'Fickle Floor'), 94: (9, 'Espial Incense'), 95: (9, 'Sweeping Shroud'),
    96: (9, 'Latching Effigy'), 97: (9, 'Aromatic Rally'), 98: (9, 'Scented Alarum'), 99: (9, "Dragon's Delusion"),
    100: (10, 'Rearmament'),
}

AUGMENTS = [
    (1, ['Mettle', 'Provocation', 'Thew', 'Dominion', 'Diligence']),
    (2, ['Ambuscade', 'Endurance', 'Radiance', 'Lethality', 'Avidity']),
    (3, ['Apotropaism', 'Beatitude', 'Intervention', 'Perpetuation', 'Exaltation']),
    (4, ['Subtlety', 'Gratification', 'Poise', 'Vigor', 'Verve']),
    (5, ['Vitality', 'Impact', 'Pertinacity', 'Dominance', 'Intrepidity']),
    (6, ['Asperity', 'Stasis', 'Constancy', 'Catalysis', 'Sagacity']),
    (7, ['Conveyance', 'Opulence', 'Polarity', 'Refulgence', 'Athleticism']),
    (8, ['Sustainment', 'Voracity', 'Prolificity', 'Ascendancy', 'Amelioration']),
    (9, ['Detection', 'Enlightenment', 'Fugacity', 'Obfuscation', 'Allure']),
    (10, ['Zeal', 'Dynamism']),
]


def c(s):
    s = s.replace('’', "'").replace('‘', "'").replace('“', '"').replace('”', '"').replace('–', '-')
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'


def main():
    items = json.load(open(os.path.join(HERE, 'data', 'dd2_items.json'), encoding='utf-8'))
    cats = {'Item': 0, 'Weapon': 1, 'Armor': 2}
    lines = ['/* Generated by tools/gen_dd2_names.py: do not edit. Dragon\'s Dogma 2 names by game ID. */',
             'static const char *const DD2_JOB_NAMES[] = {' + ', '.join(c(j) for j in JOBS) + '};',
             '#define DD2_JOB_COUNT %d' % (len(JOBS) - 1),
             '/* app.HumanCustomSkillID: id, vocation, name (the rank 1 name) */',
             'static const struct { int id, job; const char *name; } DD2_SKILLS[] = {']
    for sid in sorted(SKILLS):
        job, name = SKILLS[sid]
        lines.append('    {%d, %d, %s},' % (sid, job, c(name)))
    lines.append('};')
    lines.append('/* augments: id, vocation, name */')
    lines.append('static const struct { int id, job; const char *name; } DD2_AUGMENTS[] = {')
    aid = 4
    for job, names in AUGMENTS:
        for n in names:
            lines.append('    {%d, %d, %s},' % (aid, job, c(n)))
            aid += 1
    lines.append('};')
    lines.append('/* items by id (sorted): id, kind (0 item, 1 weapon, 2 armor), name */')
    lines.append('static const struct { int id, kind; const char *name; } DD2_ITEMS[] = {')
    for k in sorted(items, key=int):
        name, cat = items[k]
        lines.append('    {%s, %d, %s},' % (k, cats.get(cat, 0), c(name)))
    lines.append('};')
    open(OUT, 'w', encoding='utf-8').write('\n'.join(lines) + '\n')
    print('wrote %s: %d skills, %d augments, %d items' % (OUT, len(SKILLS), aid - 4, len(items)))


if __name__ == '__main__':
    main()
