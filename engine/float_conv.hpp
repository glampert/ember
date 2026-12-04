// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: float_conv.hpp
// Brief: Float and integer conversion to and from text without strtod/printf("%f"), which go
//        through double (software on the EE). Exact, and identical on both platforms.
//
//   char text[kMaxFloatChars];
//   format_f32(0.1f, text, sizeof(text));   // "0.1": the shortest text that parses back to 0.1f
//   f32 value;
//   parse_f32("2.5e-3", &value);           // correctly rounded (to nearest, ties to even)
//
// Both directions use an exact decimal with integer arithmetic only (u32), so the result never
// depends on the FPU: a PC and the PS2 give the same bits for the same text. Float literals in
// source do not (the EE compiler rounds them toward zero; see ps2-platform.md).
//
// Syntax is JSON's number grammar: -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?, no leading
// '+', no hex, no "inf" or "nan". Range follows the EE: text above the IEEE maximum parses to
// +-math::kFloatMax, and text below the smallest normal float parses to zero (the EE flushes
// denormals), on both platforms.
//
// Output: fixed notation for 1e-5 <= |x| < 1e9 ("0.1", "1.5", "16777216", "123456790"; integers
// have no ".0"), scientific otherwise ("1e+30", "2.5e-07"). -0 keeps its sign. A PC's Inf and NaN
// format as "inf", "-inf" and "nan" (for logs; JSON writers refuse them).
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#include <string_view>

namespace ember
{

// Room for any format_f32 result and its NUL ("-0.0000123456789" is the longest).
constexpr u32 kMaxFloatChars = 24;

// Writes the shortest text that parses back to the same bits, NUL-terminated, and returns its
// length. `capacity` must be at least kMaxFloatChars.
u32 format_f32(f32 value, char* out, u32 capacity);

// False (and *out untouched) when `text` is not a JSON number.
bool parse_f32(std::string_view text, f32* out);

// JSON integers (no fraction or exponent). False when malformed or out of range; "-0" is 0.
bool parse_s64(std::string_view text, s64* out);
bool parse_u64(std::string_view text, u64* out);

} // namespace ember
