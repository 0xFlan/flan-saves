#!/usr/bin/env python3
"""Golden tests for the raw save browser's edits (savebrowse.py, the 'raw' key): Flan Saves' C engine (g6tool japply)
vs Save Garage's savedit.apply, byte for byte (or both refusing with the same code). Cases walk every section for
numbers and true/false values, and try the read-only sections, the limited fields and stale values.

  python3 -I golden_raw.py G6TOOL SAVEGARAGE_ENGINE JSAV [JSAV ...]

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
import savebrowse as S  # noqa: E402
import savedit  # noqa: E402

work = tempfile.mkdtemp(prefix='g6raw-')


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


def leaves(b, sec, path=(), depth=0, out=None, budget=None):
    out = [] if out is None else out
    if len(out) >= budget or depth > 6:
        return out
    n = S.node(b, int(sec, 16), list(path), 0, 40)
    for it in n['items']:
        if len(out) >= budget:
            break
        p = list(path) + [it['key']]
        if it['kind'] in ('object', 'array'):
            leaves(b, sec, p, depth + 1, out, budget)
        elif it['kind'] in ('int', 'float', 'bool'):
            out.append((p, it))
    return out


def cases(b):
    out = []
    for s in S.sections(b):
        lv = leaves(b, s['hash'], budget=6)
        for p, it in lv:
            raw = it['raw']
            base = {'section': s['hash'], 'path': p, 'value': raw}
            if it['kind'] == 'bool':
                out.append([dict(base, newValue=raw != 'true')])
                out.append([dict(base, newValue=5)])
            elif it['kind'] == 'int':
                v = int(raw)
                out.append([dict(base, newValue=v + 1)])
                out.append([dict(base, newValue=float(v))])
                out.append([dict(base, newValue=1.5)])
                if 'min' in it:
                    out.append([dict(base, newValue=it['max'] + 1)])
            else:
                v = float(raw)
                out.append([dict(base, newValue=v + 0.25)])
                out.append([dict(base, newValue=7)])
                out.append([dict(base, newValue=1e13)])
                if 'min' in it:
                    out.append([dict(base, newValue=it['max'] + 1)])
                    out.append([dict(base, newValue=it['min'])])
            out.append([dict(base, value='12345678', newValue=1)])          # stale
    # two in one section, and the character's attributes (rules)
    chars = [c for c in out if c[0]['section'] == '22a87829']
    if len(chars) >= 2:
        out.append(chars[0] + chars[1])
    return out


total = failed = 0
for path in saves:
    b = open(path, 'rb').read()
    cs = cases(b)
    for raw in cs:
        edits = {'raw': raw}
        total += 1
        ref, rerr = sg_apply(b, edits)
        got, cerr = c_apply(b, edits)
        ok = (cerr is not None and code_of(cerr) == code_of(rerr)) if ref is None else got == ref
        failed += not ok
        if not ok:
            print('FAIL %s %s: SG %s / C %s' % (os.path.basename(path), json.dumps(raw)[:160], rerr or ('changed' if ref != b else 'same'),
                                               cerr or 'differs'), flush=True)
    print('%s: %d cases' % (os.path.basename(path), len(cs)), flush=True)
print('%d/%d passed' % (total - failed, total))
sys.exit(1 if failed else 0)
