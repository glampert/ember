// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: json_test_support.hpp
// Brief: Test support for the JSON tests: text copied into an exact-size heap block (no NUL after
//        it, so ASan catches any read past the end), and a reader trace as one string.
// ================================================================================================
#pragma once

#include "ember/engine/containers/fixed_string.hpp"
#include "ember/engine/json/json.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"

#include <cstring>

namespace ember::json_tests
{

// `text` in a heap block of exactly its size, freed with the object.
class ExactText final
{
public:
    explicit ExactText(std::string_view text)
        : m_size{ text.size() }
    {
        m_data = static_cast<char*>(mem::alloc(m_size > 0 ? m_size : 1, mem::Tag::Tests));
        std::memcpy(m_data, text.data(), m_size);
    }

    ~ExactText() { mem::free(m_data); }

    ExactText(const ExactText&) = delete;
    ExactText& operator=(const ExactText&) = delete;

    std::string_view view() const { return std::string_view{ m_data, m_size }; }
    char* data() { return m_data; }

private:
    char* m_data;
    usize m_size;
};

// Every event of `text` as one line: { } [ ] k:raw s:raw n:raw true false null, then $ at the
// end or !line:column at an error.
inline FixedString<1024> trace(std::string_view text, const json::Options& options = {})
{
    const ExactText exact{ text };
    json::Reader reader{ exact.view(), options };
    FixedString<1024> out;

    for (;;)
    {
        if (out.size() > 0)
        {
            out.append(' ');
        }

        switch (reader.next())
        {
        case json::Event::BeginObject: out.append('{'); break;
        case json::Event::EndObject: out.append('}'); break;
        case json::Event::BeginArray: out.append('['); break;
        case json::Event::EndArray: out.append(']'); break;
        case json::Event::Key:
            out.append("k:");
            out.append(reader.raw());
            break;
        case json::Event::String:
            out.append("s:");
            out.append(reader.raw());
            break;
        case json::Event::Number:
            out.append("n:");
            out.append(reader.raw());
            break;
        case json::Event::Bool: out.append(reader.boolean() ? "true" : "false"); break;
        case json::Event::Null: out.append("null"); break;
        case json::Event::End: out.append('$'); return out;
        case json::Event::Error: out.append_format("!%u:%u", reader.error().line, reader.error().column); return out;
        }
    }
}

// The whole text reads without an error.
inline bool accepts(std::string_view text, const json::Options& options = {})
{
    const ExactText exact{ text };
    json::Reader reader{ exact.view(), options };

    for (;;)
    {
        const json::Event event = reader.next();
        if (event == json::Event::End)
        {
            return true;
        }
        if (event == json::Event::Error)
        {
            return false;
        }
    }
}

} // namespace ember::json_tests
