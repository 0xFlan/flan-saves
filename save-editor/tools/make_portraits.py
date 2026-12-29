#!/usr/bin/env python3
"""Portraits for Flan Saves' character looks browser.

    python3 make_portraits.py CACHE_DIR OUT_PAK [--contact SHEET.png] [--limit N]

For every look in src/looks_catalog.inc (its model hash), takes the character render of GTA VI Explorer
(https://six.mics.dev, a fan site: its renders are its own, from the released game; robots.txt allows them), crops
it to head and shoulders, and packs the portraits into one file Flan Saves reads from its folder on the console
(/data/homebrew/PPSA99801/faces.pak). Renders are downloaded once into CACHE_DIR (personal use; never commit them or
the pack: the characters' images belong to Rockstar Games).

Pack format (little-endian): "FLFP", u32 version 1, u32 count, u32 size (pixels per side), then count entries
{u32 model hash, u32 offset, u32 length} sorted by hash, then the JPEG files.
"""
import io
import json
import os
import re
import struct
import sys
import time
import urllib.request

from PIL import Image

SITE = 'https://six.mics.dev'
SIZE = 160
HERE = os.path.dirname(os.path.abspath(__file__))
CATALOG = os.path.join(HERE, '..', 'src', 'looks_catalog.inc')

args = sys.argv[1:]
opt = {}
for k in ('--contact', '--limit'):
    if k in args:
        i = args.index(k)
        opt[k] = args[i + 1]
        del args[i:i + 2]
cache, out_pak = args[0], args[1]
os.makedirs(cache, exist_ok=True)


def get(url, path):
    if os.path.exists(path) and os.path.getsize(path) > 0:
        return open(path, 'rb').read()
    req = urllib.request.Request(url, headers={'User-Agent': 'FlanSaves-portraits/1 (personal use)'})
    with urllib.request.urlopen(req, timeout=60) as r:
        data = r.read()
    open(path, 'wb').write(data)
    time.sleep(0.15)                                   # gentle on the site
    return data


# the models Flan Saves shows (one portrait per model hash)
models = []
for line in open(CATALOG, encoding='utf-8'):
    m = re.search(r'"\s*,\s*0x([0-9a-f]{8})u,', line)
    if m:
        models.append(int(m.group(1), 16))
models = sorted(set(models))

db = json.loads(get(SITE + '/data/characters.json', os.path.join(cache, 'characters.json')))
renders = {}
for m in db['models']:
    if not m.get('img') or m.get('sub') not in ('Story characters', 'Street people'):
        continue
    h = int(m['hashHex'], 16)
    look = int(m['name'].rsplit('_', 1)[1]) if re.fullmatch(r'[0-9a-f]{8}_\d+', m['name']) else 0
    if h not in renders or look < renders[h][0]:      # a ped's first look
        renders[h] = (look, m['img'])


def crop(im):
    """Head and shoulders of a standing render (transparent background)."""
    im = im.convert('RGBA')
    a = im.getchannel('A')
    box = a.point(lambda v: 255 if v > 96 else 0).getbbox()
    if not box:
        return None
    x0, y0, x1, y1 = box
    height = y1 - y0
    head = height * 0.135                              # a head is about an eighth of a standing body
    band = a.crop((x0, y0, x1, int(y0 + head * 0.9))).point(lambda v: 255 if v > 96 else 0)
    bb = band.getbbox()
    cx = x0 + ((bb[0] + bb[2]) / 2 if bb else (x1 - x0) / 2)
    side = head * 2.15
    cy = y0 + head * 0.98
    sq = (int(cx - side / 2), int(cy - side / 2), int(cx + side / 2), int(cy + side / 2))
    face = im.crop(sq).resize((SIZE, SIZE), Image.LANCZOS)
    # on the avatar's own soft gradient, so the circle reads the same with or without a picture
    bg = Image.new('RGBA', (SIZE, SIZE))
    top, bottom = (96, 100, 122), (40, 42, 56)
    for y in range(SIZE):
        t = y / (SIZE - 1)
        c = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)) + (255,)
        bg.paste(c, (0, y, SIZE, y + 1))
    bg.alpha_composite(face)
    return bg.convert('RGB')


limit = int(opt.get('--limit', 0)) or None
done, missing = [], []
for i, h in enumerate(models[:limit]):
    if h not in renders:
        missing.append(h)
        continue
    img = renders[h][1]
    try:
        data = get('%s/img/renders/characters/%s.webp' % (SITE, img), os.path.join(cache, img + '.webp'))
        face = crop(Image.open(io.BytesIO(data)))
    except Exception as e:                             # noqa: BLE001
        print('skip %08x (%s): %s' % (h, img, e))
        missing.append(h)
        continue
    if face is None:
        missing.append(h)
        continue
    buf = io.BytesIO()
    face.save(buf, 'JPEG', quality=88, optimize=True)
    done.append((h, buf.getvalue(), face))
    if (i + 1) % 100 == 0:
        print('%d/%d' % (i + 1, len(models)), flush=True)

done.sort(key=lambda x: x[0])
with open(out_pak, 'wb') as f:
    f.write(b'FLFP' + struct.pack('<III', 1, len(done), SIZE))
    off = 16 + 12 * len(done)
    for h, jpg, _ in done:
        f.write(struct.pack('<III', h, off, len(jpg)))
        off += len(jpg)
    for _, jpg, _ in done:
        f.write(jpg)
print('portraits %d, without a render %d, pack %d bytes' % (len(done), len(missing), os.path.getsize(out_pak)))

if opt.get('--contact'):
    n = min(len(done), 120)
    cols = 12
    sheet = Image.new('RGB', (cols * SIZE, ((n + cols - 1) // cols) * SIZE), (20, 20, 28))
    for k, (_, _, face) in enumerate(done[:n]):
        sheet.paste(face, ((k % cols) * SIZE, (k // cols) * SIZE))
    sheet.save(opt['--contact'])
