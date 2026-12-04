// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: writer.cpp
// Brief: json::Writer: separators and indentation from the container stack, escaping, numbers
//        through float_conv.hpp.
// ================================================================================================

#include "ember/engine/json/writer.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/float_conv.hpp"
#include "ember/engine/math/scalar.hpp"

namespace ember::json
{

Writer::Writer(std::span<char> buffer, const WriterOptions& options)
    : m_buffer{ buffer }
    , m_options{ options }
{
    if (m_buffer.empty())
    {
        m_overflowed = true;
    }
    else
    {
        m_buffer[0] = '\0';
    }
}

void Writer::put(char c)
{
    // Once something did not fit, nothing more is written: the text stays a clean prefix.
    if (m_overflowed || m_length + 1 >= m_buffer.size())
    {
        m_overflowed = true;
        return;
    }

    m_buffer[m_length++] = c;
    m_buffer[m_length] = '\0';
}

void Writer::put(std::string_view text)
{
    for (const char c : text)
    {
        put(c);
    }
}

void Writer::put_string(std::string_view text)
{
    static constexpr char kHex[] = "0123456789abcdef";
    put('"');

    for (const char c : text)
    {
        switch (c)
        {
        case '"': put("\\\""); break;
        case '\\': put("\\\\"); break;
        case '\n': put("\\n"); break;
        case '\r': put("\\r"); break;
        case '\t': put("\\t"); break;
        case '\b': put("\\b"); break;
        case '\f': put("\\f"); break;
        default:
            if (static_cast<u8>(c) < 0x20)
            {
                put("\\u00");
                put(kHex[static_cast<u8>(c) >> 4]);
                put(kHex[static_cast<u8>(c) & 0xF]);
            }
            else
            {
                put(c);
            }
            break;
        }
    }

    put('"');
}

void Writer::put_unsigned(u64 value)
{
    char digits[20];
    u32 count = 0;

    // 64-bit division is a libgcc call on the EE: use it only above 32 bits.
    while (value > 0xFFFFFFFFull)
    {
        const u64 quotient = value / 10;
        digits[count++] = static_cast<char>('0' + (value - quotient * 10));
        value = quotient;
    }

    u32 low = static_cast<u32>(value);
    do
    {
        const u32 quotient = low / 10;
        digits[count++] = static_cast<char>('0' + (low - quotient * 10));
        low = quotient;
    } while (low != 0);

    while (count > 0)
    {
        put(digits[--count]);
    }
}

// Before an element of an array or a member of an object: a comma after the first, then a new
// line when pretty.
void Writer::separate()
{
    const u32 level = m_depth - 1;
    if (m_has_items.test(level))
    {
        put(',');
    }
    m_has_items.set(level);

    if (m_options.pretty)
    {
        put('\n');
        for (u32 i = 0; i < m_depth * m_options.indent; ++i)
        {
            put(' ');
        }
    }
}

void Writer::begin_value()
{
    EMBER_ASSERT_MSG(!m_complete, "json::Writer: a second top-level value");

    if (m_depth == 0)
    {
        return;
    }

    if (in_object())
    {
        EMBER_ASSERT_MSG(m_after_key, "json::Writer: a value in an object needs a key first");
        m_after_key = false;
    }
    else
    {
        separate();
    }
}

void Writer::after_value()
{
    if (m_depth == 0)
    {
        m_complete = true;
    }
}

void Writer::begin_container(bool object)
{
    begin_value();
    EMBER_ASSERT_MSG(m_depth < kMaxDepth, "json::Writer: nesting deeper than %u", kMaxDepth);
    put(object ? '{' : '[');
    m_objects.set(m_depth, object);
    m_has_items.clear(m_depth);
    ++m_depth;
}

void Writer::end_container(bool object)
{
    EMBER_ASSERT_MSG(m_depth > 0 && in_object() == object, "json::Writer: %s without its begin",
                     object ? "end_object" : "end_array");
    EMBER_ASSERT_MSG(!m_after_key, "json::Writer: a key without a value");
    --m_depth;

    if (m_options.pretty && m_has_items.test(m_depth))
    {
        put('\n');
        for (u32 i = 0; i < m_depth * m_options.indent; ++i)
        {
            put(' ');
        }
    }

    put(object ? '}' : ']');
    after_value();
}

void Writer::begin_object()
{
    begin_container(true);
}

void Writer::end_object()
{
    end_container(true);
}

void Writer::begin_array()
{
    begin_container(false);
}

void Writer::end_array()
{
    end_container(false);
}

void Writer::key(std::string_view key)
{
    EMBER_ASSERT_MSG(in_object() && !m_after_key, "json::Writer: key() outside an object, or twice");
    separate();
    put_string(key);
    put(':');
    if (m_options.pretty)
    {
        put(' ');
    }
    m_after_key = true;
}

void Writer::string(std::string_view value)
{
    begin_value();
    put_string(value);
    after_value();
}

void Writer::number(f32 value)
{
    begin_value();

    if (!math::is_finite(value))
    {
        EMBER_ASSERT_MSG(false, "json::Writer: JSON has no Inf or NaN");
        put("null");
    }
    else
    {
        char text[kMaxFloatChars];
        put(std::string_view{ text, format_f32(value, text, sizeof(text)) });
    }

    after_value();
}

void Writer::number(s64 value)
{
    begin_value();

    if (value < 0)
    {
        put('-');
    }
    put_unsigned(value < 0 ? 0 - static_cast<u64>(value) : static_cast<u64>(value));
    after_value();
}

void Writer::number(u64 value)
{
    begin_value();
    put_unsigned(value);
    after_value();
}

void Writer::number(s32 value)
{
    number(static_cast<s64>(value));
}

void Writer::number(u32 value)
{
    number(static_cast<u64>(value));
}

void Writer::boolean(bool value)
{
    begin_value();
    put(value ? "true" : "false");
    after_value();
}

void Writer::null()
{
    begin_value();
    put("null");
    after_value();
}

} // namespace ember::json
