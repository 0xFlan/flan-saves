#!/usr/bin/env python3
"""Saves in the universal editor's binary formats, as games write them (every value invented).

    python3 make_bin_fixtures.py OUTDIR [GVAS_FILE]

unity_bf.dat       .NET BinaryFormatter (MS-NRBF) of a Unity [Serializable] class: auto-property members
                   (<gold>k__BackingField), a string, a bool, an int[] and a class member by reference, an object
                   array of two Vector3 records (the second reusing the first's class through ClassWithId)
unity_mp.sav       MessagePack map with text keys (MessagePack-CSharp [MessagePackObject(true)])
unity_mp_keys.sav  MessagePack arrays by index ([Key(0)], [Key(1)] ...)
unity_mp.lz4       the map in an LZ4 frame (made by the lz4 command, compressed blocks and a content checksum)
save.plist         a binary property list (plistlib), shared true/false objects included
progress.db        a SQLite save: player, inventory, unlocks, and a WITHOUT ROWID settings table
hdr_gvas.sav       a game's 16-byte header ("MYSV", version, payload length, a field) in front of a GVAS save
                   (GVAS_FILE, or the UE 5.4 one make_uv_fixtures.py writes)
ue_chunks.sav      the same GVAS in Unreal's chunked compression (128 KB zlib chunks)
xor5a.json         a JSON save XOR'd with 0x5A
gsav.sav           "GSAV", the zlib length (big-endian), the JSON in zlib
save_json_L*.zst   the JSON in Zstandard (made by the zstd command, if there is one): levels 1, 3, 19, --long, --no-check
save_gvas_L*.zst   the GVAS in Zstandard
zip_deflate.zip    a zip (Python's zipfile, deflated): a JSON, an INI, a GVAS and a JSON in a subfolder
zip_stored.zip     the same, stored
zip_cli.zip        the same, made by /usr/bin/zip (if there is one)
"""
import json
import os
import shutil
import struct
import subprocess
import sys
import zlib


# ---------------------------------------------------------------- MessagePack
def mp(v):
    if v is None:
        return b"\xc0"
    if v is True:
        return b"\xc3"
    if v is False:
        return b"\xc2"
    if isinstance(v, int):
        if 0 <= v <= 0x7F:
            return bytes([v])
        if -32 <= v < 0:
            return struct.pack("b", v)
        if v >= 0:
            for code, fmt, top in ((0xCC, ">B", 0xFF), (0xCD, ">H", 0xFFFF), (0xCE, ">I", 0xFFFFFFFF), (0xCF, ">Q", 2**64 - 1)):
                if v <= top:
                    return bytes([code]) + struct.pack(fmt, v)
        for code, fmt, lo in ((0xD0, ">b", -128), (0xD1, ">h", -32768), (0xD2, ">i", -2**31), (0xD3, ">q", -2**63)):
            if v >= lo:
                return bytes([code]) + struct.pack(fmt, v)
    if isinstance(v, float):
        return b"\xcb" + struct.pack(">d", v)
    if isinstance(v, F32):
        return b"\xca" + struct.pack(">f", v.v)
    if isinstance(v, str):
        b = v.encode()
        if len(b) < 32:
            return bytes([0xA0 | len(b)]) + b
        return b"\xd9" + bytes([len(b)]) + b
    if isinstance(v, bytes):
        return b"\xc4" + bytes([len(v)]) + v
    if isinstance(v, list):
        return (bytes([0x90 | len(v)]) if len(v) < 16 else b"\xdc" + struct.pack(">H", len(v))) + b"".join(mp(x) for x in v)
    if isinstance(v, dict):
        return (bytes([0x80 | len(v)]) if len(v) < 16 else b"\xde" + struct.pack(">H", len(v))) + b"".join(mp(k) + mp(x) for k, x in v.items())
    raise TypeError(v)


class F32:
    def __init__(self, v):
        self.v = v


# ---------------------------------------------------------------- MS-NRBF
def lps(s):
    b = s.encode()
    n, out = len(b), b""
    while True:
        c = n & 0x7F
        n >>= 7
        out += bytes([c | (0x80 if n else 0)])
        if not n:
            return out + b


def i32(v):
    return struct.pack("<i", v)


def nrbf():
    out = b"\x00" + i32(1) + i32(-1) + i32(1) + i32(0)
    out += b"\x0c" + i32(2) + lps("Assembly-CSharp, Version=0.0.0.0, Culture=neutral, PublicKeyToken=null")
    names = ["<gold>k__BackingField", "<health>k__BackingField", "playerName", "hardMode", "level", "inventory", "position",
             "checkpoints"]
    out += b"\x05" + i32(1) + lps("PlayerData") + i32(len(names)) + b"".join(lps(n) for n in names)
    out += bytes([0, 0, 1, 0, 0, 7, 4, 5])                   # Primitive, Primitive, String, Primitive, Primitive,
    out += bytes([8, 11, 1, 8, 8]) + lps("Vector3Ser") + i32(2)  # PrimitiveArray, Class, ObjectArray
    out += i32(2)                                            # library
    out += i32(15000) + struct.pack("<f", 87.5)              # gold, health
    out += b"\x06" + i32(3) + lps("Ayla")                    # playerName
    out += b"\x01" + i32(27)                                 # hardMode, level
    out += b"\x09" + i32(4) + b"\x09" + i32(5) + b"\x09" + i32(6)
    out += b"\x0f" + i32(4) + i32(3) + b"\x08" + i32(101) + i32(202) + i32(303)        # int[]
    vec = b"\x05" + i32(5) + lps("Vector3Ser") + i32(3) + lps("x") + lps("y") + lps("z") + bytes([0, 0, 0]) + bytes([11, 11, 11]) + i32(2)
    out += vec + struct.pack("<fff", 10.5, -2.0, 33.25)
    out += b"\x10" + i32(6) + i32(2)                         # object[2]: a class record, then ClassWithId
    out += b"\x05" + i32(7) + lps("Checkpoint") + i32(2) + lps("<id>k__BackingField") + lps("reached") + bytes([0, 0]) + bytes([8, 1]) + i32(2)
    out += i32(1) + b"\x01"
    out += b"\x01" + i32(8) + i32(7) + i32(2) + b"\x00"
    out += b"\x0b"
    return out


GAME_JSON = {"version": 4, "player": {"name": "Wren", "gold": 7310, "level": 21, "hp": 88.5, "hardcore": False},
             "inventory": [{"id": "sword_steel", "count": 1}, {"id": "arrow", "count": 64}, {"id": "potion_hp", "count": 5}],
             "flags": {"metKing": True, "bridgeOpen": False}, "playSeconds": 18420.25}


def game_json():
    return json.dumps(GAME_JSON, indent=2).encode()


def wrapped(out, gvas, js):
    """The wrapped saves: a header, Unreal chunks, XOR, a header with zlib."""
    w = lambda n, d: open(os.path.join(out, n), "wb").write(d)
    w("hdr_gvas.sav", b"MYSV" + struct.pack("<III", 2, len(gvas), 0x1234ABCD) + gvas)
    chunk = 131072
    parts = [zlib.compress(gvas[i:i + chunk]) for i in range(0, len(gvas), chunk)]
    head = struct.pack("<QQQQ", 0x9E2A83C1, chunk, sum(map(len, parts)), len(gvas))
    head += b"".join(struct.pack("<QQ", len(z), min(chunk, len(gvas) - i * chunk)) for i, z in enumerate(parts))
    w("ue_chunks.sav", head + b"".join(parts))
    w("xor5a.json", bytes(b ^ 0x5A for b in js))
    z = zlib.compress(js)
    w("gsav.sav", b"GSAV" + struct.pack(">I", len(z)) + z)


def zstd_and_zip(out, gvas, js):
    w = lambda n, d: open(os.path.join(out, n), "wb").write(d)
    zs = shutil.which("zstd")
    if zs:
        tmp = os.path.join(out, "_zsrc")
        for name, data in (("save_json", js), ("save_gvas", gvas)):
            open(tmp, "wb").write(data)
            for tag, opts in (("L1", ["-1"]), ("L3", ["-3"]), ("L19", ["-19"]), ("long", ["-3", "--long"]), ("nocheck", ["-19", "--no-check"])):
                subprocess.run([zs, "-q", "-f"] + opts + [tmp, "-o", os.path.join(out, "%s_%s.zst" % (name, tag))], check=True)
        os.remove(tmp)
    import zipfile
    ini = b"[Video]\r\nFOV=90\r\nVSync=True\r\n[Player]\r\nName=\"Kestrel\"\r\nCoins = 300\r\n"
    entries = (("settings.json", js), ("options.ini", ini), ("SaveSlot_54.sav", gvas), ("profiles/slot2/data.json", json.dumps({"coins": 12, "gems": 3}).encode()))
    for name, comp in (("zip_deflate.zip", zipfile.ZIP_DEFLATED), ("zip_stored.zip", zipfile.ZIP_STORED)):
        with zipfile.ZipFile(os.path.join(out, name), "w", comp) as z:
            for n, d in entries:
                z.writestr(zipfile.ZipInfo(n, (2026, 12, 1, 12, 0, 0)), d, comp)
    if shutil.which("zip"):
        src = os.path.join(out, "_zipsrc")
        shutil.rmtree(src, ignore_errors=True)
        for n, d in entries:
            os.makedirs(os.path.dirname(os.path.join(src, n)), exist_ok=True)
            open(os.path.join(src, n), "wb").write(d)
        target = os.path.abspath(os.path.join(out, "zip_cli.zip"))
        if os.path.exists(target):
            os.remove(target)
        subprocess.run(["zip", "-q", "-r", "-X", target, "."], cwd=src, check=True)
        shutil.rmtree(src)


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    w = lambda n, d: open(os.path.join(out, n), "wb").write(d)
    save = {"version": 3, "playerName": "Rook", "coins": 4200, "gems": 35, "level": 12, "xp": 98765, "health": F32(0.75),
            "hardMode": False, "playTimeSeconds": 5400.5, "unlockedSkins": [1, 4, 9], "inventory": [
                {"itemId": "sword_iron", "count": 1, "durability": 0.5}, {"itemId": "potion_hp", "count": 6, "durability": 1.0}],
            "settings": {"musicVolume": F32(0.6), "invertY": True, "language": "en"}, "lastLogin": -1, "seed": 4000000000}
    w("unity_mp.sav", mp(save))
    w("unity_mp_keys.sav", mp([2, "Kestrel", 880, [[3, 14], [7, 2]], [True, False, True], F32(12.5)]))
    w("unity_bf.dat", nrbf())
    import datetime, plistlib, sqlite3
    w("save.plist", plistlib.dumps({"PlayerName": "Juno", "Coins": 4200, "Gems": 12, "BigScore": 5000000000, "Health": 0.8,
                                    "MusicOn": True, "HardMode": False, "Levels": [{"id": 1, "stars": 3, "best": 61.5},
                                    {"id": 2, "stars": 1, "best": 88.25}], "LastPlayed": datetime.datetime(2026, 12, 1, 12, 0),
                                    "Blob": b"\x00\x01\x02", "Settings": {"Volume": 0.5, "Vibration": True}}, fmt=plistlib.FMT_BINARY))
    db = os.path.join(out, "progress.db")
    if os.path.exists(db):
        os.remove(db)
    c = sqlite3.connect(db)
    c.executescript("""
CREATE TABLE player(id INTEGER PRIMARY KEY, name TEXT, gold INTEGER, level INTEGER, hp REAL, hardcore INTEGER);
INSERT INTO player VALUES(1,'Nova',1250,8,0.82,0);
CREATE TABLE inventory(item TEXT, count INTEGER, slot INTEGER);
INSERT INTO inventory VALUES('rope',2,0),('lantern',1,1),('ration',14,2);
CREATE TABLE settings(key TEXT PRIMARY KEY, value TEXT) WITHOUT ROWID;
INSERT INTO settings VALUES('lang','en'),('subtitles','on');
CREATE TABLE unlocks(name TEXT, done INTEGER, at REAL);
INSERT INTO unlocks VALUES('chapter1',1,1700000000.5),('chapter2',0,NULL);""")
    c.commit()
    c.close()
    lz = shutil.which("lz4")
    if lz:
        src = os.path.join(out, "unity_mp.sav")
        subprocess.run([lz, "-q", "-f", "--content-size", src, os.path.join(out, "unity_mp.lz4")], check=True)
    if len(sys.argv) > 2:
        gvas = open(sys.argv[2], "rb").read()
    else:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import make_uv_fixtures
        gvas = make_uv_fixtures.ue54()
    js = game_json()
    wrapped(out, gvas, js)
    zstd_and_zip(out, gvas, js)
    print("wrote binary fixtures to", out)


if __name__ == "__main__":
    main()
