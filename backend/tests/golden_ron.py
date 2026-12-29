#!/usr/bin/env python3
"""Golden tests for the Ready or Not editor: Flan Saves' C port (ron_tool, ron_save.c over gvas.c) vs 0xFlan's
macOS app (0xFlan/ps5-save-editor, ReadyOrNotSave.swift, built as SWIFT_REF), byte for byte: the field list, and every
file each edit writes (or both refusing).

  python3 -I golden_ron.py RON_TOOL SWIFT_REF FIXTURE_DIR [FIXTURE_DIR ...]

FIXTURE_DIR holds CommanderSlot000.sav, MetaGameProfile.sav, LevelStats.sav, Achievements.sav (synthetic saves from
wip/rondd2/make_rondd2_fixtures.py: no personal data).
"""
import json
import os
import subprocess
import sys
import tempfile

tool, ref, dirs = sys.argv[1], sys.argv[2], sys.argv[3:]
KEYS = (('Commander', 'CommanderSlot000.sav'), ('Meta', 'MetaGameProfile.sav'), ('Level', 'LevelStats.sav'),
        ('Ach', 'Achievements.sav'))


def inputs(d):
    return ['%s=%s' % (k, os.path.join(d, f)) for k, f in KEYS if os.path.exists(os.path.join(d, f))]


def run(cmd):
    r = subprocess.run(cmd, capture_output=True)
    return r.returncode, r.stdout, r.stderr.decode(errors='replace')


def apply_both(d, edits):
    outs = []
    for exe, pre in ((ref, [ref, 'apply', 'PPSA18605']), (tool, [tool, 'apply'])):
        o = tempfile.mkdtemp(prefix='ron-')
        rc, so, se = run(pre + [o] + inputs(d) + ['--'] + ['%s=%s' % kv for kv in edits])
        files = {f: open(os.path.join(o, f), 'rb').read() for f in sorted(os.listdir(o))} if rc == 0 else None
        outs.append((rc, files, se.strip()))
    return outs


def values_for(f):
    k = f['kind']
    t = k['type']
    if t == 'integer':
        lo, hi = k['min'], k['max']
        mid = lo + (hi - lo) // 3
        return [str(x) for x in dict.fromkeys([lo, hi, mid, f['value'] + 1 if f['value'] < hi else f['value'] - 1])] + [str(hi + 1), 'x']
    if t == 'toggle':
        return ['true' if not f['value'] else 'false', 'maybe']
    if t == 'choice':
        opts = [o['value'] for o in k['options'] if o['value'] != f['value']]
        return opts[:2] + ['NotAnOption']
    if t == 'text':
        return ['Flan', 'A' * (k['maxLength'] + 1), '']
    if t == 'action':
        return ['true']
    return ['1']


total = failed = 0
for d in dirs:
    rc1, a, _ = run([ref, 'fields', 'PPSA18605'] + inputs(d))
    rc2, b, _ = run([tool, 'fields'] + inputs(d))
    total += 1
    fa, fb = json.loads(a), json.loads(b)
    if fa != fb:
        failed += 1
        print('FAIL fields %s' % d)
    fields = fa['fields']
    cases = []
    for f in fields:
        for v in values_for(f):
            cases.append([(f['id'], v)])
    ints = [f for f in fields if f['kind']['type'] == 'integer'][:6]
    cases.append([(f['id'], str(f['kind']['max'])) for f in ints])
    cases.append([(fields[0]['id'], 'true'), (fields[0]['id'], 'false')])
    cases.append([('no.such.field', '1')])
    for edits in cases:
        total += 1
        (r1, f1, e1), (r2, f2, e2) = apply_both(d, edits)
        ok = (r1 != 0 and r2 != 0) or (r1 == 0 and r2 == 0 and f1 == f2)
        if not ok:
            failed += 1
            print('FAIL %s %s: Swift %s / C %s' % (os.path.basename(d), edits,
                                                  'refused: ' + e1[:80] if r1 else sorted(f1),
                                                  'refused: ' + e2[:80] if r2 else ('differs' if f2 is not None and f1 is not None and sorted(f1) == sorted(f2) else sorted(f2 or []))), flush=True)
    print('%s: %d cases' % (os.path.basename(d), len(cases) + 1), flush=True)
print('%d/%d passed' % (total - failed, total))
sys.exit(1 if failed else 0)
