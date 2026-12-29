#!/usr/bin/env python3
"""Synthetic Ready or Not (GVAS) and Dragon's Dogma 2 (RE Engine + Lime) saves.

No personal data: every value here is invented. The layouts follow what the
0xFlan's macOS app (0xFlan/ps5-save-editor, ReadyOrNotSave.swift / DD2Save.swift)
parses, and cover every code path that app has (raw structs, struct arrays,
maps, sets, FText names, UTF-16 strings, property GUIDs; RE classes, arrays
with hash tables, skipped byte arrays, strings, structs; Lime 0x10 and 0x18).

usage: make_rondd2_fixtures.py OUTDIR
writes OUTDIR/ron/{CommanderSlot000,MetaGameProfile,LevelStats,Achievements}.sav,
       OUTDIR/ron_fresh/{CommanderSlot000,MetaGameProfile,LevelStats,Achievements}.sav,
       OUTDIR/dd2/data000.bin (deflated, flag 0x18), OUTDIR/dd2/data001Slot.bin
       (plain, flag 0x10), OUTDIR/dd2/data004Slot.bin (second layout)
"""
import hashlib
import os
import random
import struct
import sys
import zlib

# ---------------------------------------------------------------- GVAS writer

def fstr(s):
    if s == "":
        return struct.pack("<i", 0)
    if all(ord(c) < 0x80 for c in s):
        raw = s.encode() + b"\0"
        return struct.pack("<i", len(raw)) + raw
    units = s.encode("utf-16-le") + b"\0\0"
    return struct.pack("<i", -(len(units) // 2)) + units


def prop(name, ptype, body, tag=b"", guid=None):
    out = fstr(name) + fstr(ptype) + struct.pack("<q", len(body)) + tag
    out += (b"\x01" + guid) if guid else b"\x00"
    return out + body


def p_int(name, v, guid=None):
    return prop(name, "IntProperty", struct.pack("<i", v), guid=guid)


def p_i64(name, v):
    return prop(name, "Int64Property", struct.pack("<q", v))


def p_float(name, v):
    return prop(name, "FloatProperty", struct.pack("<f", v))


def p_double(name, v):
    return prop(name, "DoubleProperty", struct.pack("<d", v))


def p_bool(name, v):
    out = fstr(name) + fstr("BoolProperty") + struct.pack("<q", 0) + bytes([1 if v else 0]) + b"\x00"
    return out


def p_str(name, v, ptype="StrProperty"):
    return prop(name, ptype, fstr(v))


def p_enum(name, etype, v):
    return prop(name, "EnumProperty", fstr(v), tag=fstr(etype))


def p_byte(name, v):
    return prop(name, "ByteProperty", bytes([v]), tag=fstr(""))


def p_byte_enum(name, etype, v):
    return prop(name, "ByteProperty", fstr(v), tag=fstr(etype))


def props(*items):
    return b"".join(items) + fstr("None")


def p_struct(name, stype, body_props, guid16=b"\0" * 16):
    return prop(name, "StructProperty", body_props, tag=fstr(stype) + guid16)


def p_raw_struct(name, stype, raw):
    return prop(name, "StructProperty", raw, tag=fstr(stype) + b"\0" * 16)


def p_array(name, inner, count, elements):
    return prop(name, "ArrayProperty", struct.pack("<i", count) + elements, tag=fstr(inner))


def p_str_array(name, inner, values):
    return p_array(name, inner, len(values), b"".join(fstr(v) for v in values))


def p_int_array(name, values):
    return p_array(name, "IntProperty", len(values), b"".join(struct.pack("<i", v) for v in values))


def p_bytes(name, data):
    return prop(name, "ArrayProperty", struct.pack("<i", len(data)) + data, tag=fstr("ByteProperty"))


def p_struct_array(name, stype, elements, inner_name=None):
    body = b"".join(elements)
    if not elements:
        return p_array(name, "StructProperty", 0, b"")
    head = fstr(inner_name or name) + fstr("StructProperty") + struct.pack("<q", len(body)) + fstr(stype) + b"\0" * 16 + b"\x00"
    return p_array(name, "StructProperty", len(elements), head + body)


def p_set(name, inner, values):
    body = struct.pack("<ii", 0, len(values)) + b"".join(fstr(v) for v in values)
    return prop(name, "SetProperty", body, tag=fstr(inner))


def p_map_struct(name, ktype, entries):
    """entries: list of (key_bytes, value_props_bytes)"""
    body = struct.pack("<ii", 0, len(entries)) + b"".join(k + v for k, v in entries)
    return prop(name, "MapProperty", body, tag=fstr(ktype) + fstr("StructProperty"))


def p_map_scalar(name, ktype, vtype, entries):
    body = struct.pack("<ii", 0, len(entries)) + b"".join(k + v for k, v in entries)
    return prop(name, "MapProperty", body, tag=fstr(ktype) + fstr(vtype))


def ftext(source, history=0):
    if history == 0xFF:
        return struct.pack("<I", 2) + b"\xff" + fstr(source)
    return struct.pack("<I", 0) + b"\x00" + fstr("") + fstr("ABCDEF0123456789") + fstr(source)


def p_text(name, source, history=0):
    return prop(name, "TextProperty", ftext(source, history))


def gvas(class_name, body_props, trailer=b"\0\0\0\0"):
    branch = fstr("++UE5+R")  # 12 bytes: the fixed 38-byte header the Swift parser expects
    head = b"GVAS" + struct.pack("<III", 3, 522, 1009) + struct.pack("<HHH", 5, 3, 2) + struct.pack("<I", 0) + branch
    assert len(head) == 38
    customs = [(bytes(range(16)), 7), (bytes(range(16, 32)), 41)]
    head += struct.pack("<II", 3, len(customs)) + b"".join(g + struct.pack("<i", v) for g, v in customs)
    head += fstr(class_name)
    return head + body_props + fstr("None") + trailer


W = "/Game/Blueprints/Items/WeaponsRevised/"
A = "/Game/Blueprints/Items/ArmorRevised/"
T = "/Game/Blueprints/Commander/Traits/"
ATT = "/Game/Blueprints/Items/Attachments/"
GR = "/Game/Blueprints/Items/Grenades/"


def asset(base, name):
    return f"{base}{name}.{name}_C"


def loadout(name, primary, armor, scope, grenades, mirror=False):
    items = [
        p_str("Name", name),
        p_str("CharacterType", "/Game/Blueprints/Characters/SWAT/BP_SWAT_Judge.BP_SWAT_Judge_C", "SoftObjectProperty"),
        p_str("Primary", asset(W, primary), "SoftObjectProperty"),
        p_str("Secondary", asset(W, "Secondary_Glock"), "SoftObjectProperty"),
        p_str("LongTactical", asset(GR, "Device_Shield"), "SoftObjectProperty"),
        p_str("Armor", asset(A, armor), "SoftObjectProperty"),
        p_str("Helmet", asset(A, "Helmet_Ballistic"), "SoftObjectProperty"),
        p_str("Facewear", asset(A, "Facewear_Goggles"), "SoftObjectProperty"),
        p_str("HelmetMount", asset(A, "HelmetMount_NVG"), "SoftObjectProperty"),
        p_str("ArmorMaterial", asset(A, "AM_Ceramic"), "SoftObjectProperty"),
        p_enum("ArmourCoverage", "EArmourCoverage", "EArmourCoverage::Full_Coverage"),
        p_byte_enum("NvgStyle", "ENVGStyle", "ENVGStyle::Green_Phosphor"),
        p_str("PrimaryScope", asset(ATT, scope), "SoftObjectProperty"),
        p_str("PrimaryMuzzle", asset(ATT, "Muzzle_Suppressor"), "SoftObjectProperty"),
        p_str("PrimaryUnderbarrel", asset(ATT, "Null_Underbarrel_Attachment"), "SoftObjectProperty"),
        p_str("PrimaryOverbarrel", asset(ATT, "Overbarrel_Laser"), "SoftObjectProperty"),
        p_str("PrimaryStock", asset(ATT, "Stock_Default"), "SoftObjectProperty"),
        p_str("PrimaryGrip", asset(ATT, "Grip_Angled"), "SoftObjectProperty"),
        p_str("PrimaryIlluminator", asset(ATT, "Illuminator_Flashlight"), "SoftObjectProperty"),
        p_str("PrimaryAmmunition", asset(ATT, "Ammo_JHP"), "SoftObjectProperty"),
        p_str_array("GrenadeSlots", "StrProperty", [asset(GR, g) for g in grenades]),
        p_int("GrenadeSlotsCount", 2),
        p_str_array("TacticalSlots", "ObjectProperty", [asset(GR, "Device_C2"), asset(GR, "Device_Wedge"), ""]),
    ]
    if mirror:
        items = items[:3] + items[5:6]
    return props(*items)


def roster_char(first, last, position, missions, trait, unlocked, years, stress, state=None, utf16=False, history=0):
    items = [
        p_text("FirstName", first, history),
        p_text("LastName", last),
    ]
    if position:
        items.append(p_enum("Position", "ERosterSquadPosition", position))
    items += [
        p_int("MissionsPlayed", missions),
        p_str("Trait", T + f"RT_{trait}.RT_{trait}", "ObjectProperty"),
        p_bool("bTraitUnlocked", unlocked),
        p_int("YearsInSWAT", years),
        p_float("StressLevel", stress),
        p_str("SerialNumber", "SN-%04d" % missions),
    ]
    if state:
        items.append(p_enum("State", "ERosterCharacterState", state))
    return props(*items) + b"\0\0\0\0"


def character_element(blob, idx):
    return props(p_bytes("ObjectBytes", blob), p_int("Index", idx))


def make_commander(fresh=False):
    lo = [
        loadout("Alpha", "Primary_MK18", "Armor_Light_V2", "Scope_EOTech", ["Grenade_Flashbang", "Grenade_Stinger"]),
        loadout("Bravo équipe", "Primary_MCX", "Armor_Heavy_V2", "Null_Scope_Attachment", ["Grenade_CS", "Grenade_Flashbang"]),
    ]
    items = [p_int("CommanderVersion", 7, guid=bytes(range(100, 116)))]
    items.append(p_struct_array("Loadouts", "LoadoutData", lo))
    if not fresh:
        chars = [
            roster_char("Marcus", "Carter", "ERosterSquadPosition::BlueTwo", 19, "MoralOfficer", True, 1, 12.6),
            roster_char("Zoë", "Okafor", "ERosterSquadPosition::RedOne", 4, "Breacher", False, 3, 40.0, state="ERosterCharacterState::Active", history=0xFF),
            roster_char("Lee", "Park", "ERosterSquadPosition::Medic_Spot", 8, "Paramedic", True, 2, 0.0),
            roster_char("Sam", "Reyes", None, 0, "CustomRookie", False, 0, 77.4),
        ]
        roster = props(
            p_bool("bGenerateRoster", False),
            p_struct_array("Characters", "RosterCharacterData", [character_element(c, i) for i, c in enumerate(chars)]),
            p_struct_array("PreviousCharacters", "RosterCharacterData",
                           [character_element(roster_char("Old", "Timer", None, 50, "Veteran", True, 9, 99.0), 0)]),
        )
        items.append(p_struct("RosterSaveData", "RosterSaveData", roster))
        items.append(p_str_array("CompletedLevels", "StrProperty", ["ron_gas_core", "ron_meth_core", "ron_custom_mission_core"]))
        items.append(p_set("ProgressionTags", "NameProperty",
                           ["gas_grade_s", "gas_grade_a", "meth_grade_aplus", "meth_grade_a", "agency_grade_b",
                            "custom_mission_grade_c", "commander_unlock_tier2"]))
    else:
        items.append(p_struct("RosterSaveData", "RosterSaveData", props(p_bool("bGenerateRoster", True))))
    items.append(p_bool("bHasUpgradedForDLC3", True))
    items.append(p_raw_struct("LastPlayed", "DateTime", struct.pack("<q", 638700000000000000)))
    items.append(p_raw_struct("ProfileGuid", "Guid", bytes(range(48, 64))))
    items.append(p_i64("PlayTimeTicks", 123456789012))
    items.append(p_double("Reputation", 0.25))
    items.append(p_byte("Difficulty", 2))
    # A struct whose body is not a property list: the parser keeps it raw.
    items.append(p_raw_struct("Blob", "CustomBlob", b"\x01\x02\x03\x04\x05"))
    items.append(p_map_scalar("Counters", "NameProperty", "IntProperty",
                              [(fstr("kills"), struct.pack("<i", 3)), (fstr("arrests"), struct.pack("<i", 11))]))
    items.append(p_map_scalar("Unlocks", "SoftObjectProperty", "BoolProperty",
                              [(fstr("/Game/A.A") + fstr("A") + fstr(""), b"\x01")]))
    items.append(prop("MysteryProp", "WeirdProperty", b"\xde\xad\xbe\xef"))
    return gvas("/Script/ReadyOrNot.CommanderProfile", b"".join(items))


def make_meta(fresh=False):
    items = [
        p_bool("bHasCompletedTutorial", not fresh),
        p_bool("bHasShownCommanderPopup", True),
        p_struct_array("Loadouts", "LoadoutData",
                       [loadout("Quick", "Primary_MK18", "Armor_Light_V2", "Scope_EOTech", ["Grenade_Flashbang"], mirror=True)]),
        p_map_struct("LoadoutPresetMap", "StrProperty",
                     [(fstr("Preset1"), props(p_str("Primary", asset(W, "Primary_MK18")), p_int("Slot", 1)))]),
    ]
    if not fresh:
        items.append(p_str_array("CompletedLevels", "StrProperty", ["ron_gas_core", "ron_streamer_core"]))
        items.append(p_array("ProgressionTags", "NameProperty", 2, fstr("streamer_grade_d") + fstr("GAS_GRADE_A")))
    return gvas("/Script/ReadyOrNot.MetaGameProfile", b"".join(items))


def stat_entry(key, rating, time, clears):
    return (fstr(key), props(p_float("BestRating", rating), p_float("BestTime", time), p_int("TimesCompleted", clears)))


def make_levelstats(fresh=False):
    entries = [] if fresh else [
        stat_entry("ron_gas_barricadedsuspects_core", 1.0, 234.0, 3),
        stat_entry("ron_meth_barricadedsuspects_core", 0.87, 410.4, 1),
        stat_entry("ron_custom_mission_barricadedsuspects_core", 0.5, 99.5, 2),
        stat_entry("ron_hidden_raid_core", 0.25, 1000.0, 7),
    ]
    return gvas("/Script/ReadyOrNot.ReadyOrNotMultiplayerProfile",
                p_map_struct("LevelStats", "StrProperty", entries) + p_int("StatsVersion", 2))


def make_achievements(fresh=False):
    ach = [] if fresh else ["EAchievement::PINE_PAINBRINGER", "EAchievement::FIRST_ARREST", "EAchievement::NEW_DLC_THING"]
    traits = [] if fresh else ["Veteran", "SBAGS", "NightOwl"]
    return gvas("/Script/ReadyOrNot.LocalAchievements",
                p_str_array("Achievements", "EnumProperty", ach) + p_str_array("UnlockedTraits", "NameProperty", traits))


# ---------------------------------------------------------------- RE Engine writer

def murmur3(data, seed=0xFFFFFFFF):
    c1, c2 = 0xCC9E2D51, 0x1B873593
    h = seed
    n = len(data) // 4
    for i in range(n):
        k = struct.unpack_from("<I", data, i * 4)[0]
        k = (k * c1) & 0xFFFFFFFF
        k = ((k << 15) | (k >> 17)) & 0xFFFFFFFF
        k = (k * c2) & 0xFFFFFFFF
        h ^= k
        h = ((h << 13) | (h >> 19)) & 0xFFFFFFFF
        h = (h * 5 + 0xE6546B64) & 0xFFFFFFFF
    tail = data[n * 4:]
    if tail:
        k = 0
        for i, b in enumerate(tail):
            k |= b << (8 * i)
        k = (k * c1) & 0xFFFFFFFF
        k = ((k << 15) | (k >> 17)) & 0xFFFFFFFF
        k = (k * c2) & 0xFFFFFFFF
        h ^= k
    h ^= len(data)
    h ^= h >> 16
    h = (h * 0x85EBCA6B) & 0xFFFFFFFF
    h ^= h >> 13
    h = (h * 0xC2B2AE35) & 0xFFFFFFFF
    h ^= h >> 16
    return h


def nh(name):
    return murmur3(name.encode())


class RE:
    """Emits the RE Engine tree the way the Swift REEParser reads it (base offset 16)."""

    def __init__(self):
        self.b = bytearray()

    def u32(self, v):
        self.b += struct.pack("<I", v & 0xFFFFFFFF)

    def align(self, a):
        while len(self.b) % a:
            self.b.append(0)

    def align_value(self, size):
        if size > 1:
            while (len(self.b) + 16) % size:
                self.b.append(0)

    # values -------------------------------------------------
    def number(self, t, size, v):
        self.align_value(size)
        if t == 11:
            self.b += struct.pack("<f", v)
        elif t == 12:
            self.b += struct.pack("<d", v)
        elif t == 2:
            self.b += bytes([1 if v else 0])
        else:
            self.b += (v & ((1 << (8 * size)) - 1)).to_bytes(size, "little")

    def string(self, s):
        self.align(4)
        units = s.encode("utf-16-le") + b"\0\0"
        self.u32(len(units) // 2)
        self.b += units

    def value(self, t, v, size=4):
        if t == 17:
            self.klass(v)
        elif t == -1:
            self.array(*v)
        elif t == 15:
            self.string(v)
        elif t == 16:
            self.align(4)
            self.u32(len(v))
            self.align_value(len(v))
            self.b += v
        else:
            self.align(4)
            self.u32(size)
            self.number(t, size, v)

    def klass(self, fields):
        self.u32(len(fields))
        self.u32(0xABCD)
        for f in fields:
            name, t, v = f[0], f[1], f[2]
            size = f[3] if len(f) > 3 else 4
            self.u32(nh(name) if not name.startswith("#") else int(name[1:], 16))
            self.u32(t)
            self.value(t, v, size)
            self.align(4)

    def array(self, member, size, elems, is_class=False, hashed=False):
        self.align(4)
        self.u32(member)
        self.u32(size)
        self.u32(len(elems))
        self.u32(1 if is_class else 0)
        if is_class and hashed:
            self.b += b"\xee\xff\xee\xff" + b"".join(struct.pack("<I", 0x1000 + i) for i in range(len(elems)))
        if not is_class and size == 1 and member in (3, 4) and len(elems) > 4096:
            self.b += bytes(elems)
            self.align(4)
            return
        for e in elems:
            if is_class:
                self.klass(e)
            elif member == 15:
                self.string(e)
            elif member == 16:
                self.align_value(size)
                self.b += e
            else:
                self.number(member, size, e)
        self.align(4)


def i32(name, v):
    return (name, 7, v, 4)


def u32f(name, v):
    return (name, 8, v, 4)


def i16(name, v):
    return (name, 5, v, 2)


def boolf(name, v):
    return (name, 2, v, 1)


def f32(name, v):
    return (name, 11, v, 4)


def arr_cls(name, elems, hashed=False):
    return (name, -1, (17, 0, elems, True, hashed))


def arr_num(name, member, size, values):
    return (name, -1, (member, size, values, False))


def cls(name, fields):
    return (name, 17, fields)


def character_contexts(name_ctx, job, level, exp, hp, skills_ctx, abil_ctx, names, arisen_name=None, seed=0):
    rnd = random.Random(seed)
    ctx = {}
    if arisen_name is not None:
        ctx[3] = [("Name", 15, arisen_name), ("UniqueID", 10, 0x1122334455667788 + seed, 8)]
    for i, n in enumerate(names):
        ctx.setdefault(name_ctx + i, []).append(("_Name", 15, n))
    ctx[7] = [i32("CurrentJob", job), arr_num("CulmativeExp", 7, 4, [rnd.randint(0, 90000) for _ in range(11)]),
              i32("ConsumableExp", 1500 + seed)]
    ctx[8] = [i32("_Level", level), i32("_Exp", exp), ("#5eed0001", 12, 3.25, 8)]
    ctx[13] = [cls("_IncreaseParams", [i32("_HitPoint", hp), i32("_Stamina", hp + 50), i32("_Attack", 120), i32("_Defence", 99),
                                        i32("_MagicAttack", 80), i32("_MagicDefence", 70), i32("_Weight", 12), i32("_Blow", 5)]),
               arr_num("HitPoints", 11, 4, [float(hp) + 0.4, 0.0]), f32("ReducedMaxHp", float(hp) + 0.6),
               f32("OriginalMaxHp", float(hp) + 10.0)]
    ctx[skills_ctx] = [arr_cls("EquipedSkills", [[arr_num("Skills", 7, 4, [rnd.randint(1, 80) for _ in range(4)])] for _ in range(11)])]
    ctx[abil_ctx] = [arr_cls("EquipedAbilities", [[arr_num("Abilities", 7, 4, [rnd.randint(1, 40) for _ in range(3)])] for _ in range(11)])]
    ctx[20] = [arr_cls("EnableNormalSkills", [[("NormalSkillID", 7, i, 4), boolf("IsEnable", i % 3 == 0), boolf("IsViewedNew", False)] for i in range(9)]),
               arr_cls("EnabledCustomSkills", [[("CustomSkillID", 7, i, 4), boolf("IsEnable", i % 2 == 0)] for i in range(7)], hashed=True),
               arr_cls("EnableAbilities", [[("AbilityID", 7, i, 4), boolf("IsEnable", False)] for i in range(5)])]
    n = max(ctx) + 1
    return [ctx.get(i, [i32("#00c0ffee", i)]) for i in range(n)]


def make_dd2_tree(variant=0):
    rnd = random.Random(1234 + variant)
    items = []
    for i in range(70):
        items.append([i32("_ItemId", 100 + i * 3), i16("_Num", (i * 7) % 13), i32("_StorageId", i % 3), boolf("_IsEquipped", i % 5 == 0)])
    records = [
        [arr_cls("Contexts", [[i32("#0badf00d", 1), ("#77770000", 16, bytes(range(16)))]])],
        [arr_cls("Contexts", character_contexts(1, 0, 5, 300, 10, 12, 11, ["CAPCOM", "Hired"], seed=1))],
        [arr_cls("Contexts", character_contexts(30, 5 if variant == 0 else 2, 23, 44444, 650, 5, 6, [], arisen_name="Flan" if variant == 0 else "フラン", seed=2))],
        [arr_cls("Contexts", character_contexts(1, 1, 8, 900, 20, 14, 15, ["Other"], seed=3))],
        [arr_cls("Contexts", character_contexts(58, 3, 15, 5000, 70, 25, 26, ["Flan" if variant == 0 else "フラン", "Lea"], seed=4))],
    ]
    save1 = [
        cls("MoneySave", [i32("_Gold", 36617 + variant), i32("_Rim", 656), u32f("#12340000", 7)]),
        arr_cls("ItemStorageSaves", items),
        cls("DBSaveData", [arr_cls("Records", records), arr_num("#feed0000", 15, 0, ["alpha", "ßéta"])]),
        arr_num("#b10b0000", 4, 1, [rnd.randrange(256) for _ in range(6000)]),
        ("#d0d0d0d0", 10, 0xFFFFFFFF00000001, 8),
    ]
    tree = [arr_cls("GameSaveDataList", [[i32("#0000beef", 1)], save1]),
            ("#cafe0001", 15, "SaveSlot"), i32("#cafe0002", 3)]
    re = RE()
    re.u32(0x5A5A0001)
    re.klass(tree)
    return bytes(re.b)


# ---------------------------------------------------------------- Lime (Dragon's Dogma 2 PS5 container)

P = int.from_bytes(bytes.fromhex("f33b6fb972a0b72515e45c391829e182ad8a9bdc0a64d3444d79c810ab863717"), "little")
SAVE_KEY = 11957868291195786822
BLOCK, DATA, BANK, FOOTER, HEADER = 0x1220, 4096, 512, 0x8C, 16

SBOX = [0] * 256


def _init_sbox():
    p = q = 1
    while True:
        p = p ^ ((p << 1) & 0xFF) ^ (0x1B if p & 0x80 else 0)
        q ^= q << 1
        q ^= q << 2
        q ^= q << 4
        q &= 0xFF
        if q & 0x80:
            q ^= 0x09
        x = q ^ ((q << 1) | (q >> 7)) ^ ((q << 2) | (q >> 6)) ^ ((q << 3) | (q >> 5)) ^ ((q << 4) | (q >> 4))
        SBOX[p] = (x ^ 0x63) & 0xFF
        if p == 1:
            break
    SBOX[0] = 0x63


_init_sbox()


def _xt(a):
    return ((a << 1) ^ 0x1B) & 0xFF if a & 0x80 else a << 1


def aes128_encrypt_block(key, block):
    rk = list(key)
    rcon = 1
    for i in range(4, 44):
        t = rk[(i - 1) * 4:i * 4]
        if i % 4 == 0:
            t = [SBOX[t[1]] ^ rcon, SBOX[t[2]], SBOX[t[3]], SBOX[t[0]]]
            rcon = _xt(rcon)
        rk += [rk[(i - 4) * 4 + j] ^ t[j] for j in range(4)]
    s = [block[i] ^ rk[i] for i in range(16)]
    for rnd in range(1, 11):
        s = [SBOX[x] for x in s]
        s = [s[(i + 4 * (i % 4)) % 16] for i in range(16)]  # ShiftRows (column-major state)
        if rnd != 10:
            ns = []
            for c in range(4):
                a = s[c * 4:c * 4 + 4]
                ns += [_xt(a[0]) ^ _xt(a[1]) ^ a[1] ^ a[2] ^ a[3],
                       a[0] ^ _xt(a[1]) ^ _xt(a[2]) ^ a[2] ^ a[3],
                       a[0] ^ a[1] ^ _xt(a[2]) ^ _xt(a[3]) ^ a[3],
                       _xt(a[0]) ^ a[0] ^ a[1] ^ a[2] ^ _xt(a[3])]
            s = ns
        s = [s[i] ^ rk[rnd * 16 + i] for i in range(16)]
    return bytes(s)


assert aes128_encrypt_block(bytes.fromhex("000102030405060708090a0b0c0d0e0f"),
                            bytes.fromhex("00112233445566778899aabbccddeeff")).hex() == "69c4e0d86a7b0430d8cdb78070b4c55a"


def aes_ofb(data, key, iv):
    out = bytearray()
    fb = iv
    for off in range(0, len(data), 16):
        fb = aes128_encrypt_block(key, fb)
        out += bytes(a ^ b for a, b in zip(data[off:off + 16], fb))
    return bytes(out)


def wrap_key_bank(rnd, key_iv):
    u = (~SAVE_KEY) & 0xFFFFFFFFFFFFFFFF
    bank = b""
    for i in range(4):
        k = int.from_bytes(key_iv[i * 8:i * 8 + 8], "little")
        while True:
            x0 = rnd.getrandbits(512)
            x = pow(x0 % P, u, P)
            if x:
                break
        ct = k * x + rnd.randrange(x)
        bank += x0.to_bytes(64, "little") + ct.to_bytes(64, "little")
    return bank


def lime_encrypt(plain, flag, seed):
    rnd = random.Random(seed)
    segs = max(1, (len(plain) + DATA - 1) // DATA)
    out = bytearray(b"DSSS" + struct.pack("<II", 2, flag) + struct.pack("<I", 0x0102))
    for i in range(segs):
        key_iv = bytes(rnd.randrange(256) for _ in range(32))
        block = plain[i * DATA:(i + 1) * DATA]
        block = block + b"\0" * (DATA - len(block))
        out += wrap_key_bank(rnd, key_iv)
        out += aes_ofb(block, key_iv[:16], key_iv[16:])
        out += hashlib.sha3_256(block).digest()
    footer = bytearray(bytes(rnd.randrange(256) for _ in range(FOOTER)))
    footer[0x80:0x88] = struct.pack("<Q", len(plain))
    out += footer
    out[-4:] = struct.pack("<I", murmur3(bytes(out[:-4])))
    return bytes(out)


def deflate_wrap(raw):
    co = zlib.compressobj(6, zlib.DEFLATED, -15)
    comp = co.compress(raw) + co.flush()
    return struct.pack("<QIIQ", len(comp) + 0x10, 1, len(comp), len(raw)) + comp


def main():
    out = sys.argv[1]
    for sub, fresh in (("ron", False), ("ron_fresh", True)):
        d = os.path.join(out, sub)
        os.makedirs(d, exist_ok=True)
        for name, fn in (("CommanderSlot000", make_commander), ("MetaGameProfile", make_meta),
                         ("LevelStats", make_levelstats), ("Achievements", make_achievements)):
            with open(os.path.join(d, name + ".sav"), "wb") as f:
                f.write(fn(fresh))
    d = os.path.join(out, "dd2")
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "data000.bin"), "wb") as f:
        f.write(lime_encrypt(deflate_wrap(make_dd2_tree(0)), 0x18, 7))
    with open(os.path.join(d, "data001Slot.bin"), "wb") as f:
        f.write(lime_encrypt(make_dd2_tree(0), 0x10, 8))
    with open(os.path.join(d, "data004Slot.bin"), "wb") as f:
        f.write(lime_encrypt(deflate_wrap(make_dd2_tree(1)), 0x18, 9))


if __name__ == "__main__":
    main()
