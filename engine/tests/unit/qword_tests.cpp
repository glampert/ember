// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: qword_tests.cpp
// Brief: copy_qword/copy_qwords/store_qword. On PS2 these exercise the lq/sq/pcpyld asm: every
//        byte lands where Qword's layout says, and nothing beyond the destination is written.
// ================================================================================================

#include "ember/engine/qword.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;

namespace
{

constexpr u32 kGuardByte = 0xA5;

// Byte i of qword q holds q * 16 + i (mod 256).
void fill_pattern(Qword* qwords, u32 count)
{
    for (u32 q = 0; q < count; ++q)
    {
        for (u32 i = 0; i < 16; ++i)
        {
            qwords[q].b[i] = static_cast<u8>(q * 16 + i);
        }
    }
}

void fill_guard(Qword* qwords, u32 count)
{
    for (u32 q = 0; q < count; ++q)
    {
        for (u32 i = 0; i < 16; ++i)
        {
            qwords[q].b[i] = static_cast<u8>(kGuardByte);
        }
    }
}

// Copies N qwords into a guarded buffer and checks the copy and both guards.
template<u32 N>
bool copy_lands_exactly()
{
    Qword src[N];
    Qword dst[N + 2]; // One guard qword on each side.

    fill_pattern(src, N);
    fill_guard(dst, N + 2);

    copy_qwords<N>(&dst[1], src);

    bool ok = true;
    for (u32 i = 0; i < 16; ++i)
    {
        ok = ok && dst[0].b[i] == kGuardByte && dst[N + 1].b[i] == kGuardByte;
    }

    for (u32 q = 0; q < N; ++q)
    {
        for (u32 i = 0; i < 16; ++i)
        {
            ok = ok && dst[q + 1].b[i] == src[q].b[i];
        }
    }

    return ok;
}

} // namespace

EMBER_TEST(Qword, CopyOne)
{
    Qword src;
    Qword dst;
    fill_pattern(&src, 1);
    fill_guard(&dst, 1);

    copy_qword(&dst, &src);

    EMBER_CHECK_EQ(dst.dw[0], src.dw[0]);
    EMBER_CHECK_EQ(dst.dw[1], src.dw[1]);
}

EMBER_TEST(Qword, CopyPair)
{
    Qword src[2];
    Qword dst[2];
    fill_pattern(src, 2);
    fill_guard(dst, 2);

    copy_qword_pair(dst, src);

    for (u32 q = 0; q < 2; ++q)
    {
        EMBER_CHECK_EQ(dst[q].dw[0], src[q].dw[0]);
        EMBER_CHECK_EQ(dst[q].dw[1], src[q].dw[1]);
    }
}

EMBER_TEST(Qword, CopyManyStaysInBounds)
{
    EMBER_CHECK(copy_lands_exactly<1>());
    EMBER_CHECK(copy_lands_exactly<2>());
    EMBER_CHECK(copy_lands_exactly<3>());
    EMBER_CHECK(copy_lands_exactly<4>());
    EMBER_CHECK(copy_lands_exactly<7>());
}

EMBER_TEST(Qword, StoreHalves)
{
    Qword q[3];
    fill_guard(q, 3);

    store_qword(&q[1], 0x0706050403020100ull, 0x0F0E0D0C0B0A0908ull);

    for (u32 i = 0; i < 16; ++i)
    {
        EMBER_CHECK_EQ(q[1].b[i], i); // `lo` at the lower address.
        EMBER_CHECK_EQ(q[0].b[i], kGuardByte);
        EMBER_CHECK_EQ(q[2].b[i], kGuardByte);
    }
}

EMBER_TEST(Qword, StoreWords)
{
    Qword q;
    fill_guard(&q, 1);

    store_qword(&q, 0x11111111u, 0x22222222u, 0x33333333u, 0xFFFFFFFFu);

    EMBER_CHECK_EQ(q.sw[0], 0x11111111u);
    EMBER_CHECK_EQ(q.sw[1], 0x22222222u);
    EMBER_CHECK_EQ(q.sw[2], 0x33333333u);
    EMBER_CHECK_EQ(q.sw[3], 0xFFFFFFFFu); // No sign extension leaking into the neighbour word.
}
