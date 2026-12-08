// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: memory_card.hpp
// Brief: The PS2's memory card files for fs's native layer (system.md §3.5): libmc behind
//        mc0:/ and mc1:/ device paths. PS2-only and fs-internal: native.cpp includes it. The
//        public card API (probe, format) is engine/sys/fs/memory_card.hpp.
//
// Every call takes the card lock for its whole command (libmc has one command in flight and no
// lock of its own) and fails cleanly when the drivers are not running.
// ================================================================================================
#pragma once

#include "ember/engine/sys/fs/memory_card.hpp"
#include "ember/engine/sys/fs/native.hpp"

namespace ember::sys::fs::detail
{

// The path on the card of an "mc0:/DIR/x" device path ("/DIR/x"), with its slot; null when the
// path is not on a card.
const char* card_path(const char* device_path, MemoryCardPort& port);

// A libmc file descriptor, or -1. Truncate deletes, then creates (MCMAN has no O_TRUNC); a fourth
// open file is refused (MCMAN has three handles).
s32 card_open(MemoryCardPort port, const char* card_path, OpenMode mode);
bool card_close(s32 fd);

// Bytes moved, or a negative error.
s64 card_read(s32 fd, void* dst, u32 bytes);
s64 card_write(s32 fd, const void* src, u32 bytes);

// The position after the seek (from the start, or from the end with from_end), or negative.
s64 card_seek(s32 fd, s64 offset, bool from_end);

bool card_file_exists(MemoryCardPort port, const char* card_path);
bool card_directory_exists(MemoryCardPort port, const char* card_path);
bool card_make_directory(MemoryCardPort port, const char* card_path); // true when it exists afterwards
bool card_remove(MemoryCardPort port, const char* card_path);         // a file or an empty folder

} // namespace ember::sys::fs::detail
