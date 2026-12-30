#!/usr/bin/env python3
"""Game names and regions for Flan Saves: every PS4 and PS5 Title ID with its game's name, its store region and its
concept (one concept = one game, the same for each region's copy).
    python3 -I make_titles.py PS5_Titles.tsv PS4_Titles.tsv OUT_PAK
The two .tsv files are andshrew/PlayStation-Titles (https://github.com/andshrew/PlayStation-Titles, MIT licence), read
from the PlayStation Store: titleId, conceptId, name, contentId, region, publisherId. The pack ships in
save-editor/packs/titles.pak; build.sh puts it next to the app (/data/homebrew/PPSA99801/titles.pak), where both the
save service and the app read it.
A name is the store's, without the trademark signs. The region is the first letter of the content ID: U the Americas,
E Europe (with the UK, Australia, New Zealand, the Middle East and India), J Japan, H Asia (with Korea), I internal;
REGION_FIX's A and W where a copy's stores are known better.
Pack format (little-endian): "FLTP", u32 version 1, u32 count, u32 pool size, then count entries of 3 u32 sorted by
the first: {key, concept, name offset << 8 | region letter}, then the pool of NUL-terminated UTF-8 names.
key = prefix << 20 | number, prefix 0 CUSA, 1 PPSA (Title ID "PPSA01547" -> 1 << 20 | 1547).
"""
import re
import struct
import sys

PREFIXES = ('CUSA', 'PPSA')
# where the store's name isn't how the game writes itself
RENAME = {'ReadyOrNot': 'Ready Or Not'}
# where one store sells to more (or fewer) countries than its letter says: A Australia / New Zealand, W the US and
# Europe. GTA VI: PPSA01547 is sold in the US and European stores (EP1004 on store.playstation.com/en-us), PPSA38500 in
# Australia and New Zealand (Noamb15/gta6-save-to-anything v3.8.0, PS5 to PS5 tested between the three).
REGION_FIX = {'PPSA01547': 'W', 'PPSA38500': 'A'}


def clean(name):
    name = re.sub('[\u2122\u00ae\u00a9]', '', name)
    name = re.sub(r'\s+', ' ', name).strip()
    return RENAME.get(name, name)


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    entries = {}
    for path in sys.argv[1:3]:
        with open(path, encoding='utf-8') as f:
            head = f.readline().rstrip('\n').split('\t')
            col = {k: i for i, k in enumerate(head)}
            for line in f:
                r = line.rstrip('\n').split('\t')
                if len(r) < len(head):
                    continue
                tid = r[col['titleId']][:9]
                m = re.fullmatch(r'([A-Z]{4})([0-9]{5})', tid)
                name = clean(r[col['name']])
                if not m or m.group(1) not in PREFIXES or not name:
                    continue
                key = PREFIXES.index(m.group(1)) << 20 | int(m.group(2))
                concept = int(r[col['conceptId']] or 0)
                cid = r[col['contentId']]
                region = ord(cid[0]) if re.match(r'[A-Z]{2}[0-9]{4}-', cid) else ord('?')
                region = ord(REGION_FIX.get(tid, chr(region)))
                entries[key] = (concept, name, region)
    pool = bytearray()
    at = {}
    rows = []
    for key in sorted(entries):
        concept, name, region = entries[key]
        if name not in at:
            at[name] = len(pool)
            pool += name.encode('utf-8') + b'\0'
        rows.append(struct.pack('<III', key, concept, at[name] << 8 | region))
    assert len(pool) < 1 << 24
    with open(sys.argv[3], 'wb') as out:
        out.write(b'FLTP' + struct.pack('<III', 1, len(rows), len(pool)))
        out.write(b''.join(rows))
        out.write(pool)
    print('%d titles, %d names, %d bytes' % (len(rows), len(at), 16 + 12 * len(rows) + len(pool)))


if __name__ == '__main__':
    main()
