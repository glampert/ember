// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: reader_tests.cpp
// Brief: json::Reader: event sequences, the RFC 8259 grammar (accepted and rejected text),
//        escapes, nesting limits, error positions, skip(), the comment and trailing-comma
//        options, and number conversions. Inputs sit in exact-size heap blocks for ASan.
// ================================================================================================

#include "ember/engine/tests/unit/json/json_test_support.hpp"

#include "ember/engine/test/test.hpp"

using namespace ember;
using json_tests::accepts;
using json_tests::ExactText;
using json_tests::trace;

EMBER_TEST(JsonReader, Events)
{
    EMBER_CHECK(trace(R"({"a": 1, "b": [true, false, null, "x"], "c": {}, "d": -2.5e3})") ==
                "{ k:a n:1 k:b [ true false null s:x ] k:c { } k:d n:-2.5e3 } $");
    EMBER_CHECK(trace("[[], [[]], {}]") == "[ [ ] [ [ ] ] { } ] $");

    // Any value at the top level, with whitespace around it.
    EMBER_CHECK(trace(" 42 ") == "n:42 $");
    EMBER_CHECK(trace("\"text\"") == "s:text $");
    EMBER_CHECK(trace("\t\r\ntrue\n") == "true $");
    EMBER_CHECK(trace("null") == "null $");
}

EMBER_TEST(JsonReader, Accepts)
{
    const char* const kValid[] = {
        "{}",
        "[]",
        "0",
        "-0",
        "0.5",
        "1e10",
        "1E-2",
        "-12.25e+3",
        "\"\"",
        "\"\\u0000\"",
        R"({"":0})",
        R"({"a":{"b":{"c":[1,2,{"d":null}]}}})",
        R"(["\"\\\/\b\f\n\r\t"])",
        "[1,\n2\r\n,\t3]",
        "\"\xC3\xA9 \xE2\x82\xAC\"", // UTF-8 passes through
        R"(["\uD83D\uDE00"])",
    };

    for (const char* text : kValid)
    {
        if (!EMBER_CHECK(accepts(text)))
        {
            log::error(log::Channel::Test, "  rejected: %s (%s)", text, trace(text).c_str());
        }
    }
}

EMBER_TEST(JsonReader, Rejects)
{
    const char* const kInvalid[] = {
        "",
        " ",
        "{",
        "[",
        "]",
        "{]",
        "[}",
        "[1,]",        // trailing comma
        R"({"a":1,})", // trailing comma
        "[,1]",
        "[1 2]",
        R"({"a" 1})", // missing colon
        R"({"a":})",
        "{a:1}", // unquoted key
        "{1:1}",
        "['x']", // single quotes
        "01",    // leading zero
        "-",
        "1.",
        ".5",
        "+1",
        "0x10",
        "1e",
        "NaN",
        "Infinity",
        "tru",
        "nul",
        "truee",
        "[1] [2]", // two values
        "1 2",
        "\"abc",     // unterminated
        "\"\\x\"",   // invalid escape
        "\"\\u12\"", // short \u
        "\"\\uZZZZ\"",
        "\"\\uD83D\"", // lone high surrogate
        "\"\\uDE00\"", // lone low surrogate
        "\"\\uD83D\\u0041\"",
        "\"tab\there\"", // raw control character
        "\"line\nbreak\"",
        "// comment\n1", // comments need the option
        "/* comment */ 1",
    };

    for (const char* text : kInvalid)
    {
        if (!EMBER_CHECK(!accepts(text)))
        {
            log::error(log::Channel::Test, "  accepted: %s", text);
        }
    }
}

EMBER_TEST(JsonReader, Unescape)
{
    const ExactText text{ R"(["a\"b\\c\/d\b\f\n\r\t", "\u00e9\u20AC", "\uD83D\uDE00", "plain"])" };
    json::Reader reader{ text.view() };
    char buffer[32];
    std::string_view result;

    EMBER_REQUIRE(reader.next() == json::Event::BeginArray);

    EMBER_REQUIRE(reader.next() == json::Event::String);
    EMBER_CHECK(reader.has_escapes());
    EMBER_CHECK(reader.unescape(buffer, &result));
    EMBER_CHECK(result == std::string_view{ "a\"b\\c/d\b\f\n\r\t" });

    EMBER_REQUIRE(reader.next() == json::Event::String);
    EMBER_CHECK(reader.unescape(buffer, &result));
    EMBER_CHECK(result == std::string_view{ "\xC3\xA9\xE2\x82\xAC" }); // é €

    EMBER_REQUIRE(reader.next() == json::Event::String);
    EMBER_CHECK(reader.unescape(buffer, &result));
    EMBER_CHECK(result == std::string_view{ "\xF0\x9F\x98\x80" }); // U+1F600, from a surrogate pair
    char small[3];
    EMBER_CHECK(!reader.unescape(small, &result)); // Four bytes do not fit in three.

    EMBER_REQUIRE(reader.next() == json::Event::String);
    EMBER_CHECK(!reader.has_escapes());
    EMBER_CHECK(reader.raw() == "plain");

    EMBER_CHECK(reader.next() == json::Event::EndArray);
    EMBER_CHECK(reader.next() == json::Event::End);
}

EMBER_TEST(JsonReader, Depth)
{
    FixedString<300> text;

    for (u32 i = 0; i < json::kMaxDepth; ++i)
    {
        text.append('[');
    }
    for (u32 i = 0; i < json::kMaxDepth; ++i)
    {
        text.append(']');
    }
    EMBER_CHECK(accepts(text));

    // One more level.
    FixedString<300> deeper;
    deeper.append('[');
    deeper.append(text.view());
    deeper.append(']');
    EMBER_CHECK(!accepts(deeper));
    EMBER_CHECK(trace(deeper).view().ends_with("!1:129"));
}

EMBER_TEST(JsonReader, ErrorsArePositionedAndFinal)
{
    const ExactText text{ "{\n  \"a\": tru\n}" };
    json::Reader reader{ text.view() };

    EMBER_CHECK(reader.next() == json::Event::BeginObject);
    EMBER_CHECK(reader.next() == json::Event::Key);
    EMBER_CHECK(reader.next() == json::Event::Error);
    EMBER_CHECK_EQ(reader.error().line, 2u);
    EMBER_CHECK_EQ(reader.error().column, 8u); // the 't'
    EMBER_CHECK(reader.error().message != nullptr);
    EMBER_CHECK(reader.next() == json::Event::Error);
    EMBER_CHECK(reader.raw().empty());

    EMBER_CHECK(trace("[1,\n 2,\n x]") == "[ n:1 n:2 !3:2");
    EMBER_CHECK(trace(R"({"a" 1})") == "{ !1:6"); // at the '1' where ':' was expected
}

EMBER_TEST(JsonReader, Skip)
{
    const ExactText text{ R"({"skip": {"x": [1, {"y": 2}], "z": "w"}, "scalar": 5, "keep": [3]})" };
    json::Reader reader{ text.view() };

    EMBER_REQUIRE(reader.next() == json::Event::BeginObject);
    EMBER_REQUIRE(reader.next() == json::Event::Key);
    EMBER_CHECK(reader.raw() == "skip");
    reader.skip(); // the whole object value

    EMBER_REQUIRE(reader.next() == json::Event::Key);
    EMBER_CHECK(reader.raw() == "scalar");
    reader.skip(); // a scalar value

    EMBER_REQUIRE(reader.next() == json::Event::Key);
    EMBER_CHECK(reader.raw() == "keep");
    EMBER_REQUIRE(reader.next() == json::Event::BeginArray);
    EMBER_CHECK_EQ(reader.depth(), 2u);
    reader.skip(); // from the begin
    EMBER_CHECK_EQ(reader.depth(), 1u);
    EMBER_CHECK(reader.next() == json::Event::EndObject);
    EMBER_CHECK(reader.next() == json::Event::End);
}

EMBER_TEST(JsonReader, Options)
{
    const char* const kCommented = "// settings\n{ /* size */ \"width\": 640 // pixels\n}";
    const char* const kTrailing = "{\"a\": [1, 2,],}";

    json::Options comments;
    comments.allow_comments = true;
    json::Options trailing;
    trailing.allow_trailing_commas = true;
    json::Options both = comments;
    both.allow_trailing_commas = true;

    EMBER_CHECK(!accepts(kCommented));
    EMBER_CHECK(accepts(kCommented, comments));
    EMBER_CHECK(!accepts(kCommented, trailing));
    EMBER_CHECK(trace(kCommented, comments) == "{ k:width n:640 } $");

    EMBER_CHECK(!accepts(kTrailing));
    EMBER_CHECK(!accepts(kTrailing, comments));
    EMBER_CHECK(accepts(kTrailing, trailing));
    EMBER_CHECK(trace(kTrailing, trailing) == "{ k:a [ n:1 n:2 ] } $");

    EMBER_CHECK(accepts("/**/[1,]//", both));
    EMBER_CHECK(!accepts("[1,,2]", trailing));         // one comma only
    EMBER_CHECK(!accepts("[,]", trailing));            // not before the first element
    EMBER_CHECK(!accepts("1 /* open", comments));      // unterminated
    EMBER_CHECK(!accepts("{\"a\" /* open", comments)); // unterminated between a key and its ':'
    EMBER_CHECK(!accepts("1 / 2", comments));          // a lone slash is no comment
}

EMBER_TEST(JsonReader, Numbers)
{
    const ExactText text{ "[18446744073709551615, -9223372036854775808, 1.5, 1e2, -0, 4294967296, 2147483648]" };
    json::Reader reader{ text.view() };
    u64 u64_value = 0;
    s64 s64_value = 0;
    s32 s32_value = 0;
    u32 u32_value = 0;
    f32 f32_value = 0.0f;

    EMBER_REQUIRE(reader.next() == json::Event::BeginArray);

    EMBER_REQUIRE(reader.next() == json::Event::Number);
    EMBER_CHECK(reader.raw() == "18446744073709551615"); // the text, exactly
    EMBER_CHECK(reader.to_u64(&u64_value) && u64_value == 18446744073709551615ull);
    EMBER_CHECK(!reader.to_s64(&s64_value));

    EMBER_REQUIRE(reader.next() == json::Event::Number);
    EMBER_CHECK(reader.to_s64(&s64_value) && s64_value == -9223372036854775807ll - 1);

    EMBER_REQUIRE(reader.next() == json::Event::Number);
    EMBER_CHECK(reader.to_f32(&f32_value) && f32_value == 1.5f);
    EMBER_CHECK(!reader.to_s32(&s32_value)); // not an integer

    EMBER_REQUIRE(reader.next() == json::Event::Number);
    EMBER_CHECK(reader.to_f32(&f32_value) && f32_value == 100.0f);
    EMBER_CHECK(!reader.to_u32(&u32_value)); // exponents are not integer syntax

    EMBER_REQUIRE(reader.next() == json::Event::Number);
    EMBER_CHECK(reader.to_s32(&s32_value) && s32_value == 0);

    EMBER_REQUIRE(reader.next() == json::Event::Number);
    EMBER_CHECK(!reader.to_u32(&u32_value)); // 2^32
    EMBER_CHECK(reader.to_u64(&u64_value) && u64_value == 4294967296ull);

    EMBER_REQUIRE(reader.next() == json::Event::Number);
    EMBER_CHECK(!reader.to_s32(&s32_value)); // 2^31
    EMBER_CHECK(reader.to_u32(&u32_value) && u32_value == 2147483648u);

    EMBER_CHECK(reader.next() == json::Event::EndArray);
    EMBER_CHECK(!reader.to_f32(&f32_value)); // not a number token
}

EMBER_TEST(JsonReader, TruncatedInputStaysInBounds)
{
    // Every prefix of a document: none may read past its exact-size block (ASan), and only the
    // whole text is accepted.
    const std::string_view full = R"({"key": ["s\u00e9", 12.5e-3, true, null, {"n": -0}], "x": "\"y\""})";

    for (usize length = 0; length <= full.size(); ++length)
    {
        const bool accepted = accepts(full.substr(0, length));
        EMBER_CHECK_EQ(accepted, length == full.size());
    }
}
