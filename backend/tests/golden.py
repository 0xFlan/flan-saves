#!/usr/bin/env python3
"""Golden tests: Flan Saves' C GTA VI engine (g6tool) vs Save Garage's Python engine.

  python3 golden.py G6TOOL SAVE_DIR SAVEGARAGE_ENGINE

SAVE_DIR holds one decrypted GTA VI save folder (e.g. a copy of a mounted
sdimg_SAVEDATASARC000x with its SARC000x file). Saves are personal data: keep them
out of the repository. Every case must give byte-identical JSAV.
"""
import json, os, shutil, subprocess, sys, tempfile

g6tool, save_dir, engine = sys.argv[1:4]
sys.path.insert(0, engine)
import featurelib as fl  # noqa: E402
import money, savedit, fog, ammo  # noqa: E402

asav_name = next(f for f in os.listdir(save_dir) if f.startswith("SARC") or f == "memory.dat")
work = tempfile.mkdtemp(prefix="g6golden-")

def g6(*args):
    return subprocess.run([g6tool, *args], capture_output=True, text=True)

base_jsav = os.path.join(work, "base.jsav")
g6("jsav", os.path.join(save_dir, asav_name), base_jsav)
b = open(base_jsav, "rb").read()

def c_apply(edits):
    d = tempfile.mkdtemp(dir=work)
    shutil.copy(os.path.join(save_dir, asav_name), d)
    body = os.path.join(d, "body.json")
    json.dump({"confirm": True, "file": asav_name, "edits": edits}, open(body, "w"))
    r = g6("apply", d, body)
    if r.returncode:
        raise RuntimeError(r.stderr.strip())
    out = os.path.join(d, "out.jsav")
    g6("jsav", os.path.join(d, asav_name), out)
    return open(out, "rb").read()

def sg(fn, *a):
    out = fn(*a)
    return out[0] if isinstance(out, tuple) else out

rows = savedit.featured(fl.Save(b).text(money.SEC_STAT))
def stat_change(sid, owner, new):
    r = next(x for x in rows if x["id"] == sid)
    e = next(x for x in r["entries"] if x["owner"] == owner)
    return {"group": e["group"], "row": e["row"], "base": e["base"], "qual": e["qual"], "owner": e["owner"],
            "value": e["value"], "newValue": new}
named = json.loads(g6("named", save_dir).stdout)["named"]["stats"]
def c_stat(sid, owner, new):
    s = next(x for x in named if x["id"] == sid)
    return {"base": s["base"], "qualifier": s["qual"], "owner": ["story000", "lucia", "jason"][owner], "value": new}

cases = [
    ("stat write (total sync)", {"stats": [c_stat("buffs_focus", 1, 500)]},
     lambda: sg(savedit.apply, b, {"stats": [stat_change("buffs_focus", 1, 500)]})),
    ("world time/health/armour", {"world": {"time": {"hour": 12, "minute": 0}, "health": 250, "armour": "full"}},
     lambda: sg(savedit.apply, b, {"world": {"time": {"hour": 12, "minute": 0}, "health": 250, "armour": "full"}})),
    ("map reveal", {"map": {"reveal": True}}, lambda: sg(fog.apply, b, "known")),
    ("world time + map", {"world": {"time": {"hour": 12, "minute": 0}}, "map": {"reveal": True}},
     lambda: sg(savedit.apply, b, {"world": {"time": {"hour": 12, "minute": 0}, "fog": "known"}})),
]
leave = json.loads(g6("inspect", save_dir).stdout)["selected_info"]["map"].get("leaveDefault")
if leave:
    cases.append(("map leave " + leave, {"map": {"leave": leave}}, lambda: sg(fog.apply, b, {"leave": leave})))

miss = json.loads(g6("inspect", save_dir).stdout)["selected_info"].get("missingAmmo") or {}
for ch in miss.get("characters", []):
    if ch.get("missing"):
        who = ch["key"]
        cases.append(("missing ammo %s all" % who, {"missingAmmo": {who: "all"}},
                      lambda who=who: sg(ammo.apply, b, {who: "all"})))
        ids = [m["id"] for m in ch["missing"]][-2:]
        cases.append(("missing ammo %s %s" % (who, ",".join(ids)), {"missingAmmo": {who: ids}},
                      lambda who=who, ids=ids: sg(ammo.apply, b, {who: ids})))
if sum(bool(ch.get("missing")) for ch in miss.get("characters", [])) == 2:
    cases.append(("missing ammo both all", {"missingAmmo": {"lucia": "all", "jason": "all"}},
                  lambda: sg(ammo.apply, b, {"lucia": "all", "jason": "all"})))

failed = 0
for name, c_edits, ref in cases:
    try:
        ok = c_apply(c_edits) == ref()
    except Exception as e:  # noqa: BLE001
        ok, name = False, "%s (%s)" % (name, e)
    failed += not ok
    print("%-34s %s" % (name, "PASS" if ok else "FAIL"))
shutil.rmtree(work, ignore_errors=True)
sys.exit(1 if failed else 0)
