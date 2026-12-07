#!/usr/bin/env python3
# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: make_hdd_image.py
# Brief: Builds an APA/PFS hard disk image for PCSX2's emulated DEV9 HDD with pfsshell: the
#        standard system partitions plus a PFS game partition holding a preset's ELFs, any extra
#        files and a probe marker for --data-probe.
# ================================================================================================

"""Create build/ember-hdd.img: an APA-partitioned disk for PCSX2's DEV9 HDD.

Partitions: __mbr, __net, __system, __sysconf and __common (pfsshell's 'initialize', as a
console's HDD utility makes them), then the game partition (--partition, default +EMBER) with:
    *.elf                  the preset's ELFs (build/<preset>/bin), or the items given
    ember-probe.txt        the probe marker (--probe; --no-probe leaves it out)

fs's HDD search tries every main PFS partition, so the system partitions are its first misses:
with no probe the first of them already "holds the data", which is why the marker exists.

In PCSX2 enable the HDD and select the image (Settings > Network & HDD; in PCSX2.ini
[DEV9/Hdd] HddEnable = true, HddFile = <image>), then run an ELF with --boot-profile hdd:

    ember-run run build/ps2-debug/bin/fs-soak.elf -- --boot-profile hdd --data-probe ember-probe.txt

The image is a sparse file: --disk-gib sets its size, not what it takes on the host. Needs
pfsshell (https://github.com/ps2homebrew/pfsshell): --pfsshell, $PFSSHELL, the PATH, or
$PS2DEV/bin/pfsshell. Exit PCSX2 before replacing an image it has attached.
"""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from image_common import (DEFAULT_PROBE, MIB, check_output, default_items, measure_payload,
                          publish, resolve_output, stage_files)


GIB = 1024 * MIB
SYSTEM_PARTITIONS_MIB = 128 + 128 + 256 + 512 + 1024  # __mbr, __net, __system, __sysconf, __common
MIN_PARTITION_MIB = 128   # pfsshell's smallest main partition
MAX_PARTITION_MIB = 32768  # and its largest
PFS_ZONE_BYTES = 8192
# pfsshell reports a blank disk this way when it is selected, before 'initialize' formats it.
BLANK_DISK_ERROR = "Unable to open hdd0:"


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("items", nargs="*", type=Path,
                        help="files or folders to copy (default: build/<preset>/bin/*.elf)")
    parser.add_argument("--preset", default="ps2-debug",
                        help="build preset whose ELFs are the default items (default: ps2-debug)")
    parser.add_argument("-o", "--output", type=Path,
                        help="output image (default: <repo>/build/ember-hdd.img)")
    parser.add_argument("--partition", default="+EMBER",
                        help="the game partition's name (default: +EMBER)")
    parser.add_argument("--folder", default="",
                        help="folder in the partition for the items and probe, e.g. APPS/EMBER "
                             "(default: the root)")
    parser.add_argument("--probe", default=DEFAULT_PROBE,
                        help=f"probe marker file, relative to --folder (default: {DEFAULT_PROBE})")
    parser.add_argument("--no-probe", action="store_true", help="write no probe marker")
    parser.add_argument("--free-mib", type=int, default=256,
                        help="free space in the partition for files a run writes (default: 256)")
    parser.add_argument("--disk-gib", type=int, default=8,
                        help="disk size in GiB, a sparse file (default: 8)")
    parser.add_argument("--pfsshell", type=Path, help="the pfsshell executable")
    parser.add_argument("-f", "--force", action="store_true", help="replace an existing image")
    return parser.parse_args(argv)


def find_pfsshell(explicit):
    candidates = [explicit, os.environ.get("PFSSHELL"), shutil.which("pfsshell")]
    if os.environ.get("PS2DEV"):
        candidates.append(Path(os.environ["PS2DEV"]) / "bin" / "pfsshell")
    for candidate in candidates:
        if candidate and Path(candidate).is_file() and os.access(candidate, os.X_OK):
            return Path(candidate)
    raise ValueError("pfsshell not found; build it from https://github.com/ps2homebrew/pfsshell "
                     "and pass --pfsshell, set $PFSSHELL, or put it on the PATH or in $PS2DEV/bin")


def partition_size_mib(payload_bytes, entries, free_mib):
    # Every file and folder takes at least a zone; PFS keeps its log and bitmaps in the partition.
    needed = (payload_bytes + entries * PFS_ZONE_BYTES) // MIB + free_mib + 16
    size = MIN_PARTITION_MIB
    while size < needed:
        size *= 2
    if size > MAX_PARTITION_MIB:
        raise ValueError(f"the partition would need {size} MiB; pfsshell makes at most "
                         f"{MAX_PARTITION_MIB} MiB")
    return size


def quote(text):
    if '"' in text:
        raise ValueError(f"pfsshell cannot quote {text}")
    return f'"{text}"'


def run_pfsshell(pfsshell, work_dir, commands):
    script = "\n".join(commands + ["exit"]) + "\n"
    result = subprocess.run([str(pfsshell)], input=script, cwd=work_dir, capture_output=True,
                            text=True)
    errors = [line for line in result.stderr.splitlines()
              if ("(!)" in line and BLANK_DISK_ERROR not in line) or "unknown command" in line]
    if result.returncode != 0 or errors:
        detail = "\n".join(errors) or result.stderr.strip() or f"exit {result.returncode}"
        raise ValueError(f"pfsshell failed:\n{detail}")
    return result.stdout


def write_commands(image, partition, partition_mib, staging):
    commands = [f"device {quote(str(image))}", "initialize yes",
                f"mkpart {quote(partition)} {partition_mib}M PFS", f"mount {quote(partition)}"]
    for directory, folders, files in os.walk(staging):
        folders.sort()
        relative = Path(directory).relative_to(staging)
        here = "/" + relative.as_posix() if relative.parts else "/"
        commands.append(f"cd {quote(here)}")
        commands.extend(f"mkdir {quote(name)}" for name in folders)
        if files:
            commands.append(f"lcd {quote(directory)}")
            commands.extend(f"put {quote(name)}" for name in sorted(files))
    commands.append("umount")
    return commands


def list_partition(pfsshell, work_dir, image, partition, staging):
    """Reads the partition back: {"/path/name": size, "/path/folder/": None}."""
    folders = ["/"] + ["/" + path.relative_to(staging).as_posix()
                       for path in sorted(staging.rglob("*")) if path.is_dir()]
    commands = [f"device {quote(str(image))}", f"mount {quote(partition)}"]
    for folder in folders:
        commands += [f"cd {quote(folder)}", f"ls -l"]
    commands.append("umount")
    output = run_pfsshell(pfsshell, work_dir, commands)

    # Each 'ls -l' line: mode, size, date, time, name ("name/" for a folder).
    found = {}
    listing = iter(folders)
    folder = None
    for line in output.splitlines():
        fields = line.split(None, 4)
        if len(fields) != 5 or not fields[0].startswith(("d", "-")) or not fields[1].isdigit():
            continue
        name = fields[4]
        if name == "./":
            folder = next(listing)
            continue
        if name == "../" or folder is None:
            continue
        prefix = folder if folder.endswith("/") else folder + "/"
        found[prefix + name] = None if name.endswith("/") else int(fields[1])
    return found


def verify(found, staging):
    for path in sorted(staging.rglob("*")):
        key = "/" + path.relative_to(staging).as_posix() + ("/" if path.is_dir() else "")
        expected = None if path.is_dir() else path.stat().st_size
        if key not in found or found[key] != expected:
            raise ValueError(f"the partition does not hold {key} as staged "
                             f"(found {found.get(key, 'nothing')}, expected {expected})")


def create_image(args):
    pfsshell = find_pfsshell(args.pfsshell)
    if args.free_mib < 0:
        raise ValueError("--free-mib must not be negative")
    if not args.partition or len(args.partition) > 32 or any(c in args.partition for c in ' ",/\\:'):
        raise ValueError("--partition must be 1 to 32 characters, without spaces, quotes, commas, "
                         "slashes or colons")

    items = args.items or default_items(args.preset)
    output = resolve_output(args.output, "ember-hdd.img")
    check_output(output, args.force)
    output.parent.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix=".ember-hdd-", dir=output.parent) as temporary:
        working = Path(temporary)
        staging = working / "files"
        staging.mkdir()
        stage_files(items, args.folder, None if args.no_probe else args.probe, staging)
        payload_bytes, entries = measure_payload(staging)
        partition_mib = partition_size_mib(payload_bytes, entries, args.free_mib)
        if SYSTEM_PARTITIONS_MIB + partition_mib > args.disk_gib * 1024:
            raise ValueError(f"--disk-gib {args.disk_gib} cannot hold the system partitions and a "
                             f"{partition_mib} MiB game partition")

        image = working / "hdd.img"
        with open(image, "wb") as file:
            file.truncate(args.disk_gib * GIB)  # sparse: only what pfsshell writes takes space

        print(f"Creating a {args.disk_gib} GiB APA disk with a {partition_mib} MiB PFS partition "
              f"{args.partition} ({payload_bytes / MIB:.1f} MiB of files)...", flush=True)
        commands = write_commands(image, args.partition, partition_mib, staging)
        run_pfsshell(pfsshell, working, commands)
        verify(list_partition(pfsshell, working, image, args.partition, staging), staging)
        publish(image, output, args.force)

        print(f"Created {output}")
        for path in sorted(staging.rglob("*")):
            suffix = "/" if path.is_dir() else ""
            print(f"  {args.partition}:/{path.relative_to(staging).as_posix()}{suffix}")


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
