/* ================================================================================================
 * Ember Engine: A PlayStation 2 Game Engine
 * License: MIT OR Apache-2.0
 * File: miniz_export.h
 * Brief: Stands in for the header miniz's own CMake build generates, and carries Ember's miniz
 *        configuration. Every miniz header includes it first, so the library (the ember_miniz
 *        target) and engine/compression/ see the same settings: tdefl_compressor's layout depends
 *        on them. Plain C: the library's C sources include it too.
 * ================================================================================================ */

#ifndef MINIZ_EXPORT_H
#define MINIZ_EXPORT_H

/* Statically linked: no symbol visibility decoration. */
#define MINIZ_EXPORT

/* Only raw deflate (tdefl), inflate (tinfl) and mz_crc32. */
#define MINIZ_NO_STDIO
#define MINIZ_NO_TIME
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_ZLIB_APIS

/* Every buffer, the compressor state included, comes from Ember's tagged heap. */
#define MINIZ_NO_MALLOC

/* Halves the compressor state (tdefl_compressor: 312 KB -> 164 KB on the EE) for a slightly
 * worse ratio. */
#define TDEFL_LESS_MEMORY 1

#endif /* MINIZ_EXPORT_H */
