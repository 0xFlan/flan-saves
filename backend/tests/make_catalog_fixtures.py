#!/usr/bin/env python3
"""Synthetic game files and saves for the game item lists (ue_pak.c, ue_catalog.c, the universal editor's choices).
Every name is invented; nothing comes from a real game.

    python3 make_catalog_fixtures.py OUTDIR

OUTDIR/paks/        pak v11 (mount "../../../", encoded entries + full directory index), pak v11 mounted at a
                    content folder, pak v8 (plain index), an IoStore container v8 (indexed, signed), an encrypted
                    IoStore container (skipped), the global container (no directory index)
OUTDIR/expected.txt the package paths a "catalog 2" of those files must hold (sorted)
OUTDIR/refs/        an Unreal 5.4 save and an Unreal 4.27 save that name game items (object paths, soft paths of
                    three strings and of two strings, arrays of them)
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from make_uv_fixtures import fstr, tn, p54, props54, gvas54, p4  # noqa: E402

PAK_MAGIC = 0x5A6F12E1


# ---------------------------------------------------------------- paks
def pak_entry_record(offset, size, version):
    """FPakEntry as written in front of a file's data (and in a v8 index): offset, size, size, method, SHA-1, flags,
    block size."""
    out = struct.pack("<QQQI", offset, size, size, 0)
    if version <= 1:
        out += struct.pack("<Q", 0)
    out += b"\0" * 20
    if version >= 3:
        out += b"\0" + struct.pack("<I", 0)
    return out


def footer(version, ioff, isz, encrypted=False):
    return b"\0" * 16 + bytes([1 if encrypted else 0]) + struct.pack("<IIQQ", PAK_MAGIC, version, ioff, isz) + b"\0" * 20 + b"\0" * 160


def asset_bytes(name, blueprint):
    body = b"\xc1\x83\x2a\x9e" + b"\0" * 28 + name.encode() + b"\0"
    if blueprint:
        body += b"/Script/Engine\0BlueprintGeneratedClass\0"
    return body + b"\0" * 32


def pak_v11(path, mount, files):
    """files: [(path relative to the mount point, data)]; written with encoded entries and a full directory index."""
    data = b""
    offsets = []
    for rel, blob in files:
        off = len(data)
        data += pak_entry_record(off, len(blob), 11) + blob
        offsets.append((off, len(blob)))
    enc = b""
    enc_at = []
    for off, size in offsets:
        enc_at.append(len(enc))
        # offset, sizes as 32-bit values; no compression, no blocks
        enc += struct.pack("<III", (1 << 31) | (1 << 30) | (1 << 29), off, size)
    dirs = {}
    for i, (rel, _) in enumerate(files):
        d, _, f = rel.rpartition("/")
        dirs.setdefault("/" + (d + "/" if d else ""), []).append((f, enc_at[i]))
    fdi = struct.pack("<i", len(dirs))
    for d, fl in dirs.items():
        fdi += fstr(d) + struct.pack("<i", len(fl))
        for f, at in fl:
            fdi += fstr(f) + struct.pack("<i", at)
    fdi_off = len(data)
    data += fdi
    idx = fstr(mount) + struct.pack("<i", len(files)) + struct.pack("<Q", 0x1234)
    idx += struct.pack("<I", 0)                                         # no path hash index
    idx += struct.pack("<I", 1) + struct.pack("<QQ", fdi_off, len(fdi)) + b"\0" * 20
    idx += struct.pack("<i", len(enc)) + enc + struct.pack("<i", 0)
    ioff = len(data)
    data += idx + footer(11, ioff, len(idx))
    open(path, "wb").write(data)


def pak_v8(path, mount, files):
    data = b""
    index_entries = b""
    for rel, blob in files:
        off = len(data)
        data += pak_entry_record(off, len(blob), 8) + blob
        index_entries += fstr(rel) + pak_entry_record(off, len(blob), 8)
    idx = fstr(mount) + struct.pack("<i", len(files)) + index_entries
    ioff = len(data)
    data += idx + footer(8, ioff, len(idx))
    open(path, "wb").write(data)


# ---------------------------------------------------------------- IoStore
def utoc(path, mount, files, flags=0x08, version=8, signed=False, entries=3, blocks=4, seeds=2, nophash=1):
    """A table of contents with a directory index over files (paths relative to the mount point)."""
    names = []

    def name_id(s):
        if s not in names:
            names.append(s)
        return names.index(s)

    NONE = 0xFFFFFFFF
    dirs = [[NONE, NONE, NONE, NONE]]          # name, first child, next sibling, first file
    fents = []                                 # name, next file, user data
    children = {0: {}}
    for i, rel in enumerate(files):
        parts = rel.split("/")
        d = 0
        for comp in parts[:-1]:
            if comp not in children[d]:
                nd = len(dirs)
                dirs.append([name_id(comp), NONE, NONE, NONE])
                children[nd] = {}
                # put it at the front of the parent's children
                dirs[nd][2] = dirs[d][1]
                dirs[d][1] = nd
                children[d][comp] = nd
            d = children[d][comp]
        fi = len(fents)
        fents.append([name_id(parts[-1]), dirs[d][3], i])
        dirs[d][3] = fi
    di = fstr(mount) + struct.pack("<i", len(dirs)) + b"".join(struct.pack("<IIII", *x) for x in dirs)
    di += struct.pack("<i", len(fents)) + b"".join(struct.pack("<III", *x) for x in fents)
    di += struct.pack("<i", len(names)) + b"".join(fstr(n) for n in names)
    if signed:
        flags |= 0x04
    hdr = b"-==--==--==--==-" + bytes([version, 0]) + struct.pack("<H", 0)
    hdr += struct.pack("<IIIIIIII", 144, entries, blocks, 12, 1, 32, 65536, len(di))
    hdr += struct.pack("<I", 1) + struct.pack("<Q", 0xABCDEF) + b"\0" * 16 + bytes([flags, 0]) + struct.pack("<H", 0)
    hdr += struct.pack("<I", seeds) + struct.pack("<Q", 0xFFFFFFFFFFFFFFFF) + struct.pack("<II", nophash, 0) + b"\0" * 40
    assert len(hdr) == 144
    body = b"\x11" * (entries * 12) + b"\x22" * (entries * 10)
    if version >= 5:
        body += b"\x33" * ((seeds + nophash) * 4)
    elif version >= 4:
        body += b"\x33" * (seeds * 4)
    body += b"\x44" * (blocks * 12) + b"Oodle".ljust(32, b"\0")
    if signed:
        body += struct.pack("<i", 20) + b"\x55" * 40 + b"\x66" * (blocks * 20)
    body += di + b"\x77" * 64                                           # chunk metas after it
    open(path, "wb").write(hdr + body)


def main():
    out = sys.argv[1]
    paks = os.path.join(out, "paks")
    refs = os.path.join(out, "refs")
    os.makedirs(paks, exist_ok=True)
    os.makedirs(refs, exist_ok=True)
    W = "Blueprints/Items/Weapons/"
    pak_v11(os.path.join(paks, "pakchunk0-ps5.pak"), "../../../", [
        ("MyGame/Content/" + W + "BP_Rifle_AK.uasset", asset_bytes("BP_Rifle_AK", True)),
        ("MyGame/Content/" + W + "BP_Rifle_AK.uexp", b"\0" * 16),
        ("MyGame/Content/" + W + "BP_Rifle_M4.uasset", asset_bytes("BP_Rifle_M4", True)),
        ("MyGame/Content/" + W + "Textures/T_Rifle_AK_D.uasset", asset_bytes("T_Rifle_AK_D", False)),
        ("MyGame/Content/" + W + "SM_Rifle_AK.uasset", asset_bytes("SM_Rifle_AK", False)),
        ("MyGame/Content/Maps/Harbor.umap", b"\0" * 40),
        ("MyGame/Plugins/Holiday/Content/Items/BP_Rifle_Snow.uasset", asset_bytes("BP_Rifle_Snow", True)),
        ("Engine/Content/EngineMaterials/M_Default.uasset", b"\0" * 40),
        ("MyGame/Config/DefaultGame.ini", b"[x]\n"),
    ])
    pak_v11(os.path.join(paks, "pakchunk1-ps5.pak"), "../../../MyGame/Content/", [
        (W + "BP_Shotgun_870.uasset", asset_bytes("BP_Shotgun_870", True)),
        ("Characters/Outfits/DA_Outfit_Desert.uasset", asset_bytes("DA_Outfit_Desert", False)),
        ("UI/WBP_Inventory.uasset", asset_bytes("WBP_Inventory", True)),
    ])
    pak_v8(os.path.join(paks, "pakchunk2-ps5.pak"), "../../../", [
        ("MyGame/Content/Characters/Outfits/DA_Outfit_Urban.uasset", asset_bytes("DA_Outfit_Urban", False)),
        ("MyGame/Content/Characters/Outfits/DA_Outfit_Arctic.uasset", asset_bytes("DA_Outfit_Arctic", False)),
        ("MyGame/Content/Audio/SW_Gunshot.uasset", b"\0" * 40),
    ])
    utoc(os.path.join(paks, "pakchunk3-ps5.utoc"), "../../../", [
        "MyGame/Content/" + W + "BP_Pistol_G17.uasset",
        "MyGame/Content/" + W + "BP_Pistol_G17.ubulk",
        "MyGame/Content/" + W + "BP_SMG_MP5.uasset",
        "MyGame/Content/Maps/Mall.umap",
        "MyGame/Content/Maps/Mall_BuiltData.uasset",
        "MyGame/Content/Characters/Heroes/DA_Hero_Kestrel.uasset",
        "MyGame/Content/Characters/Heroes/DA_Hero_Juno.uasset",
        "MyGame/Content/Characters/Heroes/Materials/MI_Juno_Skin.uasset",
        "MyGame/Content/__ExternalActors__/Maps/Mall/A/0B/XYZ.uasset",
    ], signed=True)
    open(os.path.join(paks, "pakchunk3-ps5.ucas"), "wb").write(b"\0" * 64)
    utoc(os.path.join(paks, "pakchunk4-ps5.utoc"), "../../../", ["MyGame/Content/Secret/BP_Hidden.uasset"], flags=0x08 | 0x02)
    utoc(os.path.join(paks, "global.utoc"), "../../../", ["x"], flags=0x00, version=4)
    utoc(os.path.join(paks, "pakchunk5-ps5.utoc"), "../../../", ["MyGame/Content/Characters/Heroes/DA_Hero_Rook.uasset"], version=4, seeds=3)
    expected = sorted([
        "/Game/Blueprints/Items/Weapons/BP_Rifle_AK", "/Game/Blueprints/Items/Weapons/BP_Rifle_M4", "/Game/Maps/Harbor",
        "/Holiday/Items/BP_Rifle_Snow", "/Game/Blueprints/Items/Weapons/BP_Shotgun_870",
        "/Game/Characters/Outfits/DA_Outfit_Desert", "/Game/Characters/Outfits/DA_Outfit_Urban",
        "/Game/Characters/Outfits/DA_Outfit_Arctic", "/Game/Blueprints/Items/Weapons/BP_Pistol_G17",
        "/Game/Blueprints/Items/Weapons/BP_SMG_MP5", "/Game/Maps/Mall", "/Game/Maps/Mall_BuiltData",
        "/Game/Characters/Heroes/DA_Hero_Kestrel", "/Game/Characters/Heroes/DA_Hero_Juno", "/Game/Characters/Heroes/DA_Hero_Rook",
    ])
    open(os.path.join(out, "expected.txt"), "w").write("\n".join(expected) + "\n")

    # ---------------------------------------------------------------- saves that name game items
    WP = "/Game/Blueprints/Items/Weapons/"
    soft3 = lambda pkg, asset: fstr(pkg) + fstr(asset) + fstr("")
    loadout = props54([
        p54("PrimaryWeapon", tn("SoftClassProperty"), soft3(WP + "BP_Rifle_AK", "BP_Rifle_AK_C")),
        p54("SidearmClass", tn("ObjectProperty"), fstr(WP + "BP_Pistol_G17.BP_Pistol_G17_C")),
        p54("Outfit", tn("SoftObjectProperty"), soft3("/Game/Characters/Outfits/DA_Outfit_Desert", "DA_Outfit_Desert")),
        p54("Ammo", tn("IntProperty"), struct.pack("<i", 90)),
    ])
    stash = struct.pack("<i", 2) + soft3(WP + "BP_Shotgun_870", "BP_Shotgun_870_C") + soft3(WP + "BP_Rifle_M4", "BP_Rifle_M4_C")
    body = props54([
        p54("Hero", tn("SoftObjectProperty"), soft3("/Game/Characters/Heroes/DA_Hero_Kestrel", "DA_Hero_Kestrel")),
        p54("LastMap", tn("StrProperty"), fstr("/Game/Maps/Harbor")),
        p54("Loadout", tn("StructProperty", tn("Loadout", tn("/Script/MyGame"))), loadout),
        p54("Stash", tn("ArrayProperty", tn("SoftClassProperty")), stash),
        p54("Credits", tn("IntProperty"), struct.pack("<i", 5000)),
        p54("LinkedLevel", tn("SoftObjectProperty"), fstr("/Game/Maps/Mall") + fstr("Mall") + fstr("PersistentLevel.Door")),
    ])
    open(os.path.join(refs, "Profile_54.sav"), "wb").write(gvas54("/Script/MyGame.ProfileSave", body))

    soft2 = lambda path: fstr(path) + fstr("")
    els = soft2("/Game/Characters/Outfits/DA_Outfit_Urban.DA_Outfit_Urban") + soft2("/Game/Characters/Outfits/DA_Outfit_Arctic.DA_Outfit_Arctic")
    body4 = (p4("Gold", "IntProperty", struct.pack("<i", 300)) +
             p4("EquippedWeapon", "SoftObjectProperty", soft2(WP + "BP_SMG_MP5.BP_SMG_MP5_C")) +
             p4("Wardrobe", "ArrayProperty", struct.pack("<i", 2) + els, tag=fstr("SoftObjectProperty")) +
             fstr("None"))
    h = b"GVAS" + struct.pack("<ii", 2, 522) + struct.pack("<HHHI", 4, 27, 2, 18319896) + fstr("++UE4+Release-4.27")
    h += struct.pack("<ii", 3, 0) + fstr("/Script/MyGame.CampSave")
    open(os.path.join(refs, "Camp_427.sav"), "wb").write(h + body4 + struct.pack("<i", 0))
    print("wrote catalog fixtures to", out)


if __name__ == "__main__":
    main()
