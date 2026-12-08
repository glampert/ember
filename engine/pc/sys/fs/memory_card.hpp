// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: memory_card.hpp
// Brief: PC's virtual memory cards for fs's native layer (engine/sys/fs/memory_card.hpp): mc0:/
//        and mc1:/ device paths mapped onto the folders of the cards a test installed, with the
//        card's limits (three open files, its free space). PC-only and fs-internal: native.cpp
//        includes it.
// ================================================================================================
#pragma once

#include "ember/engine/sys/fs/native.hpp"

namespace ember::sys::fs::detail
{

enum class MemoryCardPath : u8
{
    NotCard,     // not an mc0:/mc1: path
    Unavailable, // on a card, but no Ready card is in that slot
    Mapped,      // host_path holds the file's place in the card's folder
};

MemoryCardPath virtual_card_path(const char* device_path, PathString& host_path);

// Card files: native_open/close/write hand these over when the device is a card.
bool virtual_card_open(const ResolvedPath& path, OpenMode mode, NativeFile& out);
bool virtual_card_close(NativeFile& file);
s64 virtual_card_write(NativeFile& file, const void* src, u32 bytes);

bool virtual_card_make_directory(const char* device_path);
bool virtual_card_remove(const char* device_path, bool directory);

} // namespace ember::sys::fs::detail
