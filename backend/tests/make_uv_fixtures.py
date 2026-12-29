#!/usr/bin/env python3
"""Synthetic saves for the universal editor's tests (no personal data: every value is invented).

    python3 make_uv_fixtures.py OUTDIR

Writes one file per layout the universal editor reads: Unreal GVAS in the UE 5.4 tag layout (complete type names,
flags byte, bool in the flags, arrays of structs without an inner tag, a name-keyed map, a native Vector) and in the
UE 4.27 layout with a long branch name; JSON wrapped in base64, in gzip inside base64, with comments and trailing
commas; XML with attributes and repeated elements; an Apple plist; a Lua-style table; an INI file with quoted
strings; and a binary file nothing reads.
"""
import base64
import gzip
import json
import os
import struct
import sys


def fstr(s):
    if s == "":
        return struct.pack("<i", 0)
    if all(ord(c) < 0x80 for c in s):
        b = s.encode() + b"\0"
        return struct.pack("<i", len(b)) + b
    u = s.encode("utf-16-le") + b"\0\0"
    return struct.pack("<i", -(len(u) // 2)) + u


# ---------------------------------------------------------------- UE 5.4
def tn(name, *params):
    out = fstr(name) + struct.pack("<i", len(params))
    for p in params:
        out += p
    return out


def p54(name, typename, payload, flags=0):
    return fstr(name) + typename + struct.pack("<i", len(payload)) + bytes([flags]) + payload


def props54(items):
    return b"".join(items) + fstr("None")


def gvas54(cls, body):
    h = b"GVAS" + struct.pack("<iii", 3, 522, 1012) + struct.pack("<HHHI", 5, 4, 4, 33043543) + fstr("++UE5+Release-5.4")
    h += struct.pack("<ii", 3, 1) + bytes(range(16)) + struct.pack("<i", 7) + fstr(cls)
    return h + body + struct.pack("<i", 0)


def ue54():
    item = lambda iid, count, dur: props54([
        p54("ItemId", tn("NameProperty"), fstr(iid)),
        p54("Count", tn("IntProperty"), struct.pack("<i", count)),
        p54("Durability", tn("FloatProperty"), struct.pack("<f", dur)),
    ])
    inv = struct.pack("<i", 3) + item("BP_HealthPotion_C", 5, 1.0) + item("ITEM_IRON_ORE", 42, 0.5) + item("Arrow", 120, 1.0)
    stats = props54([
        p54("Strength", tn("IntProperty"), struct.pack("<i", 14)),
        p54("Agility", tn("IntProperty"), struct.pack("<i", 9)),
        p54("MaxHealth", tn("FloatProperty"), struct.pack("<f", 250.0)),
    ])
    cur = struct.pack("<ii", 0, 2) + fstr("Gold") + struct.pack("<i", 15000) + fstr("Gems") + struct.pack("<i", 35)
    body = props54([
        p54("PlayerName", tn("StrProperty"), fstr("Ayla")),
        p54("Level", tn("IntProperty"), struct.pack("<i", 27)),
        p54("Experience", tn("Int64Property"), struct.pack("<q", 1234567)),
        p54("bHardMode", tn("BoolProperty"), b"", flags=0x10),
        p54("bTutorialDone", tn("BoolProperty"), b"", flags=0x00),
        p54("Stats", tn("StructProperty", tn("PlayerStats", tn("/Script/MyGame"))), stats),
        p54("Inventory", tn("ArrayProperty", tn("StructProperty", tn("InventoryItem", tn("/Script/MyGame")))), inv),
        p54("Currencies", tn("MapProperty", tn("NameProperty"), tn("IntProperty")), cur),
        p54("Location", tn("StructProperty", tn("Vector", tn("/Script/CoreUObject"))), struct.pack("<ddd", 100.5, -20.0, 3.25), flags=0x08),
        p54("PlaytimeSeconds", tn("DoubleProperty"), struct.pack("<d", 5400.5)),
        p54("Difficulty", tn("EnumProperty", tn("EDifficulty", tn("/Script/MyGame")), tn("ByteProperty")), fstr("EDifficulty::Hard")),
        p54("UnlockedZones", tn("ArrayProperty", tn("BoolProperty")), struct.pack("<i", 4) + b"\x01\x01\x00\x01"),
    ])
    return gvas54("/Script/MyGame.MySaveGame", body)


# ---------------------------------------------------------------- UE 4.27
def p4(name, ptype, payload, tag=b""):
    return fstr(name) + fstr(ptype) + struct.pack("<ii", len(payload), 0) + tag + b"\x00" + payload


def ue427():
    elem = lambda name, rank: (p4("CharName", "StrProperty", fstr(name)) + p4("Rank", "IntProperty", struct.pack("<i", rank)) +
                               p4("bRecruited", "BoolProperty", b"", tag=b"\x01") + fstr("None"))
    els = elem("Viktor", 3) + elem("Mira", 5)
    inner = fstr("Squad") + fstr("StructProperty") + struct.pack("<ii", len(els), 0) + fstr("SquadMember") + b"\0" * 16 + b"\x00"
    arr = struct.pack("<i", 2) + inner + els
    body = (p4("Credits", "IntProperty", struct.pack("<i", 88000)) +
            p4("Squad", "ArrayProperty", arr, tag=fstr("StructProperty")) +
            p4("Fuel", "FloatProperty", struct.pack("<f", 64.5)) +
            p4("bIronman", "BoolProperty", b"", tag=b"\x00") +
            p4("Day", "ByteProperty", b"\x07", tag=fstr("None")) +
            fstr("None"))
    h = b"GVAS" + struct.pack("<ii", 2, 522) + struct.pack("<HHHI", 4, 27, 2, 18319896) + fstr("++UE4+Release-4.27")
    h += struct.pack("<ii", 3, 0) + fstr("/Script/Colony.ColonySave")
    return h + body + struct.pack("<i", 0)


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    w = lambda name, data: open(os.path.join(out, name), "wb").write(data if isinstance(data, bytes) else data.encode())
    w("SaveSlot_54.sav", ue54())
    w("Colony_427.sav", ue427())
    js = json.dumps({"coins": 4200, "unlockedSkins": [True, False, True], "settings": {"musicVolume": 0.6, "invertY": False},
                     "player": {"name": "Rook", "hp": 75, "maxHp": 100}})
    w("progress.b64", base64.b64encode(js.encode()).decode())
    w("cloud.sav", base64.b64encode(gzip.compress(json.dumps({"gems": 12, "stage": 31, "boosters": {"bomb": 3, "shuffle": 1}}).encode(), mtime=0)).decode() + "\n")
    w("prefs.json", '{\n  // written by the game\n  "lastLevel": 12,\n  "bestTimes": [61.5, 88.25,],\n  "muted": false,\n}\n')
    w("world.xml", '<?xml version="1.0" encoding="utf-8"?>\n<SaveData version="3">\n  <Player name="Juno" gold="520" level="8">\n'
                   '    <Health>90</Health>\n    <Mana>40.5</Mana>\n  </Player>\n  <Item id="sword" qty="1"/>\n  <Item id="potion" qty="6"/>\n'
                   '  <Flags><Flag key="metKing">true</Flag><Flag key="bridgeOpen">false</Flag></Flags>\n</SaveData>\n')
    w("Settings.plist", '<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">\n'
                        '<plist version="1.0">\n<dict>\n\t<key>HighScore</key>\n\t<integer>98210</integer>\n\t<key>Brightness</key>\n\t<real>0.75</real>\n'
                        '\t<key>PlayerName</key>\n\t<string>Nova</string>\n\t<key>Vibration</key>\n\t<true/>\n</dict>\n</plist>\n')
    w("save.lua", 'return {\n    money = 1500,\n    ["day"] = 12,\n    hardcore = false,\n    hero = "Brin",\n}\n')
    w("options.ini", '; options\n[Video]\nFOV=90\nVSync=True\n[Player]\nName="Kestrel"\nCoins = 300\n')
    w("random.bin", bytes((i * 7919 + 13) % 251 for i in range(4096)))
    print("wrote fixtures to", out)


if __name__ == "__main__":
    main()
