#!/usr/bin/env python3
"""Car photos for Flan Saves' Garage (the car list and the Mod a Car screen).
    python3 make_carpics.py VEHICLE_ART_DIR OUT_PAK
VEHICLE_ART_DIR is Save Garage's ui/art/vehicles (its <model name>-320.webp pictures, 320 x 180). The pack ships in
save-editor/packs/cars.pak with Save Garage's author's permission; its NOTICE says the pictures are (c) Rockstar Games /
Take-Two Interactive and not covered by the GPL (see save-editor/packs/NOTICE). build.sh puts the pack next to the app
(/data/homebrew/PPSA99801/cars.pak).
Converts with macOS sips (no Python image library needed).
Pack format (little-endian): "FLCP", u32 version 1, u32 count, u32 width << 16 | height, then count entries
{u32 model hash, u32 offset, u32 length} sorted by hash, then the baseline JPEG files.
"""
import os
import re
import struct
import subprocess
import sys
import tempfile

W, H = 320, 180


def joaat(s):
    h = 0
    for c in s.lower().encode():
        h = (h + c) & 0xffffffff
        h = (h + (h << 10)) & 0xffffffff
        h ^= h >> 6
    h = (h + (h << 3)) & 0xffffffff
    h ^= h >> 11
    return (h + (h << 15)) & 0xffffffff


def main():
    art, out_pak = sys.argv[1], sys.argv[2]
    work = tempfile.mkdtemp(prefix='carpics-')
    done = {}
    for name in sorted(os.listdir(art)):
        m = re.fullmatch(r'(.+)-320\.webp', name)
        if not m:
            continue
        stem = m.group(1)
        h = int(stem, 16) if re.fullmatch(r'[0-9a-f]{8}', stem) else joaat(stem)
        jpg = os.path.join(work, '%08x.jpg' % h)
        r = subprocess.run(['sips', '-s', 'format', 'jpeg', '-s', 'formatOptions', '82', '-z', str(H), str(W),
                            os.path.join(art, name), '--out', jpg], capture_output=True, text=True)
        if r.returncode or not os.path.exists(jpg):
            print('skip %s: %s' % (name, r.stderr.strip()))
            continue
        done[h] = open(jpg, 'rb').read()
    items = sorted(done.items())
    with open(out_pak, 'wb') as f:
        f.write(b'FLCP' + struct.pack('<III', 1, len(items), W << 16 | H))
        off = 16 + 12 * len(items)
        for h, jpg in items:
            f.write(struct.pack('<III', h, off, len(jpg)))
            off += len(jpg)
        for _, jpg in items:
            f.write(jpg)
    print('car photos %d, pack %d bytes' % (len(items), os.path.getsize(out_pak)))


if __name__ == '__main__':
    main()
