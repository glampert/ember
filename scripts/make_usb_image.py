#!/usr/bin/env python3
# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: make_usb_image.py
# Brief: Builds a raw MBR/FAT32 image for PCSX2's emulated USB mass storage device (macOS,
#        hdiutil), holding a preset's ELFs, any extra files and a probe marker for --data-probe.
#
# Derived from quake2-ps2: src/tools/scripts/make_usb_image.py.
# ================================================================================================

"""Create build/ember-usb.img: a raw MBR/FAT32 image for PCSX2's USB mass storage device.

Default layout (the volume root, or --folder):
    *.elf                  the preset's ELFs (build/<preset>/bin), or the items given
    ember-probe.txt        the probe marker (--probe; --no-probe leaves it out)

In PCSX2 select the image as the USB Mass Storage Device's backing file (Settings > Controllers >
USB Port, Mass Storage Device; in PCSX2.ini [USB1]/[USB2] Type = Msd, Msd_ImagePathMsd = <image>),
then run an ELF with --boot-profile usb:

    ember-run run build/ps2-debug/bin/fs-soak.elf -- --boot-profile usb --data-probe ember-probe.txt

Leave free space for what a run writes (fs-soak's pattern file is 64 MiB by default). Exit PCSX2
before replacing an image it has attached. macOS only: hdiutil makes the image.
"""

import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from image_common import (DEFAULT_PROBE, MIB, CheckOutput, DefaultItems, MeasurePayload, Publish,
                          ResolveOutput, StageFiles)


MIN_SIZE_MIB = 256


def ParseArgs(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("items", nargs="*", type=Path,
                        help="files or folders to copy (default: build/<preset>/bin/*.elf)")
    parser.add_argument("--preset", default="ps2-debug",
                        help="build preset whose ELFs are the default items (default: ps2-debug)")
    parser.add_argument("-o", "--output", type=Path,
                        help="output image (default: <repo>/build/ember-usb.img)")
    parser.add_argument("--folder", default="",
                        help="folder on the volume for the items and probe, e.g. APPS/EMBER "
                             "(default: the root)")
    parser.add_argument("--probe", default=DEFAULT_PROBE,
                        help=f"probe marker file, relative to --folder (default: {DEFAULT_PROBE})")
    parser.add_argument("--no-probe", action="store_true", help="write no probe marker")
    parser.add_argument("--free-mib", type=int, default=128,
                        help="free space to leave for files a run writes (default: 128)")
    parser.add_argument("--size-mib", type=int,
                        help=f"image size in MiB; default: payload plus free space, at least "
                             f"{MIN_SIZE_MIB}")
    parser.add_argument("--volume", default="EMBER", help="FAT volume label (default: EMBER)")
    parser.add_argument("-f", "--force", action="store_true", help="replace an existing image")
    return parser.parse_args(argv)


def ImageSizeMib(payloadBytes, entries, freeMib, requestedSize):
    # Cluster slack and FAT metadata on top of the payload, then the free space a run writes into.
    overhead = entries * 32768 + max(16 * MIB, payloadBytes // 20)
    minimumSize = max(MIN_SIZE_MIB, (payloadBytes + overhead + freeMib * MIB + MIB - 1) // MIB)
    if requestedSize is not None:
        if requestedSize < minimumSize:
            raise ValueError(f"--size-mib is too small; this payload needs at least {minimumSize} MiB")
        return requestedSize
    return ((minimumSize + 31) // 32) * 32


def CreateImage(args):
    hdiutil = shutil.which("hdiutil")
    if hdiutil is None:
        raise ValueError("hdiutil is required; this script creates images on macOS")
    if args.free_mib < 0:
        raise ValueError("--free-mib must not be negative")
    if len(args.volume) > 11 or not args.volume.isascii() or not args.volume.replace("_", "").isalnum():
        raise ValueError("--volume must be at most 11 letters, digits or underscores")

    items = args.items or DefaultItems(args.preset)
    output = ResolveOutput(args.output, "ember-usb.img")
    CheckOutput(output, args.force)
    output.parent.mkdir(parents=True, exist_ok=True)

    # Staging and the image share the output's file system, so publishing is a rename.
    with tempfile.TemporaryDirectory(prefix=".ember-usb-", dir=output.parent) as temporary:
        working = Path(temporary)
        staging = working / "files"
        staging.mkdir()
        StageFiles(items, args.folder, None if args.no_probe else args.probe, staging)
        payloadBytes, entries = MeasurePayload(staging)
        sizeMib = ImageSizeMib(payloadBytes, entries, args.free_mib, args.size_mib)

        rawImage = working / "usb.cdr"
        print(f"Creating a {sizeMib} MiB FAT32 image ({payloadBytes / MIB:.1f} MiB of files)...",
              flush=True)
        subprocess.run([hdiutil, "create", "-size", f"{sizeMib}m", "-fs", "MS-DOS FAT32",
                        "-layout", "MBRSPUD", "-volname", args.volume, "-srcfolder", str(staging),
                        "-format", "UDTO", "-nospotlight", str(rawImage)],
                       check=True, capture_output=True, text=True)
        if rawImage.stat().st_size != sizeMib * MIB:
            raise ValueError("hdiutil's output is not the requested raw image size")
        Publish(rawImage, output, args.force)

        print(f"Created {output}")
        for path in sorted(staging.rglob("*")):
            suffix = "/" if path.is_dir() else ""
            print(f"  {path.relative_to(staging).as_posix()}{suffix}")


def Main(argv=None):
    args = ParseArgs(argv)
    try:
        CreateImage(args)
    except subprocess.CalledProcessError as error:
        detail = (error.stderr or error.stdout or "no diagnostic output").strip()
        print(f"error: hdiutil failed (exit {error.returncode}): {detail}", file=sys.stderr)
        return 1
    except (OSError, ValueError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(Main())
