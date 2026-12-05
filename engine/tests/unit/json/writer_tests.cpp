// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: writer_tests.cpp
// Brief: json::Writer: exact compact and pretty output, escaping, numbers, overflow, and a
//        Writer -> Document -> Writer round trip.
// ================================================================================================

#include "ember/engine/tests/unit/json/json_test_support.hpp"

#include "ember/engine/bits.hpp"
#include "ember/engine/mem/linear_arena.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;

namespace
{

void write_sample(json::Writer* writer)
{
    writer->begin_object();
    writer->key("name");
    writer->string("Ember");
    writer->key("size");
    writer->begin_array();
    writer->number(640);
    writer->number(448u);
    writer->end_array();
    writer->key("scale");
    writer->number(bit_cast<f32>(0x3DCCCCCDu)); // 0.1: as bits, the EE compiler rounds 0.1f down
    writer->key("flags");
    writer->begin_object();
    writer->key("on");
    writer->boolean(true);
    writer->key("none");
    writer->null();
    writer->end_object();
    writer->key("empty");
    writer->begin_array();
    writer->end_array();
    writer->end_object();
}

// Writes the value back out as the writer would have (for the round trip).
void write_value(json::Writer* writer, const json::Value& value)
{
    switch (value.type())
    {
    case json::Type::Object:
        writer->begin_object();
        for (const json::Value& member : value)
        {
            writer->key(member.key());
            write_value(writer, member);
        }
        writer->end_object();
        break;
    case json::Type::Array:
        writer->begin_array();
        for (const json::Value& element : value)
        {
            write_value(writer, element);
        }
        writer->end_array();
        break;
    case json::Type::String: writer->string(value.as_string()); break;
    case json::Type::Number: writer->number(value.as_f32(0.0f)); break;
    case json::Type::Bool: writer->boolean(value.as_bool(false)); break;
    case json::Type::Null: writer->null(); break;
    }
}

} // namespace

EMBER_TEST(JsonWriter, Compact)
{
    char buffer[256];
    json::Writer writer{ buffer };
    write_sample(&writer);

    EMBER_CHECK(writer.ok());
    EMBER_CHECK(writer.text() ==
                R"({"name":"Ember","size":[640,448],"scale":0.1,"flags":{"on":true,"none":null},"empty":[]})");
    EMBER_CHECK_EQ(std::strlen(buffer), writer.text().size()); // NUL-terminated
}

EMBER_TEST(JsonWriter, Pretty)
{
    char buffer[256];
    json::WriterOptions options;
    options.pretty = true;
    json::Writer writer{ buffer, options };
    write_sample(&writer);

    EMBER_CHECK(writer.ok());
    EMBER_CHECK(writer.text() == "{\n"
                                 "  \"name\": \"Ember\",\n"
                                 "  \"size\": [\n"
                                 "    640,\n"
                                 "    448\n"
                                 "  ],\n"
                                 "  \"scale\": 0.1,\n"
                                 "  \"flags\": {\n"
                                 "    \"on\": true,\n"
                                 "    \"none\": null\n"
                                 "  },\n"
                                 "  \"empty\": []\n"
                                 "}");
}

EMBER_TEST(JsonWriter, ScalarsAndEscapes)
{
    char buffer[128];

    json::Writer text{ buffer };
    text.string("q\"b\\n\nt\tc\x01\x1f \xC3\xA9/");
    EMBER_CHECK(text.ok());
    EMBER_CHECK(text.text() == R"("q\"b\\n\nt\tc\u0001\u001f é/")");

    json::Writer controls{ buffer };
    controls.string("\r\b\f\x7f");
    EMBER_CHECK(controls.text() == "\"\\r\\b\\f\x7f\""); // DEL is not a JSON control character

    json::Writer numbers{ buffer };
    numbers.begin_array();
    numbers.number(-5);
    numbers.number(18446744073709551615ull);
    numbers.number(static_cast<s64>(-9223372036854775807ll - 1));
    numbers.number(bit_cast<f32>(0x7149F2CAu)); // 1e30, as bits for the same reason
    numbers.number(-0.0f);
    numbers.number(0u);
    numbers.end_array();
    EMBER_CHECK(numbers.ok());
    EMBER_CHECK(numbers.text() == "[-5,18446744073709551615,-9223372036854775808,1e+30,-0,0]");

    json::Writer top{ buffer };
    EMBER_CHECK(!top.ok()); // nothing written yet
    top.number(7);
    EMBER_CHECK(top.ok());
    EMBER_CHECK(top.text() == "7");
}

EMBER_TEST(JsonWriter, Overflow)
{
    char buffer[16];
    json::Writer writer{ buffer };
    write_sample(&writer);

    EMBER_CHECK(writer.overflowed());
    EMBER_CHECK(!writer.ok());
    EMBER_CHECK_EQ(writer.text().size(), 15u);          // all but the NUL
    EMBER_CHECK(writer.text() == R"({"name":"Ember")"); // the comma did not fit
    EMBER_CHECK_EQ(std::strlen(buffer), 15u);

    // Nothing more is written once something did not fit.
    char tiny[5];
    json::Writer small{ tiny };
    small.begin_array();
    small.string("abcdef"); // "[\"abc" would not fit
    small.number(1);        // "," and "1" would, but the writer stopped
    small.end_array();
    EMBER_CHECK(small.text() == "[\"ab");
}

EMBER_TEST(JsonWriter, RoundTrip)
{
    char first[512];
    json::Writer writer{ first };
    write_sample(&writer);
    EMBER_REQUIRE(writer.ok());

    mem::LinearArena arena;
    EMBER_REQUIRE(arena.init(json::Document::required_bytes(writer.text()), mem::Tag::Tests));
    json::Document document;
    EMBER_REQUIRE(document.parse(writer.text(), &arena));

    char second[512];
    json::Writer again{ second };
    write_value(&again, document.root());
    EMBER_CHECK(again.ok());
    EMBER_CHECK(again.text() == writer.text());
    arena.shutdown();
}
