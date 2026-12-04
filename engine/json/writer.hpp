// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: writer.hpp
// Brief: json::Writer: JSON text into a caller's buffer, compact or pretty. Nothing is allocated.
//
//   char buffer[256];
//   json::Writer writer{ buffer };
//   writer.begin_object();
//   writer.key("width");  writer.number(640);
//   writer.key("scale");  writer.number(1.5f);
//   writer.end_object();
//   if (writer.ok()) { send(writer.text()); }   // {"width":640,"scale":1.5}
//
// Commas, colons and indentation are the writer's: the caller only says what comes next.
// Misuse (a value in an object without a key, unbalanced ends, a second top-level value) is an
// EMBER_ASSERT. Running out of buffer is not: it sets overflowed(), which stays set, and ok()
// turns false. The buffer always holds a NUL-terminated prefix. Floats are written by
// format_f32 (shortest round-trip text); a non-finite float (PC only) asserts and writes null.
// Strings escape '"', '\' and control characters; other bytes pass through (UTF-8 assumed).
// ================================================================================================
#pragma once

#include "ember/engine/containers/bit_array.hpp"
#include "ember/engine/json/reader.hpp"
#include "ember/engine/types.hpp"

#include <span>
#include <string_view>

namespace ember::json
{

struct WriterOptions
{
    bool pretty = false; // One member or element per line, indented.
    u32 indent = 2;      // Spaces per level when pretty.
};

class Writer final
{
public:
    explicit Writer(std::span<char> buffer, const WriterOptions& options = {});

    void begin_object();
    void end_object();
    void begin_array();
    void end_array();

    // The next member's key; its value follows.
    void key(std::string_view key);

    void string(std::string_view value);
    void number(f32 value);
    void number(s32 value);
    void number(u32 value);
    void number(s64 value);
    void number(u64 value);
    void boolean(bool value);
    void null();

    // One complete value was written and it all fit.
    bool ok() const { return m_complete && m_depth == 0 && !m_overflowed; }

    bool overflowed() const { return m_overflowed; }

    // What was written so far (NUL-terminated in the buffer).
    std::string_view text() const { return std::string_view{ m_buffer.data(), m_length }; }

private:
    bool in_object() const { return m_depth > 0 && m_objects.test(m_depth - 1); }
    void separate();
    void begin_value();
    void after_value();
    void begin_container(bool object);
    void end_container(bool object);
    void put(char c);
    void put(std::string_view text);
    void put_string(std::string_view text);
    void put_unsigned(u64 value);

    std::span<char> m_buffer;
    WriterOptions m_options;
    usize m_length = 0;
    u32 m_depth = 0;
    BitArray<kMaxDepth> m_objects;   // Per depth: object (set) or array.
    BitArray<kMaxDepth> m_has_items; // Per depth: something was written in it.
    bool m_after_key = false;
    bool m_complete = false;
    bool m_overflowed = false;
};

} // namespace ember::json
