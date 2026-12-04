// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: reader.cpp
// Brief: json::Reader: a state machine over the text, one token per next(). Every read checks
//        the position against the text's size: the input need not end in NUL.
// ================================================================================================

#include "ember/engine/json/reader.hpp"

#include "ember/engine/float_conv.hpp"

namespace ember::json
{
namespace
{

bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

// The value of a hex digit, or -1.
s32 hex_value(char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }
    return -1;
}

// Four hex digits at text[at], or -1 when they are not there.
s32 read_hex4(std::string_view text, usize at)
{
    if (at + 4 > text.size())
    {
        return -1;
    }

    s32 value = 0;
    for (usize i = 0; i < 4; ++i)
    {
        const s32 digit = hex_value(text[at + i]);
        if (digit < 0)
        {
            return -1;
        }
        value = value * 16 + digit;
    }
    return value;
}

bool is_high_surrogate(s32 unit)
{
    return unit >= 0xD800 && unit <= 0xDBFF;
}

bool is_low_surrogate(s32 unit)
{
    return unit >= 0xDC00 && unit <= 0xDFFF;
}

// Appends `code_point` as UTF-8. False when it does not fit.
bool put_utf8(std::span<char> out, usize* length, u32 code_point)
{
    u8 bytes[4];
    usize count;

    if (code_point < 0x80)
    {
        bytes[0] = static_cast<u8>(code_point);
        count = 1;
    }
    else if (code_point < 0x800)
    {
        bytes[0] = static_cast<u8>(0xC0 | (code_point >> 6));
        bytes[1] = static_cast<u8>(0x80 | (code_point & 0x3F));
        count = 2;
    }
    else if (code_point < 0x10000)
    {
        bytes[0] = static_cast<u8>(0xE0 | (code_point >> 12));
        bytes[1] = static_cast<u8>(0x80 | ((code_point >> 6) & 0x3F));
        bytes[2] = static_cast<u8>(0x80 | (code_point & 0x3F));
        count = 3;
    }
    else
    {
        bytes[0] = static_cast<u8>(0xF0 | (code_point >> 18));
        bytes[1] = static_cast<u8>(0x80 | ((code_point >> 12) & 0x3F));
        bytes[2] = static_cast<u8>(0x80 | ((code_point >> 6) & 0x3F));
        bytes[3] = static_cast<u8>(0x80 | (code_point & 0x3F));
        count = 4;
    }

    if (*length + count > out.size())
    {
        return false;
    }

    for (usize i = 0; i < count; ++i)
    {
        out[(*length)++] = static_cast<char>(bytes[i]);
    }
    return true;
}

} // namespace

Reader::Reader(std::string_view text, const Options& options)
    : m_text{ text }
    , m_options{ options }
{
}

Event Reader::fail(const char* message)
{
    if (!m_failed)
    {
        m_failed = true;

        // Line and column of the current position; only computed on failure.
        u32 line = 1;
        u32 column = 1;
        const usize end = m_position < m_text.size() ? m_position : m_text.size();
        for (usize i = 0; i < end; ++i)
        {
            if (m_text[i] == '\n')
            {
                ++line;
                column = 1;
            }
            else
            {
                ++column;
            }
        }

        m_error = Error{ line, column, message };
    }

    m_event = Event::Error;
    m_token = {};
    return Event::Error;
}

// Whitespace, and comments when allowed. False on an unterminated block comment.
bool Reader::skip_space()
{
    const usize size = m_text.size();

    while (m_position < size)
    {
        const char c = m_text[m_position];

        if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
        {
            ++m_position;
            continue;
        }

        if (c == '/' && m_options.allow_comments && m_position + 1 < size)
        {
            const char kind = m_text[m_position + 1];

            if (kind == '/')
            {
                m_position += 2;
                while (m_position < size && m_text[m_position] != '\n')
                {
                    ++m_position;
                }
                continue;
            }

            if (kind == '*')
            {
                const usize start = m_position;
                m_position += 2;
                while (m_position + 1 < size && !(m_text[m_position] == '*' && m_text[m_position + 1] == '/'))
                {
                    ++m_position;
                }

                if (m_position + 1 >= size)
                {
                    m_position = start;
                    return false;
                }

                m_position += 2;
                continue;
            }
        }

        break;
    }

    return true;
}

Event Reader::next()
{
    if (m_failed)
    {
        return Event::Error;
    }

    m_token = {};
    m_escapes = false;

    for (;;)
    {
        if (!skip_space())
        {
            return fail("unterminated comment");
        }

        if (m_state == State::Done)
        {
            if (m_position < m_text.size())
            {
                return fail("unexpected text after the value");
            }
            m_event = Event::End;
            return Event::End;
        }

        if (m_position >= m_text.size())
        {
            return fail("unexpected end of input");
        }

        const char c = m_text[m_position];

        switch (m_state)
        {
        case State::CommaOrEnd:
            if (c == ',')
            {
                ++m_position;
                m_state = in_object() ? State::KeyAfterComma : State::ValueAfterComma;
                continue;
            }
            if (c == (in_object() ? '}' : ']'))
            {
                ++m_position;
                return end();
            }
            return fail(in_object() ? "expected ',' or '}'" : "expected ',' or ']'");

        case State::KeyOrEnd:
        case State::KeyAfterComma:
            if (c == '}')
            {
                if (m_state == State::KeyAfterComma && !m_options.allow_trailing_commas)
                {
                    return fail("trailing comma");
                }
                ++m_position;
                return end();
            }
            if (c != '"')
            {
                return fail("expected a string key");
            }
            return read_string(Event::Key);

        case State::ValueOrEnd:
        case State::ValueAfterComma:
            if (c == ']')
            {
                if (m_state == State::ValueAfterComma && !m_options.allow_trailing_commas)
                {
                    return fail("trailing comma");
                }
                ++m_position;
                return end();
            }
            return read_value();

        case State::Value: return read_value();

        case State::Done: break;
        }

        return fail("internal reader state");
    }
}

Event Reader::read_value()
{
    const char c = m_text[m_position];

    switch (c)
    {
    case '{': return begin(true);
    case '[': return begin(false);
    case '"': return read_string(Event::String);
    case 't': return read_literal("true", Event::Bool, true);
    case 'f': return read_literal("false", Event::Bool, false);
    case 'n': return read_literal("null", Event::Null, false);
    default: break;
    }

    if (c == '-' || is_digit(c))
    {
        return read_number();
    }

    return fail("unexpected character");
}

Event Reader::begin(bool object)
{
    if (m_depth >= kMaxDepth)
    {
        return fail("nesting too deep");
    }

    ++m_position;
    m_objects.set(m_depth, object);
    ++m_depth;
    m_state = object ? State::KeyOrEnd : State::ValueOrEnd;
    m_event = object ? Event::BeginObject : Event::BeginArray;
    return m_event;
}

Event Reader::end()
{
    const bool object = in_object();
    --m_depth;
    after_value();
    m_event = object ? Event::EndObject : Event::EndArray;
    return m_event;
}

void Reader::after_value()
{
    m_state = m_depth == 0 ? State::Done : State::CommaOrEnd;
}

Event Reader::read_string(Event event)
{
    const usize size = m_text.size();
    const usize start = ++m_position; // Past the opening quote.
    bool escapes = false;

    while (m_position < size)
    {
        const u8 c = static_cast<u8>(m_text[m_position]);

        if (c == '"')
        {
            m_token = std::string_view{ m_text.data() + start, m_position - start };
            m_escapes = escapes;
            ++m_position;
            break;
        }

        if (c < 0x20)
        {
            return fail("control character in a string");
        }

        if (c != '\\')
        {
            ++m_position;
            continue;
        }

        escapes = true;
        if (m_position + 1 >= size)
        {
            break; // Unterminated.
        }

        const char kind = m_text[m_position + 1];
        if (kind == '"' || kind == '\\' || kind == '/' || kind == 'b' || kind == 'f' || kind == 'n' || kind == 'r' ||
            kind == 't')
        {
            m_position += 2;
            continue;
        }

        if (kind != 'u')
        {
            ++m_position;
            return fail("invalid escape");
        }

        const s32 unit = read_hex4(m_text, m_position + 2);
        if (unit < 0)
        {
            ++m_position;
            return fail("invalid \\u escape");
        }

        if (is_low_surrogate(unit))
        {
            return fail("unpaired surrogate");
        }

        if (is_high_surrogate(unit))
        {
            // Must be followed by \u and a low surrogate.
            const usize next = m_position + 6;
            const bool paired = next + 1 < size && m_text[next] == '\\' && m_text[next + 1] == 'u' &&
                                is_low_surrogate(read_hex4(m_text, next + 2));
            if (!paired)
            {
                return fail("unpaired surrogate");
            }
            m_position += 12;
            continue;
        }

        m_position += 6;
    }

    if (m_token.data() == nullptr) // The loop ran out of text before the closing quote.
    {
        m_position = start - 1;
        return fail("unterminated string");
    }

    if (event == Event::Key)
    {
        // The colon belongs to the key: the next event is the member's value.
        if (!skip_space())
        {
            return fail("unterminated comment");
        }
        if (m_position >= size || m_text[m_position] != ':')
        {
            return fail("expected ':'");
        }
        ++m_position;
        m_state = State::Value;
    }
    else
    {
        after_value();
    }

    m_event = event;
    return event;
}

Event Reader::read_number()
{
    const usize size = m_text.size();
    const usize start = m_position;

    if (m_text[m_position] == '-')
    {
        ++m_position;
    }

    if (m_position >= size || !is_digit(m_text[m_position]))
    {
        return fail("invalid number");
    }

    if (m_text[m_position] == '0')
    {
        ++m_position;
        if (m_position < size && is_digit(m_text[m_position]))
        {
            return fail("leading zeros in a number");
        }
    }
    else
    {
        while (m_position < size && is_digit(m_text[m_position]))
        {
            ++m_position;
        }
    }

    if (m_position < size && m_text[m_position] == '.')
    {
        ++m_position;
        if (m_position >= size || !is_digit(m_text[m_position]))
        {
            return fail("invalid number");
        }
        while (m_position < size && is_digit(m_text[m_position]))
        {
            ++m_position;
        }
    }

    if (m_position < size && (m_text[m_position] == 'e' || m_text[m_position] == 'E'))
    {
        ++m_position;
        if (m_position < size && (m_text[m_position] == '+' || m_text[m_position] == '-'))
        {
            ++m_position;
        }
        if (m_position >= size || !is_digit(m_text[m_position]))
        {
            return fail("invalid number");
        }
        while (m_position < size && is_digit(m_text[m_position]))
        {
            ++m_position;
        }
    }

    m_token = std::string_view{ m_text.data() + start, m_position - start };
    after_value();
    m_event = Event::Number;
    return Event::Number;
}

Event Reader::read_literal(std::string_view word, Event event, bool value)
{
    // Built directly: string_view::substr has a throwing path, and exceptions are off.
    const usize available = m_text.size() - m_position;
    if (available < word.size() || std::string_view{ m_text.data() + m_position, word.size() } != word)
    {
        return fail("unexpected character");
    }

    m_position += word.size();
    m_boolean = value;
    after_value();
    m_event = event;
    return event;
}

void Reader::skip()
{
    if (m_failed)
    {
        return;
    }

    if (m_event == Event::Key)
    {
        const Event value = next();
        if (value != Event::BeginObject && value != Event::BeginArray)
        {
            return;
        }
    }

    if (m_event != Event::BeginObject && m_event != Event::BeginArray)
    {
        return;
    }

    const u32 target = m_depth - 1;
    for (;;)
    {
        const Event event = next();
        if (event == Event::Error || ((event == Event::EndObject || event == Event::EndArray) && m_depth == target))
        {
            return;
        }
    }
}

bool Reader::unescape(std::span<char> out, std::string_view* result) const
{
    if (m_event != Event::Key && m_event != Event::String)
    {
        return false;
    }

    const std::string_view raw = m_token;
    usize length = 0;

    for (usize i = 0; i < raw.size();)
    {
        if (raw[i] != '\\')
        {
            if (length >= out.size())
            {
                return false;
            }
            out[length++] = raw[i++];
            continue;
        }

        // Validated when read: every escape is complete and surrogates are paired.
        const char kind = raw[i + 1];
        char simple = '\0';
        switch (kind)
        {
        case '"': simple = '"'; break;
        case '\\': simple = '\\'; break;
        case '/': simple = '/'; break;
        case 'b': simple = '\b'; break;
        case 'f': simple = '\f'; break;
        case 'n': simple = '\n'; break;
        case 'r': simple = '\r'; break;
        case 't': simple = '\t'; break;
        default: break;
        }

        if (simple != '\0')
        {
            if (length >= out.size())
            {
                return false;
            }
            out[length++] = simple;
            i += 2;
            continue;
        }

        u32 code_point = static_cast<u32>(read_hex4(raw, i + 2));
        i += 6;

        if (is_high_surrogate(static_cast<s32>(code_point)))
        {
            const u32 low = static_cast<u32>(read_hex4(raw, i + 2));
            code_point = 0x10000 + ((code_point - 0xD800) << 10) + (low - 0xDC00);
            i += 6;
        }

        if (!put_utf8(out, &length, code_point))
        {
            return false;
        }
    }

    *result = std::string_view{ out.data(), length };
    return true;
}

bool Reader::to_f32(f32* out) const
{
    return m_event == Event::Number && parse_f32(m_token, out);
}

bool Reader::to_s64(s64* out) const
{
    return m_event == Event::Number && parse_s64(m_token, out);
}

bool Reader::to_u64(u64* out) const
{
    return m_event == Event::Number && parse_u64(m_token, out);
}

bool Reader::to_s32(s32* out) const
{
    s64 value;
    if (!to_s64(&value) || value < -2147483647ll - 1 || value > 2147483647ll)
    {
        return false;
    }
    *out = static_cast<s32>(value);
    return true;
}

bool Reader::to_u32(u32* out) const
{
    u64 value;
    if (!to_u64(&value) || value > 0xFFFFFFFFull)
    {
        return false;
    }
    *out = static_cast<u32>(value);
    return true;
}

} // namespace ember::json
