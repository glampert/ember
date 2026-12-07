// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: cdvd.hpp
// Brief: The PS2's CD/DVD drive for fs's disc device (system.md §3.1): brings the drive up with
//        libcdvd and feeds the shared DiscReader (engine/sys/fs/disc_reader.hpp) with sceCdRead.
//        PS2-only and fs-internal: native.cpp and data_root.cpp include it.
// ================================================================================================
#pragma once

#include "ember/engine/sys/fs/disc_reader.hpp"

namespace ember::sys::fs::detail
{

// Disc paths in fs are "cdrom0:/<path on the disc>"; "cdrom:" is accepted too.
constexpr const char* kDiscRoot = "cdrom0:/";

// Starts libcdvd once per run, waits for a disc (10 s at most), and indexes it. Main thread
// (fs::init). False when there is no readable disc; cdvd_status() says why.
bool cdvd_mount();

// Frees the index (fs::shutdown). The drive stays initialized.
void cdvd_unmount();

// What the drive holds, for logs and the no-data report: "PS2 DVD, 12 files in 3 folders" once
// mounted, otherwise why not ("no disc", "the CD/DVD drivers are not running", ...).
const char* cdvd_status();

DiscReader& disc_reader();

// The path on the disc of a "cdrom0:/dir/x.bin" device path ("dir/x.bin"), or null when the
// path is not on the disc.
const char* disc_relative_path(const char* device_path);

} // namespace ember::sys::fs::detail
