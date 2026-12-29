#!/usr/bin/env python3
"""Repair the RELRO LOAD segment offset in a ps5-native-tool linked eboot.

ps5-native-tool link (drakmor-boilerplate tooling/native/sce_module_writer.cpp)
sets the RELRO LOAD and GNU_RELRO p_offset to .got's file offset. When an app
has a non-empty .data.rel.ro before .got (for example C++ static objects with
relocations), .got is no longer at a page-congruent offset: the output has

    LOAD  offset 0x28508  vaddr 0x24000  align 0x4000

which the PS5 rtld rejects with
    scan_phdr: segment #2 of "eboot.bin" is not page aligned
    found illegal segment header in /app0/eboot.bin
and SceSysCore fails process spawn with 0x80aa001a errno=8 (ENOEXEC).

This script recomputes the RELRO file base from the input PIE (the file offset
that maps to relro_start), shifts the process-parameter + parameter blocks the
writer placed relative to .got down to that base, and rewrites p_offset for the
RELRO LOAD, GNU_RELRO, process-parameter (0x61000001) and TLS headers.

Usage: fix_relro_offset.py --pie build/llvm-pie.elf --in build/eboot.elf
The input eboot is edited in place. Exits non-zero if a LOAD segment is still
not congruent after the fix.
"""
import argparse
import struct
import sys

PT_LOAD = 1
PT_TLS = 7
PT_GNU_RELRO = 0x6474E552
PT_SCE_PROC_PARAM = 0x61000001


def read_phdrs(data):
    phoff = struct.unpack_from("<Q", data, 32)[0]
    phentsize = struct.unpack_from("<H", data, 54)[0]
    phnum = struct.unpack_from("<H", data, 56)[0]
    if phentsize != 56 or not phnum:
        raise SystemExit("fix_relro: unexpected ELF program header layout")
    out = []
    for i in range(phnum):
        p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align = struct.unpack_from(
            "<IIQQQQQQ", data, phoff + i * phentsize
        )
        out.append(
            {
                "index": i,
                "type": p_type,
                "flags": p_flags,
                "offset": p_offset,
                "vaddr": p_vaddr,
                "filesz": p_filesz,
                "memsz": p_memsz,
                "align": p_align,
            }
        )
    return phoff, out


def write_phdr_offset(data, phoff, ph, offset):
    struct.pack_into("<Q", data, phoff + ph["index"] * 56 + 8, offset)
    ph["offset"] = offset


def check_congruence(phdrs, label):
    bad = []
    for ph in phdrs:
        if ph["type"] != PT_LOAD or ph["align"] <= 1:
            continue
        if ph["offset"] % ph["align"] != ph["vaddr"] % ph["align"]:
            bad.append(
                "segment #%d offset %#x vaddr %#x align %#x"
                % (ph["index"], ph["offset"], ph["vaddr"], ph["align"])
            )
    if bad:
        raise SystemExit("fix_relro: %s still has unaligned LOAD(s): %s" % (label, "; ".join(bad)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pie", required=True)
    parser.add_argument("--in", dest="eboot", required=True)
    args = parser.parse_args()

    pie = open(args.pie, "rb").read()
    _, pie_phdrs = read_phdrs(pie)
    data = bytearray(open(args.eboot, "rb").read())
    phoff, phdrs = read_phdrs(data)
    if len(phdrs) < 8 or phdrs[2]["type"] != PT_LOAD:
        raise SystemExit("fix_relro: eboot does not have the 14-header layout")

    relro = phdrs[2]
    proc = phdrs[5]
    tls = phdrs[7]
    gnu_relro = phdrs[3]
    if proc["type"] != PT_SCE_PROC_PARAM or gnu_relro["type"] != PT_GNU_RELRO or tls["type"] != PT_TLS:
        raise SystemExit("fix_relro: unexpected program header order in eboot")

    relro_start = relro["vaddr"]
    relro_size = relro["filesz"]
    old_base = relro["offset"]

    # Find the input PIE PT_LOAD that contains relro_start.
    new_base = None
    for ph in pie_phdrs:
        if ph["type"] != PT_LOAD:
            continue
        if ph["vaddr"] <= relro_start < ph["vaddr"] + ph["memsz"] and not (ph["flags"] & 1):
            new_base = ph["offset"] + (relro_start - ph["vaddr"])
            break
    if new_base is None:
        raise SystemExit("fix_relro: no PIE LOAD covers relro_start %#x" % relro_start)
    if new_base % relro["align"] != relro_start % relro["align"]:
        raise SystemExit("fix_relro: recomputed RELRO base %#x is not congruent" % new_base)

    if new_base != old_base:
        delta = proc["vaddr"] - relro_start
        if delta < 0 or delta > relro_size:
            raise SystemExit("fix_relro: process-parameter segment is outside RELRO")
        length = relro_size - delta
        old_start = old_base + delta
        new_start = new_base + delta
        if old_start + length > len(data):
            raise SystemExit("fix_relro: RELRO payload extends past the file")
        payload = bytes(data[old_start : old_start + length])
        data[new_start : new_start + length] = payload
        data[old_start : old_start + length] = b"\x00" * length
        write_phdr_offset(data, phoff, relro, new_base)
        write_phdr_offset(data, phoff, gnu_relro, new_base)
        write_phdr_offset(data, phoff, proc, new_base + delta)
        write_phdr_offset(data, phoff, tls, new_base + (tls["vaddr"] - relro_start))
        print(
            "fix_relro: RELRO base %#x -> %#x (moved %d payload bytes %#x -> %#x)"
            % (old_base, new_base, length, old_start, new_start)
        )
    else:
        print("fix_relro: RELRO base %#x already page-congruent" % old_base)

    _, phdrs = read_phdrs(data)
    check_congruence(phdrs, args.eboot)
    open(args.eboot, "wb").write(data)


if __name__ == "__main__":
    sys.exit(main())
