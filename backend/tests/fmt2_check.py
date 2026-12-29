#!/usr/bin/env python3
"""Edit round-trip check for the Godot / GameMaker / protobuf readers of the universal editor.

    python3 fmt2_check.py UV_TOOL FIXTUREDIR WORKDIR

For each fixture: lists every value (uv_tool browse), edits an int, a float, a bool, a string made longer and one made
shorter (uv_tool apply), lists the new file and checks the edited values changed and nothing else did; then checks the
bytes with a small decoder of the format (protobuf, Godot Variant frames, ds hex)."""
import json
import os
import struct
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from make_fmt2_fixtures import pdecode  # noqa: E402

TOOL = FX = WORK = None


def run(*a):
    r = subprocess.run(["timeout", "120", TOOL] + [str(x) for x in a], capture_output=True, text=True, env=dict(os.environ, ASAN_OPTIONS="quarantine_size_mb=32"))
    return r.returncode, r.stdout, r.stderr


def walk(path, p, out, depth=0):
    rc, so, se = run("browse", "0", json.dumps(p), 0, path)
    if rc:
        raise SystemExit("browse failed %s %s %s" % (path, p, se[:200]))
    d = json.loads(so)
    for it in d["items"]:
        q = p + [it["key"]]
        if it["kind"] in ("object", "array"):
            if depth < 8:
                walk(path, q, out, depth + 1)
        else:
            out[tuple(map(str, q))] = (it["id"], it["kind"], it.get("raw"), it.get("readOnly", ""))


def leaves(path):
    out = {}
    walk(path, [], out)
    return out


def edits_for(lv):
    ed, seen = [], {"int": 0, "float": 0, "bool": 0, "text": 0}
    for k, (i, kind, raw, ro) in lv.items():
        if ro or kind not in seen:
            continue
        n = seen[kind]
        if kind == "int" and n < 2:
            v = int(raw) + 7
        elif kind == "float" and n < 2:
            v = round(float(raw) * 2 + 0.5, 3)
        elif kind == "bool" and n < 1:
            v = raw != "true"
        elif kind == "text" and n < 3 and raw:
            v = raw + " is now much longer text!" if n != 1 else raw[:max(1, len(raw) - 3)]
            if n == 2:
                v = "x"
        else:
            continue
        seen[kind] += 1
        ed.append((k, i, raw, v))
    return ed


def check_pb(b):
    msgs = pdecode(b)
    for n, wt, v in msgs:
        if wt == 2:
            try:
                pdecode(v)
            except Exception:
                pass
    return "protobuf decodes (%d top fields)" % len(msgs)


def check_godot(b, name):
    assert len(b) % 4 == 0, "not 4-byte aligned"
    if "_len" in name or "multi" in name:
        p = 0
        while p < len(b):
            l = struct.unpack_from("<I", b, p)[0]
            p += 4 + l
        assert p == len(b), "frame lengths don't add up"
    return "Godot frames/alignment ok"


def check_gm(b):
    t = b.decode().strip()
    raw = bytes.fromhex(t)

    def rd(p):
        ty = struct.unpack_from("<I", raw, p)[0]
        if ty == 0:
            return p + 12
        assert ty == 1
        return p + 8 + struct.unpack_from("<I", raw, p + 4)[0]

    ver, c = struct.unpack_from("<II", raw, 0)
    p = 8
    for _ in range(c * 2 if ver == 0x191 or ver == 0x193 else c):
        p = rd(p)
    assert p == len(raw)
    return "ds hex decodes (%d bytes)" % len(raw)


def main():
    global TOOL, FX, WORK
    TOOL, FX, WORK = sys.argv[1:4]
    os.makedirs(WORK, exist_ok=True)
    bad = 0
    for name in sorted(os.listdir(FX)):
        path = os.path.join(FX, name)
        if name.startswith("ident_"):
            continue
        lv = leaves(path)
        ed = edits_for(lv)
        if not ed:
            print("NO EDITS", name)
            bad += 1
            continue
        od = os.path.join(WORK, name + ".out")
        os.makedirs(od, exist_ok=True)
        for f in os.listdir(od):
            os.remove(os.path.join(od, f))
        bp = os.path.join(WORK, name + ".body.json")
        json.dump({"edits": [{"id": i, "old": (raw if kind == "text" else (raw == "true" if kind == "bool" else float(raw))), "value": v} for (k, i, raw, v), kind in [(e, lv[e[0]][1]) for e in ed]]}, open(bp, "w"))
        rc, so, se = run("apply", od, bp, path)
        if rc:
            print("APPLY FAIL", name, se.strip()[:300])
            bad += 1
            continue
        outp = os.path.join(od, name)
        lv2 = leaves(outp)
        problems = []
        want = {k: v for k, i, raw, v in ed}
        for k, (i, kind, raw, ro) in lv.items():
            if k not in lv2:
                problems.append("lost " + "/".join(k))
                continue
            got = lv2[k][2]
            if k in want:
                w = want[k]
                ok = (got == w) if kind == "text" else (got == ("true" if w else "false")) if kind == "bool" else abs(float(got) - float(w)) < 1e-4
                if not ok:
                    problems.append("%s: wanted %r got %r" % ("/".join(k), w, got))
            elif got != raw:
                problems.append("changed %s: %r -> %r" % ("/".join(k), raw, got))
        data = open(outp, "rb").read()
        extra = ""
        try:
            if name.startswith("proto"):
                import gzip
                import base64
                if name.endswith(".gz"):
                    data = gzip.decompress(data)
                elif name.endswith(".b64"):
                    data = base64.b64decode(data)
                extra = check_pb(data)
            elif name.endswith(".var"):
                extra = check_godot(data, name)
            elif name.startswith("gm_map"):
                extra = check_gm(data)
        except Exception as e:
            problems.append("decoder: %r" % e)
        print("%-4s %-22s %2d edits %5d -> %5d  %s %s" % ("BAD" if problems else "OK", name, len(ed), os.path.getsize(path), len(data) if False else os.path.getsize(outp), extra, "; ".join(problems[:4])))
        bad += bool(problems)
    print("bad", bad)
    return bad


if __name__ == "__main__":
    sys.exit(1 if main() else 0)
