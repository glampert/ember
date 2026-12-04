// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: document.hpp
// Brief: json::Document: a DOM built in a caller's LinearArena, for config-sized files.
//
//   mem::LinearArena arena;
//   arena.init(json::Document::required_bytes(text), mem::Tag::Core);   // exactly what parse uses
//   json::Document document;
//   if (!document.parse(text, &arena)) { log document.error(); }
//   const u32 width = document.root()["window"]["width"].as_u32(640);   // fallback when missing
//
// Strings, keys and number text are copied (unescaped) into the arena, so the source text can be
// freed after parse(). Every Value is trivially destructible: arena.reset() frees the document.
// A missing key or index gives a shared null Value, so lookups chain; a wrong type gives the
// as_*() fallback. Children are a linked list: lookups walk them (fine for configs). Duplicate
// keys keep the first.
// ================================================================================================
#pragma once

#include "ember/engine/json/reader.hpp"
#include "ember/engine/types.hpp"

#include <string_view>

namespace ember::mem
{
class LinearArena;
} // namespace ember::mem

namespace ember::json
{

enum class Type : u8
{
    Null,
    Bool,
    Number,
    String,
    Array,
    Object,
};

class Value final
{
public:
    class Iterator final
    {
    public:
        explicit Iterator(const Value* value)
            : m_value{ value }
        {
        }

        const Value& operator*() const { return *m_value; }
        const Value* operator->() const { return m_value; }

        Iterator& operator++()
        {
            m_value = m_value->m_next;
            return *this;
        }

        bool operator==(const Iterator& other) const { return m_value == other.m_value; }

    private:
        const Value* m_value;
    };

    // The shared null Value that missing lookups return.
    static const Value& null_value();

    Type type() const { return m_type; }
    bool is_null() const { return m_type == Type::Null; }
    bool is_bool() const { return m_type == Type::Bool; }
    bool is_number() const { return m_type == Type::Number; }
    bool is_string() const { return m_type == Type::String; }
    bool is_array() const { return m_type == Type::Array; }
    bool is_object() const { return m_type == Type::Object; }

    // The value, or `fallback` when the type is different or the number does not fit.
    bool as_bool(bool fallback) const;
    f32 as_f32(f32 fallback) const;
    s32 as_s32(s32 fallback) const;
    u32 as_u32(u32 fallback) const;
    s64 as_s64(s64 fallback) const;
    u64 as_u64(u64 fallback) const;
    std::string_view as_string(std::string_view fallback = {}) const;

    // A number's text exactly as written, or a string's decoded text; empty otherwise.
    std::string_view text() const { return std::string_view{ m_text, m_length }; }

    // Members of an object or elements of an array; 0 otherwise.
    u32 size() const { return m_count; }

    // The first member called `key`, or the null Value.
    const Value& operator[](std::string_view key) const;

    // The element (or member) at `index`, walking the list, or the null Value.
    const Value& operator[](u32 index) const;

    // For an object's members: the key. Empty otherwise.
    std::string_view key() const { return std::string_view{ m_key, m_key_length }; }

    // The children of an array or object, in order (members carry their key()).
    Iterator begin() const { return Iterator{ m_first }; }
    Iterator end() const { return Iterator{ nullptr }; }

private:
    friend class Document;

    const char* m_text = "";
    const char* m_key = "";
    const Value* m_first = nullptr;
    const Value* m_next = nullptr;
    u32 m_length = 0;
    u32 m_key_length = 0;
    u32 m_count = 0;
    Type m_type = Type::Null;
    bool m_boolean = false;
};

class Document final
{
public:
    // The arena bytes parse() will use for `text` (one pass of the reader). Malformed text gives
    // the bytes up to the error.
    static usize required_bytes(std::string_view text, const Options& options = {});

    // Builds the document in `arena`. False on malformed text or when the arena is too small;
    // error() says which. The arena keeps whatever was allocated before the failure.
    bool parse(std::string_view text, mem::LinearArena* arena, const Options& options = {});

    const Value& root() const { return *m_root; }
    const Error& error() const { return m_error; }

private:
    const Value* m_root = &Value::null_value();
    Error m_error = { 0, 0, nullptr };
};

} // namespace ember::json
