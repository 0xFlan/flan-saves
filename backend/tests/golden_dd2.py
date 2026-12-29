#!/usr/bin/env python3
"""Golden tests for the Dragon's Dogma 2 editor: Flan Saves' C port (dd2_tool, dd2_save.c) vs 0xFlan's macOS app
(0xFlan/ps5-save-editor, DD2Save.swift, built as SWIFT_REF): the field list, and every edit's written file. A save with
an uncompressed payload (Lime flag 0x10) must come out byte for byte the same; one with a deflated payload (0x18) must
decrypt and inflate to the same payload (the port's deflate encoder isn't Apple's, so the compressed bytes differ).

  python3 -I golden_dd2.py DD2_TOOL SWIFT_REF FILE [FILE ...]

FILEs are synthetic saves from make_rondd2_fixtures.py (no personal data).
"""
import json
import os
import subprocess
import sys
import tempfile

tool, ref, files = sys.argv[1], sys.argv[2], sys.argv[3:]


def run(cmd):
    r = subprocess.run(cmd, capture_output=True)
    return r.returncode, r.stdout, r.stderr.decode(errors='replace')


def payload(path):
    o = path + '.payload'
    rc, _, e = run([tool, 'payload', path, o])
    return open(o, 'rb').read() if rc == 0 else None


def values_for(f):
    k = f['kind']
    t = k['type']
    if t == 'integer':
        lo, hi = k['min'], k['max']
        return [str(x) for x in dict.fromkeys([lo, hi, (lo + hi) // 2, f['value'] + 1 if f['value'] < hi else f['value'] - 1])] + [str(hi + 1), 'x', '1.5']
    if t == 'action':
        return ['true']
    return ['1']


total = failed = 0
for path in files:
    key = os.path.basename(path)
    rc1, a, _ = run([ref, 'fields', 'PPSA09663', '%s=%s' % (key, path)])
    rc2, b, _ = run([tool, 'fields', path])
    total += 1
    fa, fb = json.loads(a), json.loads(b)
    if fa != fb:
        failed += 1
        print('FAIL fields %s' % key)
    plain = open(path, 'rb').read()[8] == 0x10
    fields = fa['fields']
    cases = [[(f['id'], v)] for f in fields if f['kind']['type'] != 'readOnly' for v in values_for(f)]
    jobs = [f for f in fields if f['id'].endswith('.job')]
    for j in jobs:
        who = j['id'].rsplit('.', 1)[0]
        cases.append([(j['id'], str((j['value'] + 1) % 11)), (who + '.jobExp', '1234')])
        cases.append([(j['id'], str(j['value'])), (who + '.skill.0', '7'), (who + '.ability.0', '9')])
    cases.append([(f['id'], 'true') for f in fields if f['kind']['type'] == 'action'])
    cases.append([(f['id'], str(f['kind']['max'])) for f in fields if f['kind']['type'] == 'integer'][:12])
    cases.append([('dd2.no.such', '5')])
    for edits in cases:
        total += 1
        o1, o2 = tempfile.mkdtemp(prefix='dd2r-'), tempfile.mkdtemp(prefix='dd2c-')
        r1, s1, e1 = run([ref, 'apply', 'PPSA09663', o1, '%s=%s' % (key, path), '--'] + ['%s=%s' % kv for kv in edits])
        out2 = os.path.join(o2, key)
        r2, s2, e2 = run([tool, 'apply', out2, path, '--'] + ['%s=%s' % kv for kv in edits])
        f1 = os.path.join(o1, key)
        w1, w2 = r1 == 0 and os.path.exists(f1), r2 == 0 and os.path.exists(out2)
        if r1 != 0 or r2 != 0:
            ok = r1 != 0 and r2 != 0
        elif w1 != w2:
            ok = False
        elif not w1:
            ok = True
        elif plain:
            ok = open(f1, 'rb').read() == open(out2, 'rb').read()
        else:
            ok = payload(f1) == payload(out2) and payload(out2) is not None
        if not ok:
            failed += 1
            print('FAIL %s %s: Swift %s / C %s' % (key, edits, ('refused ' + e1.strip()[:80]) if r1 else ('wrote' if w1 else 'nothing'),
                                                  ('refused ' + e2.strip()[:80]) if r2 else ('wrote' if w2 else 'nothing')), flush=True)
    print('%s (%s): %d cases' % (key, 'plain' if plain else 'deflated', len(cases) + 1), flush=True)
print('%d/%d passed' % (total - failed, total))
sys.exit(1 if failed else 0)
