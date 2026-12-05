#!/usr/bin/env python3
"""Build a roco_os root filesystem image from a manifest.

Manifest lines (blank lines and ``#`` comments are ignored):

    include <another.manifest>
    dir /path
    txt /path <host-file>
    exe /path <host-elf>
    exe-large /path <host-elf>
    exe-builder /path <host-elf>

``exe`` selects the legacy 32 KiB text / 8 KiB data layout. ``exe-large``
forces header flag 3 and the extended 64 KiB text / 16 KiB data layout, and
is required when a large program has no .data or .bss section to inspect.
A plain ``exe`` whose .data/.bss lies in the extended data window is also
packed as large. ``exe-builder`` forces header flag 5 and the 256 KiB text /
64 KiB data builder layout used by self-hosting tools.

Paths are absolute and every parent directory must be declared. Entries
are sorted so directories are created before their children. ``include`` is
resolved relative to the including manifest.

``exe`` files are packed into the flat roco executable format used by the
kernel loader: a four-word header (magic, text words, data words, flags)
followed by word-aligned text and initialized-data images. The generated
assembly defines the ``rootfs_*`` symbols consumed by ``fs_init()``.

The output must fit the kernel's fixed tables: 63 non-root entries, 8192
bytes of names, and a 192 KiB data arena.
"""

import argparse
import struct
import sys
from pathlib import Path

BASE = 0x00400000
PAGE = 4096
TEXT_PAGES = 8
DATA_PAGES = 2
LARGE_TEXT_PAGES = 16
LARGE_DATA_PAGES = 4
BUILDER_TEXT_PAGES = 128
BUILDER_DATA_PAGES = 16
EXEC_MAGIC = 0x4F434F52
EXEC_FLAG_VALID = 1
EXEC_FLAG_LARGE = 2
EXEC_FLAG_BUILDER = 4
TYPE_FILE = 1
TYPE_DIR = 2
MAX_NAME = 24
MAX_PATH = 96
# Keep these in sync with FS_MAX_INODES, rootfs_names, and rootfs_data in
# kernel.c/fs.c. The root directory is implicit, so only 63 entries remain.
MAX_ENTRIES = 63
MAX_NAMES_BYTES = 8192
MAX_DATA_BYTES = 0x30000


def read_elf(path):
    """Read the allocated sections of an ELF32 little-endian executable.

    Args:
        path: Host path to the linked RV32 ELF.

    Returns:
        A tuple of (entry address, {section name: (address, size, bytes)}).

    Raises:
        ValueError: The file is not a linked RV32 executable or a section is
            truncated.
    """
    data = path.read_bytes()
    if data[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("expected ELF32 little-endian image")
    header = struct.unpack_from("<16sHHIIIIIHHHHHH", data)
    _, kind, machine, _, entry, _, shoff, _, _, _, _, shsize, shnum, names = header
    if kind != 2 or machine != 243 or shsize != 40:
        raise ValueError("expected a linked RV32 executable")
    sections = [struct.unpack_from("<10I", data, shoff + i * shsize) for i in range(shnum)]
    names_offset, names_size = sections[names][4:6]
    strings = data[names_offset : names_offset + names_size]
    alloc = {}
    for name_offset, typ, flags, addr, off, size, *_ in sections:
        if not flags & 2 or not size:
            continue
        name = strings[name_offset : strings.index(0, name_offset)].decode("ascii")
        payload = b"" if typ == 8 else data[off : off + size]
        if typ != 8 and len(payload) != size:
            raise ValueError(f"truncated {name}")
        alloc[name] = (addr, size, payload)
    return entry, alloc


def pack_exec(path, force_large=False, force_builder=False):
    """Pack one linked user program into the flat roco executable format.

    Args:
        path: Host path to the program ELF.
        force_large: Nonzero to require the extended process layout.
        force_builder: Nonzero to require the 256 KiB builder layout.

    Returns:
        Header plus word-aligned text and initialized data.

    Raises:
        ValueError: The entry point, section layout, or region size is wrong.
    """
    entry, sections = read_elf(path)
    if entry != BASE or sections.get(".text", (0,))[0] != BASE:
        raise ValueError("entry and .text must start at 0x00400000")
    extended_data = BASE + LARGE_TEXT_PAGES * PAGE
    large = force_large or any(
        sections.get(name, (0,))[0] >= extended_data
        for name in (".data", ".bss"))
    if force_builder:
        text_pages = BUILDER_TEXT_PAGES
        data_pages = BUILDER_DATA_PAGES
    else:
        text_pages = LARGE_TEXT_PAGES if large else TEXT_PAGES
        data_pages = LARGE_DATA_PAGES if large else DATA_PAGES
    data_page = BASE + text_pages * PAGE
    text, data = bytearray(), bytearray()
    for name, (addr, size, payload) in sections.items():
        if name in (".text", ".rodata"):
            target, page, capacity = text, BASE, text_pages * PAGE
        elif name in (".data", ".bss"):
            target, page, capacity = data, data_page, data_pages * PAGE
        else:
            raise ValueError(f"unsupported allocated section {name}")
        offset = addr - page
        if offset < 0 or offset + size > capacity:
            raise ValueError(f"{name} does not fit its {capacity // 1024} KiB region")
        if payload:
            target.extend(b"\0" * max(0, offset + len(payload) - len(target)))
            target[offset : offset + len(payload)] = payload
    text.extend(b"\0" * (-len(text) % 4))
    data.extend(b"\0" * (-len(data) % 4))
    if force_builder:
        flags = EXEC_FLAG_VALID | EXEC_FLAG_BUILDER
    else:
        flags = EXEC_FLAG_VALID | (EXEC_FLAG_LARGE if large else 0)
    header = struct.pack("<4I", EXEC_MAGIC, len(text) // 4, len(data) // 4, flags)
    return header + bytes(text) + bytes(data)


def parse_manifest(path, entries, seen_manifests, search_dirs):
    """Recursively parse a manifest into (path, kind, payload) entries.

    Args:
        path: Manifest to read.
        entries: Accumulator list for parsed entries.
        seen_manifests: Set used to reject recursive includes.
        search_dirs: Extra directories searched for host files.

    Raises:
        ValueError: A line is malformed or an include cycle is found.
    """
    path = path.resolve()
    if path in seen_manifests:
        raise ValueError(f"recursive manifest include: {path}")
    seen_manifests.add(path)
    base = path.parent
    for number, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split(None, 2)
        kind = parts[0]
        if kind == "include":
            if len(parts) != 2:
                raise ValueError(f"{path}:{number}: include needs one path")
            parse_manifest(base / parts[1], entries, seen_manifests,
                             search_dirs)
            continue
        if len(parts) < 2:
            raise ValueError(f"{path}:{number}: missing path")
        target = parts[1]
        if not target.startswith("/"):
            raise ValueError(f"{path}:{number}: filesystem paths must be absolute")
        if target != "/" and target.endswith("/"):
            raise ValueError(f"{path}:{number}: trailing slash")
        for component in target.strip("/").split("/"):
            if not component or len(component) >= MAX_NAME:
                raise ValueError(f"{path}:{number}: bad path component {component!r}")
        if len(target) >= MAX_PATH:
            raise ValueError(f"{path}:{number}: path is too long")
        if kind == "dir":
            if len(parts) != 2:
                raise ValueError(f"{path}:{number}: dir takes one path")
            payload = b""
        elif kind in ("txt", "exe", "exe-large", "exe-builder"):
            if len(parts) != 3:
                raise ValueError(f"{path}:{number}: {kind} needs a host file")
            source = find_host_file(parts[2], base, search_dirs)
            if kind == "txt":
                payload = source.read_bytes()
            else:
                payload = pack_exec(source,
                                    force_large=(kind == "exe-large"),
                                    force_builder=(kind == "exe-builder"))
        else:
            raise ValueError(f"{path}:{number}: unknown manifest entry {kind!r}")
        entries.append((target, TYPE_DIR if kind == "dir" else TYPE_FILE, payload))


def find_host_file(name, base, search_dirs):
    """Resolve a manifest host-file reference.

    Absolute names win; relative names are tried in the manifest's directory
    and then each ``-I`` search directory.

    Args:
        name: Host file name from the manifest.
        base: Directory containing the manifest.
        search_dirs: Extra search directories.

    Returns:
        The first matching path, or ``base / name`` when none exists (the
        caller reports the read error).
    """
    candidate = Path(name)
    if candidate.is_absolute():
        return candidate
    for directory in [base] + search_dirs:
        found = directory / name
        if found.is_file():
            return found
    return base / name


def normalize(entries):
    """Validate entry names and parent ordering, then sort for creation.

    Args:
        entries: Parsed (path, kind, payload) tuples.

    Returns:
        Entries sorted by depth and path so directories precede children.

    Raises:
        ValueError: The entry count is too large, a path is duplicated, or a
            parent directory was not declared.
    """
    if len(entries) > MAX_ENTRIES:
        raise ValueError(
            f"{len(entries)} entries exceed the kernel's {MAX_ENTRIES}-entry inode table")
    seen = {}
    for path, kind, payload in entries:
        if path == "/":
            raise ValueError("the root directory is implicit")
        if path in seen:
            raise ValueError(f"duplicate path {path}")
        seen[path] = kind
    for path, kind, payload in entries:
        parent = path.rsplit("/", 1)[0] or "/"
        if parent != "/" and seen.get(parent) != TYPE_DIR:
            raise ValueError(f"{path}: parent {parent} is not a declared directory")
    return sorted(entries, key=lambda entry: (entry[0].count("/"), entry[0]))


def emit(entries, output):
    """Write the packed filesystem as assembly expected by the kernel.

    Args:
        entries: Validated, parent-first entries.
        output: Assembly path to write.

    Raises:
        ValueError: Packed names or data exceed the kernel's arrays.
    """
    names = bytearray()
    blobs = bytearray()
    rows = []
    for path, kind, payload in entries:
        name_offset = len(names)
        names += path.encode("utf-8") + b"\0"
        data_offset = len(blobs)
        blobs += payload
        blobs += b"\0" * (-len(blobs) % 4)
        rows.append((name_offset, kind, len(payload), data_offset))

    if len(names) > MAX_NAMES_BYTES:
        raise ValueError(
            f"packed names need {len(names)} bytes, limit is {MAX_NAMES_BYTES}")
    if len(blobs) > MAX_DATA_BYTES:
        raise ValueError(
            f"packed data needs {len(blobs)} bytes, limit is {MAX_DATA_BYTES}")

    lines = [".section .rodata", ".balign 4"]
    lines += [".globl rootfs_count", "rootfs_count:", f"    .word {len(rows)}"]
    lines += [".globl rootfs_entries", "rootfs_entries:"]
    for row in rows:
        lines.append("    .word %d, %d, %d, %d" % row)
    lines += [".globl rootfs_names", "rootfs_names:"]
    for path, _, _ in entries:
        escaped = path.replace("\\", "\\\\").replace('"', '\\"')
        lines.append(f'    .asciz "{escaped}"')
    lines += [".balign 4", ".globl rootfs_data", "rootfs_data:"]
    if blobs:
        for offset in range(0, len(blobs), 4):
            value = struct.unpack_from("<I", blobs, offset)[0]
            lines.append(f"    .word 0x{value:08x}")
    else:
        lines.append("    .word 0")
    output.write_text("\n".join(lines) + "\n", encoding="ascii")


def main():
    """Parse command-line arguments and build one rootfs assembly file."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("-o", "--output", type=Path, required=True)
    parser.add_argument("-I", "--search-dir", type=Path, action="append",
                        default=[], help="extra host-file search directory")
    args = parser.parse_args()
    entries = []
    try:
        parse_manifest(args.manifest, entries, set(), args.search_dir)
        entries = normalize(entries)
        emit(entries, args.output)
    except (ValueError, OSError) as exc:
        sys.exit(f"{args.manifest}: {exc}")


if __name__ == "__main__":
    main()
