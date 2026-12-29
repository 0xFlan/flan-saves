#!/usr/bin/env python3
"""Saves in the universal editor's Godot / GameMaker / protobuf formats, as games write them (every value invented).

    python3 make_fmt2_fixtures.py OUTDIR

godot4_dict.var       Godot 4 var_to_bytes of a dictionary: nested dictionary / array, strings, ints (32 and 64-bit), floats
                      (32 and 64-bit), bools, Vector2, Color, PackedInt32Array, StringName
godot4_dict_len.var   the same behind its u32 length (FileAccess.store_var)
godot3_dict.var       Godot 3 numbering of the same (Dictionary 18, Array 19, PoolIntArray 21 ...)
godot3_dict_len.var   the same behind its u32 length
godot4_multi.var      three store_var frames back to back (a header dictionary, an int, an array)
godot4_types.var      Godot 4: Vector3, Rect2, NodePath, PackedStringArray / Float32 / Byte / Vector2 arrays, an Object, a null Object
ident_gdec.bin        "GDEC" magic: an encrypted Godot file (only named in About This Save)
gm_list.txt           ds_list_write hex text
godot.cfg             a ConfigFile: sections, "text", numbers, bools, Vector2(), Color(), arrays, a multi-line dictionary
gm_map.txt            ds_map_write hex text (lower case) of a map: reals, strings, a string that is a ds_list in hex
gm_map_upper.txt      the same in capitals, with a CRLF line ending
gm_ini.ini            a GameMaker ini_open file with the map in a quoted value
gm_json_b64.txt       json_stringify output in base64
proto.bin             a protobuf message: strings, varints (incl. negative), nested messages, repeated fields, fixed32 float,
                      fixed64 double
proto.bin.gz / proto.b64   the same in gzip / base64
"""
import base64
import gzip
import os
import struct
import sys

# ---------------------------------------------------------------- Godot Variant
G4 = dict(nil=0, bool=1, int=2, float=3, str=4, v2=5, color=20, sname=21, dict=27, arr=28, pi32=30)
G3 = dict(nil=0, bool=1, int=2, float=3, str=4, v2=5, color=14, sname=4, dict=18, arr=19, pi32=21)


def u32(v):
    return struct.pack("<I", v & 0xFFFFFFFF)


def gstr(s):
    b = s.encode()
    return u32(len(b)) + b + b"\0" * ((4 - len(b) % 4) % 4)


class V:  # a typed value that is not a plain Python one
    def __init__(self, kind, val):
        self.kind, self.val = kind, val


def enc(v, T):
    if v is None:
        return u32(T["nil"])
    if isinstance(v, bool):
        return u32(T["bool"]) + u32(int(v))
    if isinstance(v, int):
        if -2**31 <= v < 2**31:
            return u32(T["int"]) + struct.pack("<i", v)
        return u32(T["int"] | 1 << 16) + struct.pack("<q", v)
    if isinstance(v, float):
        if struct.unpack("<f", struct.pack("<f", v))[0] == v:
            return u32(T["float"]) + struct.pack("<f", v)
        return u32(T["float"] | 1 << 16) + struct.pack("<d", v)
    if isinstance(v, str):
        return u32(T["str"]) + gstr(v)
    if isinstance(v, dict):
        return u32(T["dict"]) + u32(len(v)) + b"".join(enc(k, T) + enc(x, T) for k, x in v.items())
    if isinstance(v, list):
        return u32(T["arr"]) + u32(len(v)) + b"".join(enc(x, T) for x in v)
    if isinstance(v, V):
        if v.kind == "v2":
            return u32(T["v2"]) + struct.pack("<2f", *v.val)
        if v.kind == "color":
            return u32(T["color"]) + struct.pack("<4f", *v.val)
        if v.kind == "pi32":
            return u32(T["pi32"]) + u32(len(v.val)) + struct.pack("<%di" % len(v.val), *v.val)
        if v.kind == "sname":
            return u32(T["sname"]) + gstr(v.val)
        if v.kind == "v3":
            return u32(9) + struct.pack("<3f", *v.val)
        if v.kind == "rect2":
            return u32(7) + struct.pack("<4f", *v.val)
        if v.kind == "npath":                      # Godot 4: names | 0x80000000, subnames, flags, then the strings
            return u32(22) + u32(len(v.val[0]) | 0x80000000) + u32(len(v.val[1])) + u32(1) + b"".join(gstr(x) for x in v.val[0] + v.val[1])
        if v.kind == "pstr":
            return u32(34) + u32(len(v.val)) + b"".join(gstr(x) for x in v.val)
        if v.kind == "pf32":
            return u32(32) + u32(len(v.val)) + struct.pack("<%df" % len(v.val), *v.val)
        if v.kind == "pbyte":
            return u32(29) + u32(len(v.val)) + v.val + b"\0" * ((4 - len(v.val) % 4) % 4)
        if v.kind == "pv2":
            return u32(35) + u32(len(v.val)) + b"".join(struct.pack("<2f", *x) for x in v.val)
        if v.kind == "obj":                        # class name, property count, (name, value) pairs
            return u32(24) + gstr(v.val[0]) + u32(len(v.val[1])) + b"".join(gstr(k) + enc(x, T) for k, x in v.val[1])
        if v.kind == "nullobj":
            return u32(24) + gstr("")
    raise ValueError(v)


def sample(T, g4):
    return {
        "name": "Aria the Bold", "level": 12, "gold": 3500, "hp": 87.5, "speed": 0.1, "alive": True, "xp": 2**40 + 5,
        "pos": V("v2", (10.5, -20.25)), "tint": V("color", (1.0, 0.5, 0.25, 1.0)), "ids": V("pi32", [7, 8, 9]),
        "inv": ["sword", "potion", 3, {"k": "v", "n": 4}],
        "stats": {"str": 10, "dex": 8, "luck": 1.5},
        "title": V("sname", "Champion") if g4 else "Champion",
    }


def frame(b):
    return u32(len(b)) + b


# ---------------------------------------------------------------- GameMaker
def gmreal(v):
    return u32(0) + struct.pack("<d", v)


def gmstr(s):
    b = s.encode()
    return u32(1) + u32(len(b)) + b


def gmlist(vals, ver=0x1F5):
    return u32(ver) + u32(len(vals)) + b"".join(vals)


def gmmap(pairs, ver=0x191):
    return u32(ver) + u32(len(pairs)) + b"".join(k + v for k, v in pairs)


# ---------------------------------------------------------------- protobuf
def pvar(v):
    v &= (1 << 64) - 1
    o = b""
    while True:
        b = v & 0x7F
        v >>= 7
        if v:
            o += bytes([b | 0x80])
        else:
            return o + bytes([b])


def ptag(n, wt):
    return pvar(n << 3 | wt)


def pstr(n, s):
    b = s.encode() if isinstance(s, str) else s
    return ptag(n, 2) + pvar(len(b)) + b


def pint(n, v):
    return ptag(n, 0) + pvar(v)


def pmsg(n, body):
    return ptag(n, 2) + pvar(len(body)) + body


def main(out):
    os.makedirs(out, exist_ok=True)

    def w(name, data):
        open(os.path.join(out, name), "wb").write(data if isinstance(data, bytes) else data.encode())

    d4 = enc(sample(G4, True), G4)
    d3 = enc(sample(G3, False), G3)
    w("godot4_dict.var", d4)
    w("godot4_dict_len.var", frame(d4))
    w("godot3_dict.var", d3)
    w("godot3_dict_len.var", frame(d3))
    w("godot4_types.var", enc({
        "rot": V("v3", (1.0, 2.5, -3.0)), "area": V("rect2", (0.0, 0.0, 64.0, 32.5)), "path": V("npath", (["Player", "Sprite"], ["position"])),
        "names": V("pstr", ["one", "three", "fives"]), "weights": V("pf32", [0.5, 1.5, 2.5]), "blob": V("pbyte", b"\x01\x02\x03\x04\x05"),
        "poly": V("pv2", [(0.0, 1.0), (2.0, 3.0)]), "res": V("obj", ("Resource", [("health", 50), ("label", "crate")])), "nothing": V("nullobj", None),
        "numkeys": {1: "a", 2: "b"}, "nil": None, "neg": -5, "ratio": -0.5}, G4))
    w("godot4_multi.var", frame(enc({"version": 3, "name": "slot one", "when": 1.25}, G4)) + frame(enc(42, G4) ) + frame(enc(["a", "bb", "ccc", 7], G4)))
    w("godot.cfg", '''; Engine configuration file.
; Do not edit by hand.

[player]

name="Aria \\"the\\" Bold"
level=12
health=87.5
alive=true
position=Vector2(10.5, -20)
tint=Color(1, 0.5, 0.25, 1)
tags=["knight", "fire", 3]
scores=PackedInt32Array(10, 20, 30)
stats={
"str": 10,
"dex": 8.5,
"title": "Champion",
"ok": false
}
icon=ExtResource("1_abcde")

[audio]

master_volume=0.8
music=true
bus="Master"
''')
    inv = gmlist([gmreal(3), gmstr("potion"), gmreal(1.5)])
    m = gmmap([(gmstr("coins"), gmreal(250)), (gmstr("name"), gmstr("Bobby")), (gmstr("lives"), gmreal(3)), (gmstr("speed"), gmreal(2.75)),
               (gmstr("items"), gmstr(inv.hex()))])
    w("gm_map.txt", m.hex())
    w("gm_map_upper.txt", m.hex().upper() + "\r\n")
    w("gm_list.txt", gmlist([gmreal(10), gmstr("alpha"), gmreal(-4.5), gmstr("omega")]).hex())
    w("ident_gdec.bin", b"GDEC" + bytes((i * 37 + 11) & 255 for i in range(180)))
    w("gm_ini.ini", '[save]\r\nmap="%s"\r\nlevel=3\r\n[options]\r\nmusic=1\r\nname="Bobby"\r\n' % gmmap([(gmstr("gold"), gmreal(99)), (gmstr("hero"), gmstr("Zed")), (gmstr("hp"), gmreal(40.5))], 0x193).hex())
    j = '{"player":{"name":"Zoe","coins":120,"hp":9.5},"flags":{"intro":true},"slot":2}'
    w("gm_json_b64.txt", base64.b64encode(j.encode()).decode() + "\n")

    inner = pstr(1, "inner text") + pint(2, 300) + pint(3, -1) + pint(4, 1)
    pb = (pstr(1, "hello world") + pint(2, 150) + pmsg(3, inner) + pstr(4, "alpha") + pstr(4, "beta") + pstr(4, "gamma") +
          ptag(5, 5) + struct.pack("<f", 3.5) + ptag(6, 1) + struct.pack("<d", 2.25) + pint(7, -2) +
          pmsg(8, pint(1, 5) + pstr(2, "one")) + pmsg(8, pint(1, 6) + pstr(2, "two")) + pint(9, 1 << 40) + pstr(10, ""))
    w("proto.bin", pb)
    w("proto.bin.gz", gzip.compress(pb, mtime=0))
    w("proto.b64", base64.b64encode(pb).decode() + "\n")


# ---------------------------------------------------------------- a protobuf decoder, to check what the editor wrote
def dvar(b, p):
    x = s = 0
    while True:
        c = b[p]
        p += 1
        x |= (c & 0x7F) << s
        s += 7
        if not c & 0x80:
            return x, p


def pdecode(b, depth=0):
    """-> list of (number, wiretype, value); a length-delimited value is bytes, or a decoded list when it is a message"""
    out, p = [], 0
    while p < len(b):
        t, p = dvar(b, p)
        n, wt = t >> 3, t & 7
        assert n >= 1, "field 0"
        if wt == 0:
            v, p = dvar(b, p)
            if v >= 1 << 63:
                v -= 1 << 64
        elif wt == 1:
            v = struct.unpack("<d", b[p:p + 8])[0]
            p += 8
        elif wt == 5:
            v = struct.unpack("<f", b[p:p + 4])[0]
            p += 4
        elif wt == 2:
            l, p = dvar(b, p)
            assert p + l <= len(b), "length past the end"
            v = b[p:p + l]
            p += l
        else:
            raise AssertionError("wire type %d" % wt)
        out.append((n, wt, v))
    assert p == len(b)
    return out


if __name__ == "__main__":
    main(sys.argv[1])
