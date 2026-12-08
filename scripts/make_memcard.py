#!/usr/bin/env python3
# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: make_memcard.py
# Brief: Writes a blank (erased, unformatted) 8 MB PS2 memory card image for PCSX2: a scratch
#        card that save-test formats through the engine, so no test touches the user's own cards.
# ================================================================================================

"""Create build/pcsx2-memcards/ember-card-1.ps2: a blank 8 MB PS2 memory card for PCSX2.

The image is what a new card holds before its first format: every byte 0xFF (erased flash), in
PCSX2's raw layout of 16384 pages of 512 data bytes plus 16 ECC bytes (8,650,752 bytes). libmc
reports it as unformatted (mcGetInfo -2) until the engine formats it (save-test --format).

PCSX2 reads cards from [Folders] MemoryCards and [MemoryCards] SlotN_Filename in PCSX2.ini.
testing.md has the procedure: back the ini up, point the folder at build/pcsx2-memcards/,
enable the slots a run needs, and restore the ini afterwards. Exit PCSX2 before replacing a card
it has open.

    scripts/make_memcard.py                                   # build/pcsx2-memcards/ember-card-1.ps2
    scripts/make_memcard.py -o build/pcsx2-memcards/ember-card-2.ps2 -f
"""

import argparse
from pathlib import Path
import sys
import tempfile

from image_common import check_output, publish, resolve_output


PAGE_BYTES = 512 + 16  # data + ECC
PAGES = 16384          # 8 MiB of data
CARD_BYTES = PAGE_BYTES * PAGES
DEFAULT_NAME = "pcsx2-memcards/ember-card-1.ps2"


def parse_args(argv):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("-o", "--output", type=Path, help=f"the card image (default build/{DEFAULT_NAME})")
    parser.add_argument("-f", "--force", action="store_true", help="replace an existing image")
    return parser.parse_args(argv)


def write_blank_card(output, force):
    output.parent.mkdir(parents=True, exist_ok=True)
    check_output(output, force)

    erased = b"\xff" * (PAGE_BYTES * 64)
    with tempfile.NamedTemporaryFile(dir=output.parent, prefix=".memcard-", delete=False) as handle:
        temporary = Path(handle.name)
        try:
            for _ in range(PAGES // 64):
                handle.write(erased)
        except BaseException:
            temporary.unlink(missing_ok=True)
            raise

    try:
        if temporary.stat().st_size != CARD_BYTES:
            raise ValueError(f"wrote {temporary.stat().st_size} bytes, expected {CARD_BYTES}")
        publish(temporary, output, force)
    finally:
        temporary.unlink(missing_ok=True)


def main(argv):
    args = parse_args(argv)
    output = resolve_output(args.output, DEFAULT_NAME)
    try:
        write_blank_card(output, args.force)
    except (OSError, ValueError) as error:
        print(f"make_memcard: {error}", file=sys.stderr)
        return 1

    print(f"make_memcard: {output} ({CARD_BYTES} bytes, blank)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
