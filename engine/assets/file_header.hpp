// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: file_header.hpp
// Brief: The check every loader runs on a cooked file before it reads it (D-67): the size, the
//        alignment, the format's magic and version, and the payload's FNV-1a 32 hash.
//
//   FileHeader header;
//   const HeaderCheck check = check_header(file, kPackageMagic, kPackageVersion,
//                                          kVerifyPayloadHashes, header);
//   EMBER_VERIFY_MSG(check == HeaderCheck::Ok, "%s", describe_header_check(...));
//
// The engine loads only the version it was built with: a cooked file from another version is
// re-cooked, never read in a compatibility mode. Magic, version and sizes are checked in every
// build. The payload hash is a byte loop (FNV-1a over megabytes of textures is too slow at load on
// the EE), so loaders verify it in Debug builds only; host tests verify it always.
// ================================================================================================
#pragma once

#include "ember/engine/assets/formats/generated/common.hpp"
#include "ember/engine/config.hpp"

#include <span>

namespace ember::assets
{

// A cooked file starts 8-aligned: its layouts hold u64 fields, which `ld`/`sd` read on the EE and
// which fault on a lower alignment. mem's default alignment is 8 (D-14).
constexpr usize kFileAlignment = 8;

// Whether loaders verify payload hashes: Debug builds.
constexpr bool kVerifyPayloadHashes = EMBER_BUILD_DEBUG != 0;

enum class HeaderCheck : u8
{
    Ok,
    TooSmall,   // shorter than a FileHeader
    Misaligned, // the file does not start on kFileAlignment
    BadMagic,   // another format, or not a cooked file
    BadVersion, // cooked for another version of the format: re-cook it
    Truncated,  // the payload runs past the end of the file
    BadHash,    // the payload's bytes are not the ones that were cooked
};

// The name of a check result ("BadVersion").
const char* header_check_name(HeaderCheck check);

// Checks `file` (the whole cooked file as loaded) against the format's magic and version, and its
// payload's hash when `verify_hash`. Whenever the file holds a FileHeader, `out` is a copy of it
// (for the message), even when the check fails.
HeaderCheck check_header(std::span<const u8> file, u32 magic, u16 version, bool verify_hash, FileHeader& out);

// A message for a failed check, naming what was expected and what was found:
// "data/level.epk: version 2, but this engine loads version 1 (re-cook it)". Returns `out`.
const char* describe_header_check(HeaderCheck check, const char* what, const FileHeader& found, u32 magic, u16 version,
                                  std::span<char> out);

} // namespace ember::assets
