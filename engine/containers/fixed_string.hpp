// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: fixed_string.hpp
// Brief: FixedString<N>: text in inline storage of N bytes (NUL included), always NUL-terminated.
//
//   FixedString<32> label = "Player";
//   label.append_format(" %u", index);        // false (and truncated()) if it did not fit
//   log::info(log::Channel::Core, "%s", label.c_str());
//   if (label == "Player 1") { ... }
//
// Text that does not fit is cut at the capacity and reported: the call returns false and
// truncated() stays true until the next assign()/clear(). On PS2 a %f conversion goes through
// newlib, which allocates (C library ledger) and uses doubles: keep per-frame formats integer.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/types.hpp"

#include <cstdarg>
#include <cstring>
#include <string_view>

namespace ember
{
namespace detail
{

// Appends printf output to `chars` (`capacity` bytes, `*length` characters in use, NUL-terminated),
// cutting it at the capacity. Returns false when it cut anything (or vsnprintf failed).
bool fixed_string_append_vformat(char* chars, u32 capacity, u16* length, const char* fmt, va_list args)
    EMBER_PRINTF_FMT(4, 0);

} // namespace detail

template<u32 N>
class FixedString final
{
    static_assert(N >= 1 && N <= 65536, "FixedString holds 1 to 65536 bytes (u16 length)");

public:
    FixedString() { m_chars[0] = '\0'; }

    FixedString(const char* text)
    {
        m_chars[0] = '\0';
        assign(text);
    }

    FixedString(std::string_view text)
    {
        m_chars[0] = '\0';
        assign(text);
    }

    FixedString(const FixedString& other)
        : m_length{ other.m_length }
        , m_truncated{ other.m_truncated }
    {
        std::memcpy(m_chars, other.m_chars, static_cast<usize>(m_length) + 1);
    }

    FixedString& operator=(const FixedString& other)
    {
        m_length = other.m_length;
        m_truncated = other.m_truncated;
        std::memmove(m_chars, other.m_chars, static_cast<usize>(m_length) + 1);
        return *this;
    }

    FixedString& operator=(std::string_view text)
    {
        assign(text);
        return *this;
    }

    FixedString& operator=(const char* text)
    {
        assign(text);
        return *this;
    }

    // The longest text it holds (N - 1).
    static constexpr u32 capacity() { return N - 1; }

    u32 size() const { return m_length; }
    bool empty() const { return m_length == 0; }
    bool truncated() const { return m_truncated; }

    const char* c_str() const { return m_chars; }
    std::string_view view() const { return { m_chars, m_length }; }
    operator std::string_view() const { return view(); }

    char operator[](u32 index) const
    {
        EMBER_ASSERT_MSG(index < m_length, "string index %u out of range (length %u)", index,
                         static_cast<u32>(m_length));
        return m_chars[index];
    }

    void clear()
    {
        m_length = 0;
        m_truncated = false;
        m_chars[0] = '\0';
    }

    // Replaces the text. False when it was cut.
    bool assign(std::string_view text)
    {
        clear();
        return append(text);
    }

    bool assign(const char* text) { return assign(std::string_view{ text != nullptr ? text : "" }); }

    // False when it was cut (truncated() is then set).
    bool append(std::string_view text)
    {
        const usize room = capacity() - m_length;
        const bool fits = text.size() <= room;
        const usize count = fits ? text.size() : room;

        // memmove: `text` may view this string.
        if (count != 0)
        {
            std::memmove(m_chars + m_length, text.data(), count);
        }

        m_length = static_cast<u16>(m_length + count);
        m_chars[m_length] = '\0';
        m_truncated = m_truncated || !fits;
        return fits;
    }

    bool append(char c) { return append(std::string_view{ &c, 1 }); }

    // Replaces the text with printf output. False when it was cut.
    EMBER_PRINTF_FMT(2, 3) bool format(const char* fmt, ...)
    {
        clear();

        va_list args;
        va_start(args, fmt);
        const bool fits = append_vformat(fmt, args);
        va_end(args);
        return fits;
    }

    // Appends printf output. False when it was cut.
    EMBER_PRINTF_FMT(2, 3) bool append_format(const char* fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        const bool fits = append_vformat(fmt, args);
        va_end(args);
        return fits;
    }

    EMBER_PRINTF_FMT(2, 0) bool append_vformat(const char* fmt, va_list args)
    {
        const bool fits = detail::fixed_string_append_vformat(m_chars, N, &m_length, fmt, args);
        m_truncated = m_truncated || !fits;
        return fits;
    }

    // Any capacity: FixedString<32> compares with FixedString<64>.
    template<u32 M>
    bool operator==(const FixedString<M>& other) const
    {
        return view() == other.view();
    }

    friend bool operator==(const FixedString& a, std::string_view b) { return a.view() == b; }
    friend bool operator==(const FixedString& a, const char* b) { return a.view() == std::string_view{ b }; }

private:
    u16 m_length = 0;
    bool m_truncated = false;
    char m_chars[N];
};

} // namespace ember
