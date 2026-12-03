// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: fixed_string_tests.cpp
// Brief: FixedString: assignment, appends, printf formats, truncation reporting, comparisons, and
//        lengths past 255 (the u16 length).
// ================================================================================================

#include "ember/engine/containers/fixed_string.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>
#include <string_view>

using namespace ember;

EMBER_TEST(FixedString, AssignAndAppend)
{
    FixedString<16> text;
    EMBER_CHECK(text.empty());
    EMBER_CHECK_EQ(std::strcmp(text.c_str(), ""), 0);
    EMBER_CHECK_EQ(text.capacity(), 15u);

    EMBER_CHECK(text.assign("abc"));
    EMBER_CHECK(text.append("def"));
    EMBER_CHECK(text.append('!'));
    EMBER_CHECK(text == "abcdef!");
    EMBER_CHECK_EQ(text.size(), 7u);
    EMBER_CHECK_EQ(text[6], '!');
    EMBER_CHECK(!text.truncated());

    // Appending a view of itself.
    EMBER_CHECK(text.append(text.view().substr(0, 3)));
    EMBER_CHECK(text == "abcdef!abc");

    text.clear();
    EMBER_CHECK(text.empty());

    FixedString<16> from_literal = "label";
    FixedString<16> from_view = std::string_view{ "label two", 5 };
    EMBER_CHECK(from_literal == from_view);

    from_literal = "other";
    EMBER_CHECK(from_literal == std::string_view{ "other" });
}

EMBER_TEST(FixedString, TruncationIsReported)
{
    FixedString<8> text;
    EMBER_CHECK(!text.assign("abcdefghij"));
    EMBER_CHECK(text.truncated());
    EMBER_CHECK(text == "abcdefg");
    EMBER_CHECK_EQ(text.size(), 7u);
    EMBER_CHECK_EQ(text.c_str()[7], '\0');

    // Stays set across later appends that fit nothing, until assign/clear.
    EMBER_CHECK(!text.append("x"));
    EMBER_CHECK(text.truncated());
    EMBER_CHECK(text.assign("ok"));
    EMBER_CHECK(!text.truncated());

    EMBER_CHECK(text.append("1234"));
    EMBER_CHECK(!text.append("67")); // Only the 6 fits.
    EMBER_CHECK(text == "ok12346");
    text.clear();
    EMBER_CHECK(!text.truncated());
}

EMBER_TEST(FixedString, Format)
{
    FixedString<32> text;
    EMBER_CHECK(text.format("%d-%s-%u", -42, "x", 7u));
    EMBER_CHECK(text == "-42-x-7");

    EMBER_CHECK(text.append_format(" [%03u]", 5u));
    EMBER_CHECK(text == "-42-x-7 [005]");

    EMBER_CHECK(text.format("%s", "")); // format replaces the text
    EMBER_CHECK(text.empty());

    FixedString<6> small;
    EMBER_CHECK(!small.format("%d", 1234567));
    EMBER_CHECK(small.truncated());
    EMBER_CHECK(small == "12345");
    EMBER_CHECK_EQ(small.size(), 5u);

    EMBER_CHECK(small.format("%d", 1));
    EMBER_CHECK(!small.append_format("%s", "23456"));
    EMBER_CHECK(small == "12345");
}

EMBER_TEST(FixedString, LongerThan255)
{
    FixedString<300> text;

    for (u32 i = 0; i < 299; ++i)
    {
        text.append(static_cast<char>('a' + i % 26));
    }

    EMBER_CHECK_EQ(text.size(), 299u);
    EMBER_CHECK(!text.truncated());
    EMBER_CHECK_EQ(std::strlen(text.c_str()), 299u);
    EMBER_CHECK(!text.append('z'));
    EMBER_CHECK_EQ(text.size(), 299u);

    FixedString<300> copy = text;
    EMBER_CHECK(copy == text);
    EMBER_CHECK_EQ(copy.size(), 299u);
}

EMBER_TEST(FixedString, CompareAcrossCapacities)
{
    const FixedString<8> a = "abc";
    const FixedString<64> b = "abc";
    const FixedString<64> c = "abd";

    EMBER_CHECK(a == b);
    EMBER_CHECK(b == a);
    EMBER_CHECK(!(a == c));
    EMBER_CHECK(a != c);
    EMBER_CHECK("abc" == a);
    EMBER_CHECK(a != "ab");
}
