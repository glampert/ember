# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: image_common.py
# Brief: What make_usb_image.py and make_hdd_image.py share: the default payload (a preset's
#        ELFs), staging files under the data root's folder, the probe marker, and publishing the
#        finished image without leaving a half-written one behind.
#
# Derived from quake2-ps2: src/tools/scripts/make_usb_image.py (staging, sizes and the atomic
# publish).
# ================================================================================================

"""Helpers shared by the drive image scripts. Not a command of its own."""

from pathlib import Path
import os
import shutil


MIB = 1024 * 1024
MAX_FAT32_FILE_BYTES = (1 << 32) - 1
DEFAULT_PROBE = "ember-probe.txt"


def repo_root():
    return Path(__file__).resolve().parents[1]


def default_items(preset):
    bin_folder = repo_root() / "build" / preset / "bin"
    elfs = sorted(bin_folder.glob("*.elf"))
    if not elfs:
        raise ValueError(f"no ELFs in {bin_folder}; run 'cmake --workflow --preset {preset}' first")
    return elfs


def check_name(name, what):
    # Engine path rules (system.md §3.2) plus what the image tools cannot quote.
    if name in ("", ".", "..") or name.startswith(" ") or any(c in name for c in ':\\"\n\r\t'):
        raise ValueError(f"{what} \"{name}\" is not a usable file or folder name on the drive")


def check_relative_path(path, what):
    parts = Path(path).parts
    if not parts or Path(path).is_absolute():
        raise ValueError(f"{what} \"{path}\" must be a relative path")
    for part in parts:
        check_name(part, what)
    return parts


def stage_files(items, folder, probe, staging):
    """Copies items (files or folders, by name) into staging/<folder>, with the probe marker.

    The folder is the data root on the drive: fs looks next to the executable first, then at the
    drive's root, so items go where the ELF goes.
    """
    destination = staging
    if folder:
        destination = staging.joinpath(*check_relative_path(folder, "--folder"))
    destination.mkdir(parents=True, exist_ok=True)

    for item in items:
        item = Path(item)
        check_name(item.name, "item")
        target = destination / item.name
        if target.exists():
            raise ValueError(f"two items are named {item.name}")
        if item.is_dir():
            shutil.copytree(item, target)
        elif item.is_file():
            shutil.copy2(item, target)
        else:
            raise ValueError(f"item is missing: {item}")

    if probe:
        marker = destination.joinpath(*check_relative_path(probe, "--probe"))
        if marker.exists():
            raise ValueError(f"the probe {probe} collides with an item")
        marker.parent.mkdir(parents=True, exist_ok=True)
        marker.write_text("Ember drive image marker: run with --data-probe " + probe + "\n")

    for path in staging.rglob("*"):
        check_name(path.name, "staged file")


def measure_payload(staging):
    total_bytes = 0
    entries = 0
    for path in staging.rglob("*"):
        entries += 1
        if path.is_file():
            size = path.stat().st_size
            if size > MAX_FAT32_FILE_BYTES:
                raise ValueError(f"file exceeds FAT32's 4 GiB limit: {path.relative_to(staging)}")
            total_bytes += size
    return total_bytes, entries


def resolve_output(output, default_name):
    output = (output or repo_root() / "build" / default_name).expanduser().absolute()
    # Resolve the parent only: --force replaces a destination symlink rather than its target.
    return output.parent.resolve() / output.name


def check_output(output, force):
    if output.exists() or output.is_symlink():
        if not force:
            raise ValueError(f"{output} already exists; pass --force to replace it")
        if output.is_dir():
            raise ValueError(f"output is a directory: {output}")


def publish(image, output, force):
    """Moves a finished image to output. Without force, never replaces a file that appeared
    meanwhile."""
    image.chmod(0o644)
    if force:
        os.replace(image, output)
    else:
        os.link(image, output)
        image.unlink()
