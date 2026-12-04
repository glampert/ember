// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: reader.hpp
// Brief: json::Reader: a pull parser over text in memory. next() returns one event at a time;
//        nothing is allocated and nothing recurses.
//
//   json::Reader reader{ text };
//   for (json::Event event = reader.next(); event != json::Event::End; event = reader.next())
//   {
//       if (event == json::Event::Error) { log reader.error(); break; }
//       if (event == json::Event::Key && reader.raw() == "width") { reader.next(); reader.to_u32(&w); }
//       ...
//   }
//
// Grammar: RFC 8259, a top-level value of any type. Options allow // and /* */ comments and
// trailing commas for hand-edited configs; tools and the debug link stay strict. Strings pass
// bytes >= 0x20 through (UTF-8 is not validated); `\u` escapes, surrogate pairs included, decode
// to UTF-8, and a lone surrogate is an error. Numbers keep their text (raw()), so 64-bit ids
// stay exact; the to_*() conversions use float_conv.hpp. The first error is final: next() keeps
// returning Event::Error.
// ================================================================================================
#pragma once

#include "ember/engine/containers/bit_array.hpp"
#include "ember/engine/types.hpp"

#include <span>
#include <string_view>

namespace ember::json
{

// Arrays and objects nest at most this deep.
constexpr u32 kMaxDepth = 128;

enum class Event : u8
{
    BeginObject,
    EndObject,
    BeginArray,
    EndArray,
    Key,
    String,
    Number,
    Bool,
    Null,
    End, // The whole value was read; only whitespace (or comments) followed.
    Error,
};

struct Options
{
    bool allow_comments = false;        // // to the end of the line and /* ... */, as whitespace
    bool allow_trailing_commas = false; // [1, 2,] and {"a": 1,}
};

struct Error
{
    u32 line;            // 1-based
    u32 column;          // 1-based, in bytes
    const char* message; // Static text; null when there is no error.
};

class Reader final
{
public:
    explicit Reader(std::string_view text, const Options& options = {});

    Event next();

    // The current token. Key and String: the text between the quotes, still escaped. Number: its
    // text. Empty otherwise.
    std::string_view raw() const { return m_token; }

    // Key and String: whether raw() holds escapes (when not, raw() is the string itself).
    bool has_escapes() const { return m_escapes; }

    // Key and String: the decoded string into `out`. False when `out` is too small (or the
    // token is not a string). The result is at most raw().size() bytes.
    bool unescape(std::span<char> out, std::string_view* result) const;

    // Bool: its value.
    bool boolean() const { return m_boolean; }

    // Number: the value, converted exactly. False when the token is not a number or the value
    // does not fit (an integer type given a fraction, or out of range).
    bool to_f32(f32* out) const;
    bool to_s32(s32* out) const;
    bool to_u32(u32* out) const;
    bool to_s64(s64* out) const;
    bool to_u64(u64* out) const;

    // After Key: skips that member's value. After BeginObject or BeginArray: skips to the
    // matching end. After anything else, nothing.
    void skip();

    // How many arrays and objects enclose the current position.
    u32 depth() const { return m_depth; }

    const Error& error() const { return m_error; }

private:
    enum class State : u8
    {
        Value,           // the top-level value, or a member's value after its colon
        ValueOrEnd,      // after '['
        ValueAfterComma, // in an array, after ','
        KeyOrEnd,        // after '{'
        KeyAfterComma,   // in an object, after ','
        CommaOrEnd,      // after a value in an array or object
        Done,            // the top-level value is complete
    };

    Event fail(const char* message);
    bool skip_space();
    Event read_value();
    Event read_string(Event event);
    Event read_number();
    Event read_literal(std::string_view word, Event event, bool value);
    Event begin(bool object);
    Event end();
    void after_value();
    bool in_object() const { return m_depth > 0 && m_objects.test(m_depth - 1); }

    std::string_view m_text;
    Options m_options;
    usize m_position = 0;
    u32 m_depth = 0;
    BitArray<kMaxDepth> m_objects; // Per depth: object (set) or array.
    State m_state = State::Value;
    Event m_event = Event::Null;
    std::string_view m_token;
    bool m_escapes = false;
    bool m_boolean = false;
    bool m_failed = false;
    Error m_error = { 0, 0, nullptr };
};

} // namespace ember::json
