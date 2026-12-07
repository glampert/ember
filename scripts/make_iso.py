#!/usr/bin/env python3
# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: make_iso.py
# Brief: Builds a PS2 disc image (ISO9660) that boots one Ember ELF and carries its data, for
#        PCSX2 (ember-run runs an .iso) and Open PS2 Loader. Standard library only.
#
# Derived from quake2-ps2: src/tools/scripts/make_iso.py (the ISO9660 writer: descriptors, path
# tables, directory records that never cross a sector, deterministic time stamps).
# ================================================================================================

"""Create build/ember-disc.iso: a PS2 disc image that boots one ELF.

Layout (all at the disc's root, where a disc boot's executable folder is):
    SYSTEM.CNF             BOOT2 = cdrom0:\\EMBR_000.00;1 - what the BIOS, PCSX2 and OPL boot
    EMBR_000.00            the boot ELF (--boot), named by --boot-name
    *                      the items given, files or folders
    ember-probe.txt        the probe marker (--probe; --no-probe leaves it out)

Run it with ember-run, which boots the image as a disc:

    ember-run run build/ember-disc.iso
    ember-run run build/ember-disc.iso -- --data-probe ember-probe.txt

The game finds its data with fs's disc device (engine/sys/fs/disc_reader.hpp), which matches
names without regard to case or the ";1" version. Names are ISO9660 level 2 in upper case, but
'-' is allowed besides A-Z, 0-9 and '_': only Ember's reader parses the records (the BIOS reads
SYSTEM.CNF and the boot file, OPL reads sectors). The same inputs make the same image, byte for
byte: every time stamp is SOURCE_DATE_EPOCH, or the boot ELF's modification time.
"""

import argparse
import datetime
import os
from pathlib import Path
import re
import struct
import sys
import tempfile

from image_common import DEFAULT_PROBE, MIB, check_output, resolve_output, stage_files


SECTOR_BYTES = 2048
SYSTEM_AREA_SECTORS = 16
CD_MAX_BYTES = 700 * MIB       # an 80-minute CD-R
MAX_FILE_BYTES = (1 << 32) - 1  # one ISO9660 extent

DEFAULT_BOOT_NAME = "EMBR_000.00"
SYSTEM_ID = "PLAYSTATION"
APPLICATION_ID = "EMBER MAKE_ISO.PY"

# ISO9660 level 2 limits: a file identifier of up to 30 characters (name and extension together),
# directory identifiers of up to 31, eight levels of folders. d-characters plus '-'.
NAME_CHARACTERS = re.compile(r"^[A-Z0-9_-]*$")
MAX_FILE_ID_CHARS = 30
MAX_DIR_ID_CHARS = 31
MAX_DIR_DEPTH = 8


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("items", nargs="*", type=Path,
                        help="files or folders to put at the disc's root besides the boot ELF")
    parser.add_argument("--boot", type=Path, required=True,
                        help="the ELF the disc boots, e.g. build/ps2-debug/bin/fs-soak.elf")
    parser.add_argument("-o", "--output", type=Path,
                        help="output image (default: <repo>/build/ember-disc.iso)")
    parser.add_argument("--boot-name", default=DEFAULT_BOOT_NAME,
                        help=f"the boot file's 8.3 name, at most 11 characters; OPL takes it as the "
                             f"game ID (default: {DEFAULT_BOOT_NAME})")
    parser.add_argument("--vmode", choices=("NTSC", "PAL"), default="NTSC",
                        help="SYSTEM.CNF's video mode (default: NTSC)")
    parser.add_argument("--volume", default="EMBER", help="volume identifier (default: EMBER)")
    parser.add_argument("--probe", default=DEFAULT_PROBE,
                        help=f"probe marker file at the root (default: {DEFAULT_PROBE})")
    parser.add_argument("--no-probe", action="store_true", help="write no probe marker")
    parser.add_argument("-f", "--force", action="store_true", help="replace an existing image")
    return parser.parse_args(argv)


# ------------------------------------------------------------------------------------------------
# The tree
# ------------------------------------------------------------------------------------------------

class Entry:
    def __init__(self, name, is_dir=False, source=None, data=None, size=0, boot=False):
        self.name = name
        self.boot = boot  # SYSTEM.CNF and the boot ELF: first on the disc
        self.is_dir = is_dir
        self.source = source
        self.data = data
        self.size = size
        self.children = {}
        self.parent = None
        self.identifier = b""
        self.sector = 0
        self.dir_bytes = 0
        self.number = 0


def identifier(name, is_dir):
    """The ISO9660 identifier of a file or folder name, or a ValueError saying why it has none."""
    upper = name.upper()
    if is_dir:
        if not NAME_CHARACTERS.match(upper) or not 0 < len(upper) <= MAX_DIR_ID_CHARS:
            raise ValueError(f"folder name '{name}' can't go on the disc "
                             f"(A-Z, 0-9, _ and - only, up to {MAX_DIR_ID_CHARS} characters)")
        return upper.encode("ascii")

    stem, _, extension = upper.partition(".")
    if (not NAME_CHARACTERS.match(stem) or not NAME_CHARACTERS.match(extension) or
            not (stem or extension) or len(stem) + len(extension) > MAX_FILE_ID_CHARS):
        raise ValueError(f"file name '{name}' can't go on the disc "
                         f"(A-Z, 0-9, _ and - with at most one '.', up to {MAX_FILE_ID_CHARS} characters)")
    return f"{stem}.{extension};1".encode("ascii")


def sort_key(entry):
    # ECMA-119 9.3: by name, then extension.
    stem, _, rest = entry.identifier.partition(b".")
    return (stem, rest.partition(b";")[0])


def add_entry(directory, entry):
    entry.identifier = identifier(entry.name, entry.is_dir)
    if entry.identifier in directory.children:
        raise ValueError(f"'{entry.name}' and '{directory.children[entry.identifier].name}' have the "
                         f"same name on the disc, which ignores case")
    entry.parent = directory
    directory.children[entry.identifier] = entry
    return entry


def build_tree(boot_elf, boot_name, system_cnf, staging):
    root = Entry("", is_dir=True)
    add_entry(root, Entry("SYSTEM.CNF", data=system_cnf, size=len(system_cnf), boot=True))
    add_entry(root, Entry(boot_name, source=boot_elf, size=boot_elf.stat().st_size, boot=True))

    def add_folder(directory, folder, depth):
        for path in sorted(folder.iterdir()):
            if path.is_dir():
                if depth + 1 > MAX_DIR_DEPTH:
                    raise ValueError(f"'{path.relative_to(staging)}' is nested deeper than "
                                     f"ISO9660's {MAX_DIR_DEPTH} levels")
                add_folder(add_entry(directory, Entry(path.name, is_dir=True)), path, depth + 1)
            else:
                size = path.stat().st_size
                if size > MAX_FILE_BYTES:
                    raise ValueError(f"'{path.relative_to(staging)}' is over 4 GiB, which one "
                                     f"ISO9660 extent can't hold")
                add_entry(directory, Entry(path.name, source=path, size=size))

    add_folder(root, staging, 0)
    return root


def directories_in_order(root):
    """Every folder in path table order: by depth, then parent number, then name. Numbers them."""
    ordered = [root]
    level = [root]
    while level:
        next_level = []
        for directory in level:
            next_level.extend(sorted((e for e in directory.children.values() if e.is_dir), key=sort_key))
        ordered.extend(next_level)
        level = next_level
    for number, directory in enumerate(ordered, start=1):
        directory.number = number
    return ordered


def file_order(root):
    """The files in disc order: the boot files first (the BIOS reads them), then by path."""
    files = []

    def walk(directory, path):
        for entry in sorted(directory.children.values(), key=sort_key):
            if entry.is_dir:
                walk(entry, path + (entry.identifier,))
            else:
                files.append((path + (entry.identifier,), entry))

    walk(root, ())
    files.sort(key=lambda item: (0 if item[1].boot else 1, item[0]))
    return [entry for _, entry in files]


# ------------------------------------------------------------------------------------------------
# ISO9660 structures (ECMA-119)
# ------------------------------------------------------------------------------------------------

def both16(value):
    return struct.pack("<H", value) + struct.pack(">H", value)


def both32(value):
    return struct.pack("<I", value) + struct.pack(">I", value)


def padded(text, length):
    data = text.encode("ascii")
    if len(data) > length:
        raise ValueError(f"'{text}' is longer than its {length}-byte field")
    return data.ljust(length, b" ")


def record_date(when):
    return bytes((when.year - 1900, when.month, when.day, when.hour, when.minute, when.second, 0))


def volume_date(when):
    return when.strftime("%Y%m%d%H%M%S").encode("ascii") + b"00" + b"\x00"


UNUSED_VOLUME_DATE = b"0" * 16 + b"\x00"


def sectors(byte_count):
    return (byte_count + SECTOR_BYTES - 1) // SECTOR_BYTES


def record_bytes(identifier_bytes):
    length = 33 + identifier_bytes
    return length + (length & 1)


def directory_record(sector, size, is_dir, ident, when):
    length = record_bytes(len(ident))
    record = (bytes((length, 0)) + both32(sector) + both32(size) + record_date(when) +
              bytes((0x02 if is_dir else 0x00, 0, 0)) + both16(1) + bytes((len(ident),)) + ident)
    return record.ljust(length, b"\x00")


def directory_listing(directory):
    """(identifier, entry) pairs of a folder's extent, "." and ".." first."""
    listing = [(b"\x00", directory), (b"\x01", directory.parent or directory)]
    listing.extend((e.identifier, e) for e in sorted(directory.children.values(), key=sort_key))
    return listing


def directory_bytes(directory):
    # A record never crosses a sector: one that doesn't fit starts the next.
    used = 0
    for ident, _ in directory_listing(directory):
        length = record_bytes(len(ident))
        if used % SECTOR_BYTES + length > SECTOR_BYTES:
            used += SECTOR_BYTES - used % SECTOR_BYTES
        used += length
    return sectors(used) * SECTOR_BYTES


def directory_extent(directory, when):
    data = bytearray()
    for ident, entry in directory_listing(directory):
        record = directory_record(entry.sector, entry.dir_bytes if entry.is_dir else entry.size,
                                  entry.is_dir, ident, when)
        if len(data) % SECTOR_BYTES + len(record) > SECTOR_BYTES:
            data.extend(bytes(SECTOR_BYTES - len(data) % SECTOR_BYTES))
        data.extend(record)
    return bytes(data).ljust(directory.dir_bytes, b"\x00")


def path_table(directories, big_endian):
    order = ">" if big_endian else "<"
    table = bytearray()
    for directory in directories:
        ident = directory.identifier if directory.parent else b"\x00"
        parent = directory.parent.number if directory.parent else 1
        table.extend(bytes((len(ident), 0)) + struct.pack(order + "IH", directory.sector, parent))
        table.extend(ident)
        if len(ident) & 1:
            table.append(0)
    return bytes(table)


def primary_volume_descriptor(volume, total_sectors, path_table_bytes, l_table_sector, m_table_sector, root,
                              when):
    descriptor = (bytes((1,)) + b"CD001" + bytes((1, 0)) + padded(SYSTEM_ID, 32) + padded(volume, 32) +
                  bytes(8) + both32(total_sectors) + bytes(32) + both16(1) + both16(1) +
                  both16(SECTOR_BYTES) + both32(path_table_bytes) +
                  struct.pack("<I", l_table_sector) + struct.pack("<I", 0) +
                  struct.pack(">I", m_table_sector) + struct.pack(">I", 0) +
                  directory_record(root.sector, root.dir_bytes, True, b"\x00", when) +
                  padded("", 128) + padded("", 128) + padded("", 128) + padded(APPLICATION_ID, 128) +
                  padded("", 37) + padded("", 37) + padded("", 37) +
                  volume_date(when) + volume_date(when) + UNUSED_VOLUME_DATE + volume_date(when) +
                  bytes((1, 0)))
    assert len(descriptor) == 883, len(descriptor)
    return descriptor.ljust(SECTOR_BYTES, b"\x00")


def terminator_descriptor():
    return (bytes((255,)) + b"CD001" + bytes((1,))).ljust(SECTOR_BYTES, b"\x00")


# ------------------------------------------------------------------------------------------------
# Writing and checking the image
# ------------------------------------------------------------------------------------------------

def layout(root):
    """Places every structure and file; returns what writing the image needs."""
    directories = directories_in_order(root)
    for directory in directories:
        directory.dir_bytes = directory_bytes(directory)

    # A path table's size depends only on the names, not on where the folders go.
    path_table_bytes = len(path_table(directories, False))
    l_table_sector = SYSTEM_AREA_SECTORS + 2  # after the primary descriptor and the terminator
    m_table_sector = l_table_sector + sectors(path_table_bytes)
    sector = m_table_sector + sectors(path_table_bytes)

    for directory in directories:
        directory.sector = sector
        sector += directory.dir_bytes // SECTOR_BYTES

    files = file_order(root)
    for entry in files:
        # An empty file takes no sector.
        entry.sector = sector if entry.size > 0 else 0
        sector += sectors(entry.size)

    return directories, files, path_table_bytes, l_table_sector, m_table_sector, sector


def copy_file(entry, out):
    if entry.data is not None:
        out.write(entry.data)
        copied = len(entry.data)
    else:
        copied = 0
        with open(entry.source, "rb") as source:
            while chunk := source.read(MIB):
                out.write(chunk)
                copied += len(chunk)
    if copied != entry.size:
        raise ValueError(f"{entry.source} changed size while the image was written")
    out.write(bytes(sectors(copied) * SECTOR_BYTES - copied))


def write_image(root, volume, out, when):
    directories, files, path_table_bytes, l_table_sector, m_table_sector, total_sectors = layout(root)

    out.write(bytes(SYSTEM_AREA_SECTORS * SECTOR_BYTES))
    out.write(primary_volume_descriptor(volume, total_sectors, path_table_bytes, l_table_sector,
                                        m_table_sector, root, when))
    out.write(terminator_descriptor())
    for big_endian in (False, True):
        table = path_table(directories, big_endian)
        out.write(table.ljust(sectors(path_table_bytes) * SECTOR_BYTES, b"\x00"))
    for directory in directories:
        out.write(directory_extent(directory, when))
    for entry in files:
        copy_file(entry, out)

    if out.tell() != total_sectors * SECTOR_BYTES:
        raise AssertionError("the image's size doesn't match its layout")
    return total_sectors, len(files)


def read_back(image):
    """Every path on the image with its size (None for a folder), read as a disc reader would:
    from the primary descriptor's root record, record by record."""
    found = {}
    with open(image, "rb") as disc:
        def read_sector(lba):
            disc.seek(lba * SECTOR_BYTES)
            return disc.read(SECTOR_BYTES)

        pvd = read_sector(SYSTEM_AREA_SECTORS)
        if pvd[0] != 1 or pvd[1:6] != b"CD001":
            raise ValueError("the image has no primary volume descriptor at sector 16")

        def walk(lba, size, prefix):
            for index in range(sectors(size)):
                sector = read_sector(lba + index)
                offset = 0
                while offset < SECTOR_BYTES and sector[offset] != 0:
                    length = sector[offset]
                    record = sector[offset:offset + length]
                    offset += length
                    name_bytes = record[32]
                    name = record[33:33 + name_bytes]
                    if name in (b"\x00", b"\x01"):
                        continue
                    child_lba, child_size = struct.unpack_from("<I", record, 2)[0], struct.unpack_from("<I", record, 10)[0]
                    text = name.split(b";")[0].decode("ascii").rstrip(".").lower()
                    path = prefix + text
                    if record[25] & 0x02:
                        found[path + "/"] = None
                        walk(child_lba, child_size, path + "/")
                    else:
                        found[path] = child_size

        root = pvd[156:156 + 34]
        walk(struct.unpack_from("<I", root, 2)[0], struct.unpack_from("<I", root, 10)[0], "")
    return found


def check_image(image, root):
    """Compares the image's tree, read back, with what was meant to go on it."""
    expected = {}

    def walk(directory, prefix):
        for entry in directory.children.values():
            name = entry.name.lower()
            if entry.is_dir:
                expected[prefix + name + "/"] = None
                walk(entry, prefix + name + "/")
            else:
                expected[prefix + name] = entry.size

    walk(root, "")
    found = read_back(image)
    if found != expected:
        missing = sorted(set(expected) - set(found))
        extra = sorted(set(found) - set(expected))
        wrong = sorted(p for p in set(found) & set(expected) if found[p] != expected[p])
        raise ValueError(f"the image does not hold what was staged: missing {missing}, unexpected {extra}, "
                         f"wrong sizes {wrong}")


def system_cnf(boot_name, vmode):
    return (f"BOOT2 = cdrom0:\\{boot_name};1\r\n"
            f"VER = 1.00\r\n"
            f"VMODE = {vmode}\r\n").encode("ascii")


def create_image(args):
    boot_elf = args.boot.expanduser().resolve()
    if not boot_elf.is_file() or boot_elf.read_bytes()[:4] != b"\x7fELF":
        raise ValueError(f"{boot_elf} is not an ELF")
    boot_name = args.boot_name.upper()
    if len(boot_name) > 11 or identifier(boot_name, False).count(b".") != 1:
        raise ValueError(f"boot name '{args.boot_name}' must be an 8.3 name of at most 11 characters")
    if not re.match(r"^[A-Z0-9_]{1,32}$", args.volume.upper()):
        raise ValueError("--volume must be 1 to 32 of A-Z, 0-9 and _")

    output = resolve_output(args.output, "ember-disc.iso")
    check_output(output, args.force)
    output.parent.mkdir(parents=True, exist_ok=True)

    # The boot ELF's time stamps every record, so the same inputs make the same image.
    stamp = int(os.environ.get("SOURCE_DATE_EPOCH", int(boot_elf.stat().st_mtime)))
    when = datetime.datetime.fromtimestamp(stamp, datetime.timezone.utc)

    with tempfile.TemporaryDirectory(prefix=".ember-iso-", dir=output.parent) as temporary:
        working = Path(temporary)
        staging = working / "files"
        staging.mkdir()
        stage_files(args.items, "", None if args.no_probe else args.probe, staging)

        root = build_tree(boot_elf, boot_name, system_cnf(boot_name, args.vmode), staging)
        image = working / "disc.iso"
        with open(image, "wb") as out:
            total_sectors, file_count = write_image(root, args.volume.upper(), out, when)
        check_image(image, root)

        image.chmod(0o644)
        if args.force:
            os.replace(image, output)
        else:
            os.link(image, output)  # fails, rather than replacing, if one appeared meanwhile

    image_bytes = total_sectors * SECTOR_BYTES
    print(f"Created {output}: {file_count} files, {image_bytes / MIB:.1f} MiB, "
          f"booting cdrom0:\\{boot_name};1 ({boot_elf.name}).")
    for path in sorted(read_back(output)):
        print(f"  {path}")
    if image_bytes > CD_MAX_BYTES:
        print("Over 700 MiB: too big for a CD, so OPL's DVD folder rather than CD.")


def main(argv=None):
    args = parse_args(argv)
    try:
        create_image(args)
    except (OSError, ValueError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
