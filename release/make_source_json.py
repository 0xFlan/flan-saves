#!/usr/bin/env python3
"""The Payload Manager (pldmgr) source for a Flan Saves release: payloads.json and icons.json.

    make_source_json.py --version 1.4.0 --base https://.../v1.4.0 --out DIR --icon icon0.png flan-saves.elf

The format follows pldmgr's CUSTOM_REPOSITORIES.md (object wrapper, stable ids, SHA-256 checksums, icons_url with
base64 PNG data URIs of at most 12,288 characters). Users add the payloads.json URL in Payload Manager:
Settings -> Manage Sources -> Add Source.
"""
import argparse
import base64
import datetime
import hashlib
import io
import json
import os
import sys

ENTRIES = {
    'flan-saves.elf': {
        'id': 'flan-saves',
        'name': 'Flan Saves',
        'description': ('Save editor for PS5 and PS4 games, run on the console. Installs the Flan Saves app on the home '
                        'screen and runs the save service it uses: GTA VI, Ready or Not, Dragon\'s Dogma 2, Armored Core VI '
                        'and a universal editor for other games. Web UI on port 8082.'),
        'category': 'Files & Saves',
    },
}


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def icon_data_uri(path):
    """The app icon as a 128x128 PNG data URI under pldmgr's 12,288-character limit (smaller if it has to be)."""
    try:
        from PIL import Image
    except ImportError:
        sys.exit('make_source_json.py: Pillow is needed for the icon (python3 -m pip install pillow)')
    im = Image.open(path).convert('RGBA')
    for size in (128, 112, 96, 80, 64):
        small = im.resize((size, size), Image.LANCZOS)
        for colors in (None, 128, 64, 32):
            img = small if colors is None else small.quantize(colors=colors, method=Image.FASTOCTREE)
            buf = io.BytesIO()
            img.save(buf, format='PNG', optimize=True)
            uri = 'data:image/png;base64,' + base64.b64encode(buf.getvalue()).decode()
            if len(uri) <= 12288:
                return uri
    sys.exit('make_source_json.py: the icon does not fit in 12,288 characters')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--version', required=True)
    ap.add_argument('--base', required=True, help='download URL of the folder holding the .elf files')
    ap.add_argument('--out', required=True)
    ap.add_argument('--icon', required=True)
    ap.add_argument('--source', default='https://github.com/0xFlan/flan-saves')
    ap.add_argument('files', nargs='+')
    a = ap.parse_args()
    today = datetime.date.today().isoformat()
    payloads = []
    for path in a.files:
        name = os.path.basename(path)
        meta = ENTRIES.get(name)
        if not meta:
            sys.exit(f'make_source_json.py: no entry for {name}')
        payloads.append({
            'id': meta['id'],
            'name': meta['name'],
            'filename': name,
            'url': f"{a.base.rstrip('/')}/{name}",
            'description': meta['description'],
            'version': f'v{a.version}',
            'last_update': today,
            'category': meta['category'],
            'checksum': sha256(path),
            'author': '0xFlan',
            'icon_key': 'flan-saves',
            'details_url': f'{a.source}#readme',
            'source': f'{a.source}/releases',
        })
    catalog = {'name': 'Flan Saves', 'icons_url': 'icons.json', 'payloads': payloads}
    with open(os.path.join(a.out, 'payloads.json'), 'w') as f:
        json.dump(catalog, f, indent=2)
        f.write('\n')
    with open(os.path.join(a.out, 'icons.json'), 'w') as f:
        json.dump({'icons': {'flan-saves': icon_data_uri(a.icon)}}, f)
        f.write('\n')
    print(f"payloads.json: {len(payloads)} payloads; icons.json: 1 icon")


if __name__ == '__main__':
    main()
