#!/usr/bin/env python3
"""Pack host-built roco ELF objects into an RLK1 relocation bundle.

This is the host-side half of the native guest link path.  It performs the
same section layout and symbol resolution as ``roco_ld``, then emits the
result as four flat output sections plus a sorted relocation table.  The
guest linker consumes the bundle, applies the relocations, and writes the
final flat kernel image or packed user executable.  No RV32 instruction or
data word is patched here: section bytes are copied verbatim.

RLK1 format (little-endian)
===========================

Header, 96 bytes:

    off  size  field
      0     4  magic = 0x314b4c52 ("RLK1")
      4     2  version = 1
      6     2  flags: bit0 user packed, bit1 user large, bit2 flat (optional)
      8     4  entry virtual address
     12     4  relocation count
     16     4  total bundle file size
     20    12  reserved, zero

Then four 16-byte section records for text, rodata, data, bss:

    u32 addr          runtime virtual address of the output section
    u32 mem_size      bytes occupied in memory
    u32 file_offset   offset of the section bytes in this bundle
    u32 file_size     bytes stored in this bundle (0 for bss)

Relocations start at offset 96 and are sorted by absolute place address.
Each record is 12 bytes:

    u32 place         absolute virtual address to patch
    u32 target        section-relative offset, or absolute address
    u8  type          ELF RISC-V relocation type (1,16..19,23..28)
    u8  kind          0 text, 1 rodata, 2 data, 3 bss, 0xff absolute
    s16 addend        explicit addend; PCREL_LO12 has the high/low
                      address difference folded into it

Section bytes follow the relocation array, aligned to four bytes.  The
bytes are the unpatched concatenation of every input contribution in the
same order and with the same alignment roco_ld uses.  BSS has no file
bytes.  The guest maps a relocation place to a section by address and
patches the corresponding bytes.

PCREL_LO12 handling
-------------------

For a low relocation at L whose matching AUIPC is at H and whose real
target is S, this packer stores:

    target = S (section-relative or absolute)
    addend = addend_hi + addend_lo + (L - H)

so the guest can encode the low 12 bits from ``S + addend - L``.  This is
equivalent to the linker's ``S - H`` value but removes the guest's need to
pair high and low relocations.  The high relocation is emitted normally.

Usage
=====

Kernel flat bundle (the default six-object set)::

    python3 os/tools/mklink.py -o build/kernel.rlk \
        --base 0x10000000 --entry _start --format flat \
        build/boot.o build/supervisor.o build/kernel.o build/fs.o \
        build/rootfs-default.o build/ksyms-stub.o

Packed user bundle::

    python3 os/tools/mklink.py -o build/hello.rlk \
        --base 0x00400000 --entry _start --format user \
        build/user-start.o build/user-syscall.o build/user-lib.o \
        build/user_layout.o build/user-hello.o

The bundle is intended for a developer image that carries the guest
linker and the RLK1 inputs; it does not need to be embedded in the normal
default image.  The packer is deterministic and is not a C frontend.
"""

from __future__ import annotations

import argparse
import struct
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable

MAGIC = 0x314B4C52  # "RLK1" in little-endian file order.
VERSION = 1
HEADER_SIZE = 96
RELOC_SIZE = 12

FLAG_USER_PACKED = 0x0001
FLAG_USER_LARGE = 0x0002
FLAG_FLAT = 0x0004

GROUP_TEXT = 0
GROUP_RODATA = 1
GROUP_DATA = 2
GROUP_BSS = 3
GROUP_NAMES = (".text", ".rodata", ".data", ".bss")

KIND_TEXT = 0
KIND_RODATA = 1
KIND_DATA = 2
KIND_BSS = 3
KIND_ABSOLUTE = 0xFF

SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHT_STRTAB = 3
SHT_RELA = 4
SHT_NOBITS = 8

SHF_WRITE = 1
SHF_ALLOC = 2
SHF_EXECINSTR = 4

STB_LOCAL = 0
STB_GLOBAL = 1
STB_WEAK = 2

SHN_UNDEF = 0
SHN_ABS = 0xFFF1

R_RISCV_32 = 1
R_RISCV_BRANCH = 16
R_RISCV_JAL = 17
R_RISCV_CALL = 18
R_RISCV_CALL_PLT = 19
R_RISCV_PCREL_HI20 = 23
R_RISCV_PCREL_LO12_I = 24
R_RISCV_PCREL_LO12_S = 25
R_RISCV_HI20 = 26
R_RISCV_LO12_I = 27
R_RISCV_LO12_S = 28
R_RISCV_ALIGN = 43
R_RISCV_RELAX = 51

SUPPORTED_RELOCS = {
    R_RISCV_32,
    R_RISCV_BRANCH,
    R_RISCV_JAL,
    R_RISCV_CALL,
    R_RISCV_CALL_PLT,
    R_RISCV_PCREL_HI20,
    R_RISCV_PCREL_LO12_I,
    R_RISCV_PCREL_LO12_S,
    R_RISCV_HI20,
    R_RISCV_LO12_I,
    R_RISCV_LO12_S,
}
NOOP_RELOCS = {R_RISCV_ALIGN, R_RISCV_RELAX}

BUILTIN_NAMES = (
    "__text_start",
    "__text_end",
    "__rodata_start",
    "__rodata_end",
    "__data_start",
    "__data_end",
    "__bss_start",
    "__bss_end",
    "_end",
    "__global_pointer$",
)


class PackError(Exception):
    """A malformed or unsupported input or bundle."""


@dataclass
class Reloc:
    offset: int
    type: int
    symbol: int
    addend: int


@dataclass
class Section:
    name: str
    elf_index: int
    type: int
    flags: int
    align: int
    size: int
    data: bytes
    is_alloc: bool
    relocs: list[Reloc] = field(default_factory=list)
    group: int = -1
    rank: int = 0
    address: int = 0


@dataclass
class Symbol:
    name: str
    value: int
    size: int
    binding: int
    type: int
    section: int  # object section index, or -1 undefined, -2 absolute


@dataclass
class Obj:
    name: str
    sections: list[Section]
    symbols: list[Symbol]


@dataclass
class OutputSection:
    addr: int
    mem_size: int
    data: bytes
    file_offset: int = 0


def align_up(value: int, alignment: int) -> int:
    if alignment <= 1:
        return value
    return (value + alignment - 1) & ~(alignment - 1)


def is_power_of_two(value: int) -> bool:
    return value > 0 and (value & (value - 1)) == 0


def parse_address(text: str) -> int:
    try:
        value = int(text, 0)
    except ValueError as exc:
        raise PackError(f"invalid address {text!r}") from exc
    if value < 0 or value > 0xFFFFFFFF:
        raise PackError(f"address out of 32-bit range: {text}")
    return value


def read_string(blob: bytes, offset: int, what: str) -> str:
    if offset < 0 or offset >= len(blob):
        raise PackError(f"{what} string offset is outside its table")
    end = blob.find(b"\0", offset)
    if end < 0:
        raise PackError(f"{what} string is not NUL-terminated")
    try:
        return blob[offset:end].decode("utf-8")
    except UnicodeDecodeError as exc:
        raise PackError(f"{what} string is not UTF-8") from exc


def parse_elf(path: Path) -> Obj:
    """Read one ELF32 little-endian RISC-V relocatable object."""
    try:
        data = path.read_bytes()
    except OSError as exc:
        raise PackError(f"cannot read {path}: {exc}") from exc
    if len(data) < 52 or data[:4] != b"\x7fELF":
        raise PackError(f"{path}: not an ELF file")
    if data[4] != 1 or data[5] != 1:
        raise PackError(f"{path}: expected ELF32 little-endian")
    header = struct.unpack_from("<16sHHIIIIIHHHHHH", data, 0)
    _, e_type, e_machine, _, _, _, shoff, _, _, _, _, shentsize, shnum, shstrndx = header
    if e_machine != 243:
        raise PackError(f"{path}: not a RISC-V object")
    if e_type not in (1, 2):
        raise PackError(f"{path}: unsupported ELF type {e_type}")
    if shentsize < 40 or shnum == 0 or shstrndx >= shnum:
        raise PackError(f"{path}: invalid section table")
    if shoff + shnum * shentsize > len(data):
        raise PackError(f"{path}: truncated section table")

    headers = []
    for index in range(shnum):
        h = struct.unpack_from("<10I", data, shoff + index * shentsize)
        headers.append(
            {
                "name": h[0],
                "type": h[1],
                "flags": h[2],
                "address": h[3],
                "offset": h[4],
                "size": h[5],
                "link": h[6],
                "info": h[7],
                "align": h[8],
                "entsize": h[9],
            }
        )

    shstr = headers[shstrndx]
    if shstr["type"] != SHT_STRTAB:
        raise PackError(f"{path}: invalid section-name table")
    if shstr["offset"] + shstr["size"] > len(data):
        raise PackError(f"{path}: truncated section-name table")
    names = data[shstr["offset"] : shstr["offset"] + shstr["size"]]

    def section_name(index: int) -> str:
        return read_string(names, headers[index]["name"], "section")

    # Match roco::elf::decode: all sections except NULL, SYMTAB, STRTAB,
    # and RELA become object sections, including non-allocatable ones.
    sections: list[Section] = []
    elf_to_obj: dict[int, int] = {}
    for index in range(1, shnum):
        h = headers[index]
        if h["type"] in (0, SHT_SYMTAB, SHT_STRTAB, SHT_RELA):
            continue
        name = section_name(index)
        align = h["align"] or 1
        if h["type"] == SHT_NOBITS:
            payload = b""
            mem_size = h["size"]
        else:
            if h["offset"] + h["size"] > len(data):
                raise PackError(f"{path}: truncated section {name}")
            payload = data[h["offset"] : h["offset"] + h["size"]]
            mem_size = len(payload)
        elf_to_obj[index] = len(sections)
        sections.append(
            Section(
                name=name,
                elf_index=index,
                type=h["type"],
                flags=h["flags"],
                align=align,
                size=mem_size,
                data=payload,
                is_alloc=bool(h["flags"] & SHF_ALLOC),
            )
        )

    # Locate the single symbol table.
    symtab_indexes = [i for i, h in enumerate(headers) if h["type"] == SHT_SYMTAB]
    if len(symtab_indexes) > 1:
        raise PackError(f"{path}: multiple symbol tables are not supported")
    symbols: list[Symbol] = []
    symtab_index = symtab_indexes[0] if symtab_indexes else -1
    if symtab_index >= 0:
        symtab = headers[symtab_index]
        if symtab["link"] >= shnum or headers[symtab["link"]]["type"] != SHT_STRTAB:
            raise PackError(f"{path}: invalid symbol string table")
        if symtab["entsize"] not in (0, 16) and symtab["entsize"] < 16:
            raise PackError(f"{path}: unsupported symbol entry size")
        if symtab["offset"] + symtab["size"] > len(data):
            raise PackError(f"{path}: truncated symbol table")
        strtab = headers[symtab["link"]]
        if strtab["offset"] + strtab["size"] > len(data):
            raise PackError(f"{path}: truncated symbol string table")
        strings = data[strtab["offset"] : strtab["offset"] + strtab["size"]]
        for offset in range(symtab["offset"], symtab["offset"] + symtab["size"], 16):
            name_off, value, size, info, _, shndx = struct.unpack_from(
                "<IIIBBH", data, offset
            )
            name = read_string(strings, name_off, "symbol")
            binding = info >> 4
            stype = info & 0x0F
            if shndx == SHN_UNDEF:
                section = -1
            elif shndx == SHN_ABS:
                section = -2
            elif shndx in elf_to_obj:
                section = elf_to_obj[shndx]
            else:
                section = -1
            symbols.append(Symbol(name, value, size, binding, stype, section))

    # Attach RELA records to their target sections, preserving table order.
    for index in range(shnum):
        h = headers[index]
        if h["type"] != SHT_RELA:
            continue
        if symtab_index < 0 or h["link"] != symtab_index:
            raise PackError(f"{path}: relocation uses an unsupported symbol table")
        target = elf_to_obj.get(h["info"])
        if target is None:
            continue
        if h["entsize"] not in (0, RELOC_SIZE) and h["entsize"] < RELOC_SIZE:
            raise PackError(f"{path}: unsupported relocation entry size")
        if h["offset"] + h["size"] > len(data):
            raise PackError(f"{path}: truncated relocation table")
        for offset in range(h["offset"], h["offset"] + h["size"], RELOC_SIZE):
            place, info, addend = struct.unpack_from("<IIi", data, offset)
            symbol = info >> 8
            if symbol >= len(symbols):
                raise PackError(f"{path}: relocation refers to a missing symbol")
            sections[target].relocs.append(
                Reloc(place, info & 0xFF, symbol, addend)
            )

    return Obj(path.name, sections, symbols)


def classify(objects: Iterable[Obj]) -> int:
    """Assign groups/ranks and validate allocatable sections."""
    count = 0
    for obj in objects:
        for sec in obj.sections:
            if not sec.is_alloc:
                continue
            if sec.type not in (SHT_PROGBITS, SHT_NOBITS):
                raise PackError(
                    f"{obj.name}: unsupported allocatable section {sec.name}"
                )
            if not is_power_of_two(sec.align):
                raise PackError(
                    f"{obj.name}: section {sec.name} has invalid alignment"
                )
            if sec.flags & SHF_EXECINSTR:
                sec.group = GROUP_TEXT
                if sec.name == ".text.init" or sec.name.startswith(".text.init."):
                    sec.rank = 0
                elif sec.name == ".text":
                    sec.rank = 1
                else:
                    sec.rank = 2
            elif sec.type == SHT_NOBITS:
                sec.group = GROUP_BSS
            elif sec.flags & SHF_WRITE:
                sec.group = GROUP_DATA
            else:
                sec.group = GROUP_RODATA
            count += 1
    return count


def layout(objects: list[Obj], base: int) -> tuple[dict[int, list[Section]], dict[int, OutputSection]]:
    """Reproduce roco_ld's four-group fixed layout."""
    groups: dict[int, list[Section]] = {g: [] for g in range(4)}
    for obj in objects:
        for sec in obj.sections:
            if sec.group >= 0:
                groups[sec.group].append(sec)
    # roco_ld stable-sorts text by rank; all other groups keep scan order.
    groups[GROUP_TEXT].sort(key=lambda sec: sec.rank)

    cursor = base
    outputs: dict[int, OutputSection] = {}
    for group in (GROUP_TEXT, GROUP_RODATA, GROUP_DATA, GROUP_BSS):
        members = groups[group]
        group_align = 4
        for sec in members:
            group_align = max(group_align, sec.align)
        cursor = align_up(cursor, group_align)
        start = cursor
        for sec in members:
            cursor = align_up(cursor, max(4, sec.align))
            sec.address = cursor
            cursor += sec.size
        size = cursor - start
        data = bytearray(size) if group != GROUP_BSS else b""
        if group != GROUP_BSS:
            for sec in members:
                if sec.data:
                    offset = sec.address - start
                    data[offset : offset + len(sec.data)] = sec.data
            data = bytes(data)
        outputs[group] = OutputSection(start, size, data)
    return groups, outputs


def symbol_value(obj: Obj, index: int) -> int | None:
    sym = obj.symbols[index]
    if sym.section == -2:
        return sym.value
    if sym.section >= 0:
        sec = obj.sections[sym.section]
        base = sec.address if sec.group >= 0 else 0
        return base + sym.value
    return None


def symbol_target(
    obj: Obj, index: int, outputs: dict[int, OutputSection]
) -> tuple[int, int]:
    """Return (output-section kind, target offset) for a defined symbol.

    ``target`` is relative to the *output* section (text/rodata/data/bss),
    not to the input contribution, because RLK1 section records expose the
    final output section address.  Absolute and non-allocatable symbols use
    kind 0xff and carry their full address.
    """
    sym = obj.symbols[index]
    value = symbol_value(obj, index)
    if value is None:
        raise PackError(f"{obj.name}: symbol {sym.name!r} is undefined")
    if sym.section >= 0:
        sec = obj.sections[sym.section]
        if sec.group >= 0:
            return sec.group, value - outputs[sec.group].addr
    return KIND_ABSOLUTE, value


def collect_globals(objects: list[Obj]) -> dict[str, tuple[Obj, int, bool]]:
    """Apply roco_ld's strong-over-weak global definition rule."""
    globals_: dict[str, tuple[Obj, int, bool]] = {}
    for obj in objects:
        for index, sym in enumerate(obj.symbols):
            if index == 0 or not sym.name or sym.binding == STB_LOCAL:
                continue
            if sym.section == -1:
                continue
            weak = sym.binding == STB_WEAK
            existing = globals_.get(sym.name)
            if existing is None:
                globals_[sym.name] = (obj, index, weak)
                continue
            if not existing[2] and not weak:
                raise PackError(f"duplicate definition of symbol {sym.name!r}")
            if existing[2] and not weak:
                globals_[sym.name] = (obj, index, weak)
    return globals_


def builtin_values(outputs: dict[int, OutputSection]) -> dict[str, int]:
    text = outputs[GROUP_TEXT]
    rodata = outputs[GROUP_RODATA]
    data = outputs[GROUP_DATA]
    bss = outputs[GROUP_BSS]
    return {
        "__text_start": text.addr,
        "__text_end": text.addr + text.mem_size,
        "__rodata_start": rodata.addr,
        "__rodata_end": rodata.addr + rodata.mem_size,
        "__data_start": data.addr,
        "__data_end": data.addr + data.mem_size,
        "__bss_start": bss.addr,
        "__bss_end": bss.addr + bss.mem_size,
        "_end": bss.addr + bss.mem_size,
        "__global_pointer$": data.addr + 0x800,
    }


def resolve_name(
    name: str,
    globals_: dict[str, tuple[Obj, int, bool]],
    builtins: dict[str, int],
    weak: bool,
    outputs: dict[int, OutputSection],
) -> tuple[int, int]:
    winner = globals_.get(name)
    if winner is not None:
        return symbol_target(winner[0], winner[1], outputs)
    value = builtins.get(name)
    if value is not None:
        return KIND_ABSOLUTE, value
    if weak:
        return KIND_ABSOLUTE, 0
    raise PackError(f"undefined symbol {name!r}")


def target_for_symbol(
    obj: Obj,
    index: int,
    globals_: dict[str, tuple[Obj, int, bool]],
    builtins: dict[str, int],
    outputs: dict[int, OutputSection],
) -> tuple[int, int]:
    sym = obj.symbols[index]
    if sym.binding != STB_LOCAL and sym.name:
        return resolve_name(
            sym.name, globals_, builtins, sym.binding == STB_WEAK, outputs
        )
    if sym.section == -1:
        if sym.name:
            return resolve_name(
                sym.name, globals_, builtins, sym.binding == STB_WEAK, outputs
            )
        raise PackError(f"{obj.name}: relocation refers to an unnamed undefined symbol")
    return symbol_target(obj, index, outputs)


def build_relocations(
    objects: list[Obj],
    globals_: dict[str, tuple[Obj, int, bool]],
    builtins: dict[str, int],
    outputs: dict[int, OutputSection],
) -> list[tuple[int, int, int, int, int]]:
    records: list[tuple[int, int, int, int, int]] = []
    for obj in objects:
        for sec in obj.sections:
            if sec.group < 0:
                continue
            for reloc in sec.relocs:
                if reloc.type in NOOP_RELOCS:
                    continue
                if reloc.type not in SUPPORTED_RELOCS:
                    raise PackError(
                        f"{obj.name}: unsupported relocation type {reloc.type}"
                    )
                width = (
                    8
                    if reloc.type in (R_RISCV_CALL, R_RISCV_CALL_PLT)
                    else 4
                )
                if reloc.offset + width > sec.size:
                    raise PackError(
                        f"{obj.name}: relocation offset is outside {sec.name}"
                    )
                place = sec.address + reloc.offset

                if reloc.type in (R_RISCV_PCREL_LO12_I, R_RISCV_PCREL_LO12_S):
                    # The low relocation's symbol is the .Lla label at the
                    # matching AUIPC; find that high relocation exactly as
                    # roco_ld does.
                    label = obj.symbols[reloc.symbol]
                    if label.section < 0 or label.section >= len(obj.sections):
                        raise PackError(
                            f"{obj.name}: PCREL_LO12 label has no section"
                        )
                    high_section = obj.sections[label.section]
                    if high_section.group < 0:
                        raise PackError(
                            f"{obj.name}: PCREL_LO12 label is in a "
                            "non-allocatable section"
                        )
                    high = None
                    for candidate in high_section.relocs:
                        if (
                            candidate.type == R_RISCV_PCREL_HI20
                            and candidate.offset == label.value
                        ):
                            high = candidate
                            break
                    if high is None:
                        raise PackError(
                            f"{obj.name}: PCREL_LO12 has no matching high relocation"
                        )
                    kind, target = target_for_symbol(
                        obj, high.symbol, globals_, builtins, outputs
                    )
                    high_place = high_section.address + high.offset
                    # target + addend - low_place == target - high_place.
                    addend = high.addend + reloc.addend + (place - high_place)
                else:
                    kind, target = target_for_symbol(
                        obj, reloc.symbol, globals_, builtins, outputs
                    )
                    addend = reloc.addend

                if not (-0x8000 <= addend <= 0x7FFF):
                    raise PackError(
                        f"{obj.name}: relocation addend {addend} does not fit s16"
                    )
                if not (0 <= target <= 0xFFFFFFFF):
                    raise PackError(f"{obj.name}: relocation target out of range")
                if not (0 <= place <= 0xFFFFFFFF):
                    raise PackError(f"{obj.name}: relocation place out of range")
                records.append((place, target, reloc.type, kind, addend))

    records.sort(key=lambda item: (item[0], item[2], item[1], item[3], item[4]))
    return records


def pack_header(
    flags: int,
    entry: int,
    reloc_count: int,
    file_size: int,
    sections: list[tuple[int, int, int, int]],
) -> bytes:
    header = struct.pack(
        "<IHHIIIIII",
        MAGIC,
        VERSION,
        flags,
        entry,
        reloc_count,
        file_size,
        0,
        0,
        0,
    )
    for record in sections:
        header += struct.pack("<IIII", *record)
    if len(header) != HEADER_SIZE:
        raise PackError("internal error: wrong header size")
    return header


def write_map(path: Path, entry: int, outputs: dict[int, OutputSection]) -> None:
    lines = [f"entry 0x{entry:08x}", "", "sections:"]
    for group in (GROUP_TEXT, GROUP_RODATA, GROUP_DATA, GROUP_BSS):
        section = outputs[group]
        lines.append(
            f"  0x{section.addr:08x} 0x{section.mem_size:08x} {GROUP_NAMES[group]}"
        )
    path.write_text("\n".join(lines) + "\n", encoding="ascii")


def build_bundle(
    objects: list[Obj],
    base: int,
    entry_name: str,
    flags: int,
    output_path: Path,
    map_path: Path | None,
) -> tuple[int, int, dict[int, OutputSection], int]:
    section_count = classify(objects)
    _, outputs = layout(objects, base)
    globals_ = collect_globals(objects)
    builtins = builtin_values(outputs)

    entry_kind, entry_target = resolve_name(
        entry_name, globals_, builtins, weak=False, outputs=outputs
    )
    if entry_kind == KIND_ABSOLUTE:
        entry = entry_target
    else:
        entry = outputs[entry_kind].addr + entry_target

    relocations = build_relocations(objects, globals_, builtins, outputs)

    text = outputs[GROUP_TEXT]
    rodata = outputs[GROUP_RODATA]
    data = outputs[GROUP_DATA]
    bss = outputs[GROUP_BSS]

    reloc_bytes = bytearray()
    for place, target, rtype, kind, addend in relocations:
        reloc_bytes += struct.pack("<IIBBh", place, target, rtype, kind, addend)

    text_offset = align_up(HEADER_SIZE + len(reloc_bytes), 4)
    rodata_offset = align_up(text_offset + len(text.data), 4)
    data_offset = align_up(rodata_offset + len(rodata.data), 4)
    total_size = align_up(data_offset + len(data.data), 4)

    section_records = [
        (text.addr, text.mem_size, text_offset, len(text.data)),
        (rodata.addr, rodata.mem_size, rodata_offset, len(rodata.data)),
        (data.addr, data.mem_size, data_offset, len(data.data)),
        (bss.addr, bss.mem_size, 0, 0),
    ]
    header = pack_header(flags, entry, len(relocations), total_size, section_records)

    bundle = bytearray(header)
    bundle += reloc_bytes
    bundle += b"\0" * (text_offset - len(bundle))
    bundle += text.data
    bundle += b"\0" * (rodata_offset - len(bundle))
    bundle += rodata.data
    bundle += b"\0" * (data_offset - len(bundle))
    bundle += data.data
    bundle += b"\0" * (total_size - len(bundle))
    if len(bundle) != total_size:
        raise PackError("internal error: bundle size mismatch")

    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_bytes(bundle)
    if map_path is not None:
        write_map(map_path, entry, outputs)

    return total_size, section_count, outputs, len(relocations)


def validate_bundle(path: Path) -> None:
    data = path.read_bytes()
    if len(data) < HEADER_SIZE:
        raise PackError(f"{path}: shorter than the RLK1 header")
    magic, version, flags, entry, reloc_count, file_size, r0, r1, r2 = struct.unpack_from(
        "<IHHIIIIII", data, 0
    )
    if magic != MAGIC:
        raise PackError(f"{path}: bad magic 0x{magic:08x}")
    if version != VERSION:
        raise PackError(f"{path}: unsupported version {version}")
    if file_size != len(data):
        raise PackError(f"{path}: header size {file_size} != file size {len(data)}")
    if r0 or r1 or r2:
        raise PackError(f"{path}: reserved header words are not zero")

    sections = []
    names = ("text", "rodata", "data", "bss")
    for index in range(4):
        addr, mem_size, file_offset, section_size = struct.unpack_from(
            "<IIII", data, 32 + index * 16
        )
        if file_offset + section_size > len(data):
            raise PackError(f"{path}: {names[index]} bytes run past EOF")
        if mem_size < section_size:
            raise PackError(f"{path}: {names[index]} mem_size < file_size")
        sections.append((addr, mem_size, file_offset, section_size))

    reloc_offset = HEADER_SIZE
    reloc_end = reloc_offset + reloc_count * RELOC_SIZE
    if reloc_end > len(data):
        raise PackError(f"{path}: relocation table runs past EOF")

    for index in range(reloc_count):
        place, target, rtype, kind, addend = struct.unpack_from(
            "<IIBBh", data, reloc_offset + index * RELOC_SIZE
        )
        if rtype not in SUPPORTED_RELOCS:
            raise PackError(f"{path}: relocation {index} has type {rtype}")
        if kind not in (KIND_TEXT, KIND_RODATA, KIND_DATA, KIND_BSS, KIND_ABSOLUTE):
            raise PackError(f"{path}: relocation {index} has kind {kind}")
        owner = None
        for addr, mem_size, _, _ in sections:
            if addr <= place and place < addr + mem_size:
                owner = mem_size
                break
        if owner is None:
            raise PackError(f"{path}: relocation {index} place 0x{place:08x} is unmapped")
        width = 8 if rtype in (R_RISCV_CALL, R_RISCV_CALL_PLT) else 4
        if place + width > addr + owner:
            raise PackError(f"{path}: relocation {index} runs past its section")
        if kind != KIND_ABSOLUTE:
            target_addr, target_size, _, _ = sections[kind]
            if target > target_size:
                raise PackError(
                    f"{path}: relocation {index} target {target} is past its section"
                )

    mapped_entry = any(addr <= entry < addr + mem_size for addr, mem_size, _, _ in sections)
    if not mapped_entry:
        raise PackError(f"{path}: entry 0x{entry:08x} is not mapped")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Pack host-built ELF objects into an RLK1 bundle.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "Reference comparison: link the same object list with roco_ld and\n"
            "compare the guest output byte-for-byte.  For a flat kernel:\n"
            "  roco_ld -o ref.elf --binary ref.bin --base 0x10000000 obj...\n"
            "  cmp guest.bin ref.bin\n"
            "For a packed user program, pack ref.elf with mkfs.py's pack_exec\n"
            "and compare that to the guest output."
        ),
    )
    parser.add_argument("objects", nargs="+", type=Path, help="input ELF objects, in link order")
    parser.add_argument("-o", "--output", type=Path, required=True, help="RLK1 bundle to write")
    parser.add_argument("--base", default="0x10000000", help="first load address (default 0x10000000)")
    parser.add_argument("--entry", default="_start", help="entry symbol (default _start)")
    parser.add_argument(
        "--format",
        choices=("flat", "user", "user-large"),
        default="flat",
        help="output hint: flat kernel, packed user, or large user",
    )
    parser.add_argument("--map", type=Path, help="write a roco_ld-style section map")
    parser.add_argument("--check", action="store_true", help="validate the written bundle")
    parser.add_argument("--quiet", action="store_true", help="suppress the summary")
    args = parser.parse_args(argv)

    try:
        base = parse_address(args.base)
        if base & 3:
            raise PackError("base address must be 4-byte aligned")
        objects = [parse_elf(path) for path in args.objects]
        flags = {
            "flat": FLAG_FLAT,
            "user": FLAG_USER_PACKED,
            "user-large": FLAG_USER_LARGE,
        }[args.format]
        total, section_count, outputs, reloc_count = build_bundle(
            objects, base, args.entry, flags, args.output, args.map
        )
        if args.check:
            validate_bundle(args.output)

        if not args.quiet:
            text = outputs[GROUP_TEXT]
            rodata = outputs[GROUP_RODATA]
            data = outputs[GROUP_DATA]
            bss = outputs[GROUP_BSS]
            image_end = max(
                text.addr + text.mem_size,
                rodata.addr + rodata.mem_size,
                data.addr + data.mem_size,
            )
            sys.stderr.write(
                f"mklink: {len(objects)} objects, {section_count} alloc sections, "
                f"{reloc_count} relocations -> {total} bytes ({total / 1024:.1f} KiB)\n"
            )
            sys.stderr.write(
                f"  text 0x{text.addr:08x}+0x{text.mem_size:x}  "
                f"rodata 0x{rodata.addr:08x}+0x{rodata.mem_size:x}  "
                f"data 0x{data.addr:08x}+0x{data.mem_size:x}  "
                f"bss 0x{bss.addr:08x}+0x{bss.mem_size:x}\n"
            )
            sys.stderr.write(
                f"  entry 0x{unpack_entry(args.output):08x}  "
                f"flat image span 0x{image_end - base:x} bytes  flags 0x{flags:x}\n"
            )
            if args.format == "user":
                expected = base + 0x8000
                if data.addr != expected:
                    sys.stderr.write(
                        f"mklink: warning: packed-user data is at 0x{data.addr:08x}, "
                        f"expected 0x{expected:08x} (include user_layout.o)\n"
                    )
        return 0
    except (PackError, OSError) as exc:
        sys.stderr.write(f"mklink: {exc}\n")
        return 1


def unpack_entry(path: Path) -> int:
    data = path.read_bytes()
    if len(data) < 12:
        raise PackError(f"{path}: truncated bundle")
    return struct.unpack_from("<I", data, 8)[0]


if __name__ == "__main__":
    sys.exit(main())
