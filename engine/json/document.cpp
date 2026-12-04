// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: document.cpp
// Brief: json::Document built on json::Reader, with an explicit parent stack instead of recursion.
//        required_bytes() repeats parse()'s allocations (sizes, order and alignment) without
//        building anything, so the two always agree.
// ================================================================================================

#include "ember/engine/json/document.hpp"

#include "ember/engine/float_conv.hpp"
#include "ember/engine/mem/linear_arena.hpp"

#include <cstring>
#include <new>

namespace ember::json
{
namespace
{

constinit const Value s_null{}; // Constant-initialized: no constructor runs at startup.

constexpr usize kTextAlignment = mem::alignment_bytes(mem::kDefaultAlignment);
constexpr usize kValueAlignment = mem::alignment_bytes(mem::alignment_for<Value>());

constexpr usize align_up(usize offset, usize alignment)
{
    return (offset + alignment - 1) & ~(alignment - 1);
}

bool creates_value(Event event)
{
    return event == Event::BeginObject || event == Event::BeginArray || event == Event::String ||
           event == Event::Number || event == Event::Bool || event == Event::Null;
}

} // namespace

const Value& Value::null_value()
{
    return s_null;
}

bool Value::as_bool(bool fallback) const
{
    return m_type == Type::Bool ? m_boolean : fallback;
}

f32 Value::as_f32(f32 fallback) const
{
    f32 value;
    return m_type == Type::Number && parse_f32(text(), &value) ? value : fallback;
}

s64 Value::as_s64(s64 fallback) const
{
    s64 value;
    return m_type == Type::Number && parse_s64(text(), &value) ? value : fallback;
}

u64 Value::as_u64(u64 fallback) const
{
    u64 value;
    return m_type == Type::Number && parse_u64(text(), &value) ? value : fallback;
}

s32 Value::as_s32(s32 fallback) const
{
    s64 value;
    if (m_type != Type::Number || !parse_s64(text(), &value) || value < -2147483647ll - 1 || value > 2147483647ll)
    {
        return fallback;
    }
    return static_cast<s32>(value);
}

u32 Value::as_u32(u32 fallback) const
{
    u64 value;
    if (m_type != Type::Number || !parse_u64(text(), &value) || value > 0xFFFFFFFFull)
    {
        return fallback;
    }
    return static_cast<u32>(value);
}

std::string_view Value::as_string(std::string_view fallback) const
{
    return m_type == Type::String ? text() : fallback;
}

const Value& Value::operator[](std::string_view key) const
{
    if (m_type == Type::Object)
    {
        for (const Value* child = m_first; child != nullptr; child = child->m_next)
        {
            if (child->key() == key)
            {
                return *child;
            }
        }
    }

    return s_null;
}

const Value& Value::operator[](u32 index) const
{
    if (m_type == Type::Array || m_type == Type::Object)
    {
        const Value* child = m_first;
        for (u32 i = 0; child != nullptr && i < index; ++i)
        {
            child = child->m_next;
        }

        if (child != nullptr)
        {
            return *child;
        }
    }

    return s_null;
}

usize Document::required_bytes(std::string_view text, const Options& options)
{
    Reader reader{ text, options };
    usize used = 0;

    const auto add_text = [&used](usize bytes)
    {
        if (bytes > 0)
        {
            used = align_up(used, kTextAlignment) + bytes;
        }
    };

    for (;;)
    {
        const Event event = reader.next();

        if (event == Event::End || event == Event::Error)
        {
            return used;
        }

        if (event == Event::Key)
        {
            add_text(reader.raw().size());
            continue;
        }

        if (creates_value(event))
        {
            used = align_up(used, kValueAlignment) + sizeof(Value);

            if (event == Event::String || event == Event::Number)
            {
                add_text(reader.raw().size());
            }
        }
    }
}

bool Document::parse(std::string_view text, mem::LinearArena* arena, const Options& options)
{
    m_root = &s_null;
    m_error = Error{ 0, 0, nullptr };

    Reader reader{ text, options };
    Value* parents[kMaxDepth];
    Value* last_child[kMaxDepth];
    u32 depth = 0;
    const char* key = "";
    u32 key_length = 0;
    Value* root = nullptr;

    const auto out_of_memory = [this]()
    {
        m_error = Error{ 0, 0, "the arena is too small (size it with Document::required_bytes)" };
        return false;
    };

    // Copies the current Key/String/Number token into the arena: unescaped for strings, as
    // written for numbers. Empty tokens take no memory.
    const auto copy_token = [&](const char** out, u32* out_length)
    {
        const std::string_view raw = reader.raw();
        if (raw.empty())
        {
            *out = "";
            *out_length = 0;
            return true;
        }

        char* memory = static_cast<char*>(arena->alloc(raw.size(), mem::kDefaultAlignment));
        if (memory == nullptr)
        {
            return false;
        }

        std::string_view result = raw;
        if (reader.has_escapes())
        {
            reader.unescape(std::span<char>{ memory, raw.size() }, &result); // Never longer than raw.
        }
        else
        {
            std::memcpy(memory, raw.data(), raw.size());
            result = std::string_view{ memory, raw.size() };
        }

        *out = memory;
        *out_length = static_cast<u32>(result.size());
        return true;
    };

    for (;;)
    {
        const Event event = reader.next();

        switch (event)
        {
        case Event::Error: m_error = reader.error(); return false;

        case Event::End: m_root = root != nullptr ? root : &s_null; return true;

        case Event::Key:
            if (!copy_token(&key, &key_length))
            {
                return out_of_memory();
            }
            continue;

        case Event::EndObject:
        case Event::EndArray: --depth; continue;

        default: break;
        }

        Value* value = arena->alloc_array<Value>(1);
        if (value == nullptr)
        {
            return out_of_memory();
        }
        ::new (static_cast<void*>(value)) Value{};

        switch (event)
        {
        case Event::BeginObject: value->m_type = Type::Object; break;
        case Event::BeginArray: value->m_type = Type::Array; break;
        case Event::String: value->m_type = Type::String; break;
        case Event::Number: value->m_type = Type::Number; break;
        case Event::Bool:
            value->m_type = Type::Bool;
            value->m_boolean = reader.boolean();
            break;
        default: value->m_type = Type::Null; break;
        }

        if ((event == Event::String || event == Event::Number) && !copy_token(&value->m_text, &value->m_length))
        {
            return out_of_memory();
        }

        if (depth == 0)
        {
            root = value;
        }
        else
        {
            Value* parent = parents[depth - 1];
            if (parent->m_type == Type::Object)
            {
                value->m_key = key;
                value->m_key_length = key_length;
            }

            if (last_child[depth - 1] != nullptr)
            {
                last_child[depth - 1]->m_next = value;
            }
            else
            {
                parent->m_first = value;
            }

            last_child[depth - 1] = value;
            ++parent->m_count;
        }

        if (event == Event::BeginObject || event == Event::BeginArray)
        {
            parents[depth] = value;
            last_child[depth] = nullptr;
            ++depth;
        }
    }
}

} // namespace ember::json
