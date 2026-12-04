// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: float_conv.cpp
// Brief: The exact decimal behind format_f32 and parse_f32.
//
// A Decimal is up to 128 decimal digits and a decimal point: value = 0.d0 d1 d2 ... * 10^point.
// Multiplying or dividing it by 2^k (k <= 27) is exact digit arithmetic in u32 (n * 10 + 9 stays
// below 2^32), and digits beyond the 128th are dropped but remembered (`truncated`) so rounding
// still sees them. That is enough for every float: the longest halfway point between two floats
// has 112 significant digits. The scheme is the one Plan 9 and Go's strconv use (decimal.go);
// this is written from its description, not copied.
//
//   Parsing: shift the decimal into [0.5, 1) while counting the shifts (the binary exponent),
//   shift left by 24 more and round the integer part to nearest, ties to even.
//   Formatting: the exact decimals of the float and of the two ends of its rounding interval
//   (halfway to each neighbour: what parses back to it). One walk over their digits finds the
//   first length at which truncating or rounding up the float's digits stays inside the
//   interval; when both do, the nearer wins.
// ================================================================================================

#include "ember/engine/float_conv.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/bits.hpp"

#include <cstring>

namespace ember
{
namespace
{

constexpr u32 kMaxDigits = 128;
constexpr u32 kMaxShift = 27;
constexpr u32 kShiftSlack = 9; // A left shift by up to 27 bits (< 10^9) adds at most 9 digits.

constexpr u32 kSignBit = 0x80000000u;
constexpr u32 kMaxBits = 0x7F7FFFFFu; // The largest IEEE float, where parsing saturates.

struct Decimal
{
    u8 digits[kMaxDigits + kShiftSlack];
    u32 count;      // Digits in use; no trailing zeros.
    s32 point;      // value = 0.d0 d1 d2 ... * 10^point
    bool truncated; // Nonzero digits beyond kMaxDigits were dropped.
};

void trim(Decimal* d)
{
    while (d->count > 0 && d->digits[d->count - 1] == 0)
    {
        --d->count;
    }

    if (d->count == 0)
    {
        d->point = 0;
    }
}

void assign(Decimal* d, u32 value)
{
    u8 reversed[10];
    u32 count = 0;

    while (value > 0)
    {
        const u32 quotient = value / 10;
        reversed[count++] = static_cast<u8>(value - quotient * 10);
        value = quotient;
    }

    for (u32 i = 0; i < count; ++i)
    {
        d->digits[i] = reversed[count - 1 - i];
    }

    d->count = count;
    d->point = static_cast<s32>(count);
    d->truncated = false;
    trim(d);
}

// d /= 2^k, k <= kMaxShift.
void shift_right(Decimal* d, u32 k)
{
    u32 read = 0;
    u32 write = 0;
    u32 n = 0;

    // Pick up enough leading digits to produce the first output digit.
    for (; (n >> k) == 0; ++read)
    {
        if (read >= d->count)
        {
            if (n == 0)
            {
                d->count = 0;
                d->point = 0;
                return;
            }

            while ((n >> k) == 0)
            {
                n *= 10;
                ++read;
            }
            break;
        }

        n = n * 10 + d->digits[read];
    }

    d->point -= static_cast<s32>(read) - 1;
    const u32 mask = (1u << k) - 1;

    // Put down a digit, pick up a digit.
    for (; read < d->count; ++read)
    {
        const u32 next = d->digits[read];
        d->digits[write++] = static_cast<u8>(n >> k);
        n = (n & mask) * 10 + next;
    }

    // Then the remainder's digits.
    while (n > 0)
    {
        const u32 digit = n >> k;
        n = (n & mask) * 10;

        if (write < kMaxDigits)
        {
            d->digits[write++] = static_cast<u8>(digit);
        }
        else if (digit > 0)
        {
            d->truncated = true;
        }
    }

    d->count = write;
    trim(d);
}

// d *= 2^k, k <= kMaxShift. Works from the last digit, writing kShiftSlack places further on,
// then moves the result to the front.
void shift_left(Decimal* d, u32 k)
{
    if (d->count == 0)
    {
        return;
    }

    u32 read = d->count;
    u32 write = d->count + kShiftSlack;
    u32 n = 0;

    while (read > 0)
    {
        --read;
        n += static_cast<u32>(d->digits[read]) << k;
        const u32 quotient = n / 10;
        d->digits[--write] = static_cast<u8>(n - quotient * 10);
        n = quotient;
    }

    while (n > 0)
    {
        const u32 quotient = n / 10;
        d->digits[--write] = static_cast<u8>(n - quotient * 10);
        n = quotient;
    }

    u32 count = d->count + kShiftSlack - write;
    d->point += static_cast<s32>(count - d->count);
    std::memmove(d->digits, d->digits + write, count);

    if (count > kMaxDigits)
    {
        for (u32 i = kMaxDigits; i < count; ++i)
        {
            d->truncated = d->truncated || d->digits[i] != 0;
        }
        count = kMaxDigits;
    }

    d->count = count;
    trim(d);
}

// d *= 2^k for any k, in steps of at most kMaxShift.
void shift(Decimal* d, s32 k)
{
    while (k > 0)
    {
        const u32 step = k > static_cast<s32>(kMaxShift) ? kMaxShift : static_cast<u32>(k);
        shift_left(d, step);
        k -= static_cast<s32>(step);
    }

    while (k < 0)
    {
        const u32 step = -k > static_cast<s32>(kMaxShift) ? kMaxShift : static_cast<u32>(-k);
        shift_right(d, step);
        k += static_cast<s32>(step);
    }
}

// Whether keeping `keep` digits should round up: to nearest, ties to even. Dropped digits beyond
// the buffer (`truncated`) make an apparent tie a little more than half.
bool should_round_up(const Decimal& d, u32 keep)
{
    if (keep >= d.count)
    {
        return false;
    }

    if (d.digits[keep] == 5 && keep + 1 == d.count && !d.truncated)
    {
        return keep > 0 && (d.digits[keep - 1] % 2) == 1;
    }

    return d.digits[keep] >= 5;
}

void round_down(Decimal* d, u32 keep)
{
    if (keep < d->count)
    {
        d->count = keep;
        d->truncated = false;
        trim(d);
    }
}

void round_up(Decimal* d, u32 keep)
{
    if (keep >= d->count)
    {
        return;
    }

    for (u32 i = keep; i > 0; --i)
    {
        if (d->digits[i - 1] < 9)
        {
            ++d->digits[i - 1];
            d->count = i;
            d->truncated = false;
            return;
        }
    }

    // All nines: 0.999 becomes 1.000.
    d->digits[0] = 1;
    d->count = 1;
    d->truncated = false;
    ++d->point;
}

// The integer part, rounded to nearest. Only used where it fits (below 2^25).
u32 rounded_integer(const Decimal& d)
{
    EMBER_ASSERT_MSG(d.point >= 0 && d.point <= 9, "rounded_integer out of range (point %d)", d.point);
    const u32 point = static_cast<u32>(d.point);
    u32 n = 0;
    u32 i = 0;

    for (; i < point && i < d.count; ++i)
    {
        n = n * 10 + d.digits[i];
    }

    for (; i < point; ++i)
    {
        n *= 10;
    }

    return should_round_up(d, point) ? n + 1 : n;
}

// The float nearest to |d| (ties to even), as bits without the sign: kMaxBits when above the
// IEEE range, zero when below the normal range. `d` is consumed.
u32 to_float_bits(Decimal* d)
{
    if (d->count == 0 || d->point < -45)
    {
        return 0; // Below 1e-46: smaller than any float.
    }

    if (d->point > 40)
    {
        return kMaxBits; // At least 1e39.
    }

    // Shifts that move the point by about one place each without overshooting, by the point's
    // distance from zero: floor(log2(10^i)) for i < 9.
    static constexpr u8 kShifts[] = { 1, 3, 6, 9, 13, 16, 19, 23, 26 };
    s32 exponent = 0;

    while (d->point > 0)
    {
        const u32 k = d->point >= 9 ? kMaxShift : kShifts[d->point];
        shift_right(d, k);
        exponent += static_cast<s32>(k);
    }

    while (d->point < 0 || (d->point == 0 && d->digits[0] < 5))
    {
        const u32 k = -d->point >= 9 ? kMaxShift : kShifts[-d->point];
        shift_left(d, k);
        exponent -= static_cast<s32>(k);
    }

    // Now in [0.5, 1); a float's significand is in [1, 2).
    --exponent;

    // Below the normal range, line the significand up with the smallest normal exponent so the
    // rounding below happens at the right place; the result then flushes unless it rounds up.
    if (exponent < -126)
    {
        shift(d, exponent + 126);
        exponent = -126;
    }

    if (exponent > 127)
    {
        return kMaxBits;
    }

    // 1 + 23 significand bits, rounded.
    shift_left(d, 24);
    u32 significand = rounded_integer(*d);

    if (significand == (2u << 23)) // Rounding carried into a new bit.
    {
        significand >>= 1;
        ++exponent;

        if (exponent > 127)
        {
            return kMaxBits;
        }
    }

    if ((significand & (1u << 23)) == 0)
    {
        return 0; // Would be a denormal: flushed, as the EE does.
    }

    return (static_cast<u32>(exponent + 127) << 23) | (significand & 0x7FFFFFu);
}

bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

struct NumberText
{
    bool negative;
    bool has_fraction;
    bool has_exponent;
};

// Reads a JSON number into `d`. False when `text` is not exactly one number.
bool read_number(std::string_view text, Decimal* d, NumberText* info)
{
    const usize size = text.size();
    usize i = 0;

    d->count = 0;
    d->point = 0;
    d->truncated = false;
    *info = NumberText{ false, false, false };

    if (i < size && text[i] == '-')
    {
        info->negative = true;
        ++i;
    }

    if (i >= size || !is_digit(text[i]))
    {
        return false;
    }

    // Significant digits start at the first nonzero digit; `seen` counts them past the buffer.
    s32 seen = 0;
    const auto add_digit = [&](u32 digit)
    {
        if (d->count < kMaxDigits)
        {
            d->digits[d->count++] = static_cast<u8>(digit);
        }
        else if (digit != 0)
        {
            d->truncated = true;
        }
        ++seen;
    };

    if (text[i] == '0')
    {
        ++i;
        if (i < size && is_digit(text[i]))
        {
            return false; // Leading zeros.
        }
    }
    else
    {
        for (; i < size && is_digit(text[i]); ++i)
        {
            add_digit(static_cast<u32>(text[i] - '0'));
        }
    }

    d->point = seen;

    if (i < size && text[i] == '.')
    {
        info->has_fraction = true;
        ++i;

        if (i >= size || !is_digit(text[i]))
        {
            return false;
        }

        for (; i < size && is_digit(text[i]); ++i)
        {
            const u32 digit = static_cast<u32>(text[i] - '0');

            if (digit == 0 && seen == 0)
            {
                --d->point; // A leading zero after the point.
            }
            else
            {
                add_digit(digit);
            }
        }
    }

    if (i < size && (text[i] == 'e' || text[i] == 'E'))
    {
        info->has_exponent = true;
        ++i;
        bool negative_exponent = false;

        if (i < size && (text[i] == '+' || text[i] == '-'))
        {
            negative_exponent = text[i] == '-';
            ++i;
        }

        if (i >= size || !is_digit(text[i]))
        {
            return false;
        }

        s32 exponent = 0;
        for (; i < size && is_digit(text[i]); ++i)
        {
            if (exponent < 100000) // Far past any float; keeps the sum in range.
            {
                exponent = exponent * 10 + (text[i] - '0');
            }
        }

        d->point += negative_exponent ? -exponent : exponent;
    }

    if (i != size)
    {
        return false;
    }

    trim(d);
    return true;
}

// significand * 2^exponent, exactly: at most 113 significant digits for a float or the
// midpoints beside it, well inside kMaxDigits.
Decimal exact_decimal(u32 significand, s32 exponent)
{
    Decimal d;
    assign(&d, significand);
    shift(&d, exponent);
    return d;
}

// The digit at `index` (0 is the first), and 0 beyond either end.
u32 digit_at(const Decimal& d, s32 index)
{
    return index >= 0 && index < static_cast<s32>(d.count) ? d.digits[index] : 0u;
}

// Cuts `exact` (a float's decimal) to the fewest digits that stay inside its rounding interval,
// lower to upper, both ends included when `inclusive`. When rounding down and rounding up at that
// length both do, the nearer wins (ties to even).
//
// One walk over the columns, from upper's first digit (the largest of the three). Going down a
// column:
// - Rounding down (truncating) stays inside once exact's digits so far are above lower's, or
//   equal to all of lower's when inclusive.
// - Rounding up adds one unit of the column. It stays inside while upper's digits so far are at
//   least two units above exact's, or one unit with more of upper to come (or none, when
//   inclusive). That difference only grows, so it is counted up to 2 and no further.
// Exact itself is inside, so by its last digit rounding down always fits.
void shortest(Decimal* exact, const Decimal& lower, const Decimal& upper, bool inclusive)
{
    const s32 exact_offset = upper.point - exact->point; // 0 or 1 columns behind upper
    const s32 lower_offset = upper.point - lower.point;
    const s32 exact_count = static_cast<s32>(exact->count);

    bool above_lower = false;
    u32 units_below_upper = 0;

    for (s32 column = 0; column - exact_offset < exact_count; ++column)
    {
        const s32 index = column - exact_offset;
        const u32 digit = digit_at(*exact, index);
        const u32 lower_digit = digit_at(lower, column - lower_offset);
        const u32 upper_digit = digit_at(upper, column);

        above_lower = above_lower || digit != lower_digit;
        const u32 units = units_below_upper * 10 + upper_digit - digit; // upper >= exact: never wraps
        units_below_upper = units < 2 ? units : 2;

        const bool lower_ends = column - lower_offset + 1 >= static_cast<s32>(lower.count);
        const bool upper_ends = column + 1 >= static_cast<s32>(upper.count);
        const bool down_fits = above_lower || (inclusive && lower_ends);
        const bool up_fits = units_below_upper == 2 || (units_below_upper == 1 && (inclusive || !upper_ends));

        const u32 keep = static_cast<u32>(index + 1);
        if (down_fits && up_fits)
        {
            if (should_round_up(*exact, keep))
            {
                round_up(exact, keep);
            }
            else
            {
                round_down(exact, keep);
            }
            return;
        }

        if (down_fits)
        {
            round_down(exact, keep);
            return;
        }

        if (up_fits)
        {
            round_up(exact, keep);
            return;
        }
    }
}

[[maybe_unused]] u32 put_text(char* out, u32 length, const char* text) // PC only: inf, nan
{
    while (*text != '\0')
    {
        out[length++] = *text++;
    }
    return length;
}

// Writes the digits with a decimal point and/or exponent (see the header for the format).
u32 put_digits(char* out, u32 length, const Decimal& d)
{
    const s32 exponent = d.point - 1; // value = d0.d1d2... * 10^exponent
    const u32 count = d.count;

    if (exponent >= -5 && exponent < 9)
    {
        if (d.point <= 0)
        {
            out[length++] = '0';
            out[length++] = '.';
            for (s32 i = d.point; i < 0; ++i)
            {
                out[length++] = '0';
            }
            for (u32 i = 0; i < count; ++i)
            {
                out[length++] = static_cast<char>('0' + d.digits[i]);
            }
        }
        else
        {
            const u32 point = static_cast<u32>(d.point);
            for (u32 i = 0; i < count || i < point; ++i)
            {
                if (i == point)
                {
                    out[length++] = '.';
                }
                out[length++] = static_cast<char>('0' + (i < count ? d.digits[i] : 0));
            }
        }

        return length;
    }

    out[length++] = static_cast<char>('0' + d.digits[0]);
    if (count > 1)
    {
        out[length++] = '.';
        for (u32 i = 1; i < count; ++i)
        {
            out[length++] = static_cast<char>('0' + d.digits[i]);
        }
    }

    out[length++] = 'e';
    out[length++] = exponent < 0 ? '-' : '+';
    const u32 magnitude = static_cast<u32>(exponent < 0 ? -exponent : exponent);
    if (magnitude >= 100)
    {
        out[length++] = static_cast<char>('0' + magnitude / 100);
    }
    out[length++] = static_cast<char>('0' + (magnitude / 10) % 10);
    out[length++] = static_cast<char>('0' + magnitude % 10);
    return length;
}

// A JSON integer's sign and magnitude, up to `positive_limit` (or `negative_limit` after a '-').
bool parse_integer(std::string_view text, u64 positive_limit, u64 negative_limit, bool* negative, u64* magnitude)
{
    const usize size = text.size();
    usize i = 0;
    *negative = false;

    if (i < size && text[i] == '-')
    {
        *negative = true;
        ++i;
    }

    if (i >= size || !is_digit(text[i]) || (text[i] == '0' && i + 1 < size))
    {
        return false; // Empty, not a digit, or a leading zero.
    }

    // One 64-bit division before the loop (a libgcc call on the EE), none per digit.
    const u64 limit = *negative ? negative_limit : positive_limit;
    const u64 limit_tens = limit / 10;
    const u64 limit_units = limit - limit_tens * 10;
    u64 value = 0;

    for (; i < size; ++i)
    {
        if (!is_digit(text[i]))
        {
            return false;
        }

        const u64 digit = static_cast<u64>(text[i] - '0');
        if (value > limit_tens || (value == limit_tens && digit > limit_units))
        {
            return false;
        }
        value = value * 10 + digit;
    }

    *magnitude = value;
    return true;
}

} // namespace

u32 format_f32(f32 value, char* out, u32 capacity)
{
    EMBER_ASSERT_MSG(capacity >= kMaxFloatChars, "format_f32 needs %u bytes", kMaxFloatChars);
    (void)capacity;

    const u32 bits = bit_cast<u32>(value);
    const u32 magnitude_bits = bits & ~kSignBit;
    const u32 biased_exponent = magnitude_bits >> 23;
    const u32 fraction = magnitude_bits & 0x7FFFFFu;
    u32 length = 0;

    if ((bits & kSignBit) != 0)
    {
        out[length++] = '-';
    }

#if !EMBER_PLATFORM_PS2
    if (biased_exponent == 255)
    {
        length = fraction != 0 ? put_text(out, 0, "nan") : put_text(out, length, "inf");
        out[length] = '\0';
        return length;
    }
#endif // !EMBER_PLATFORM_PS2

    // The EE reads exponent 0 as zero whatever the fraction; a PC's denormals print their value.
    if (biased_exponent == 0 && (EMBER_PLATFORM_PS2 || fraction == 0))
    {
        out[length++] = '0';
        out[length] = '\0';
        return length;
    }

    // value = significand * 2^exponent
    const u32 significand = biased_exponent == 0 ? fraction : (fraction | 0x800000u);
    const s32 exponent = static_cast<s32>(biased_exponent == 0 ? 1 : biased_exponent) - 150;
    Decimal digits = exact_decimal(significand, exponent);

    if (biased_exponent == 0 || biased_exponent == 255)
    {
        // Nothing parses back to these: a PC denormal (parsing flushes it) or, on the EE, a value
        // past the IEEE range (parsing saturates it). Nine digits, rounded to nearest.
        if (should_round_up(digits, 9))
        {
            round_up(&digits, 9);
        }
        else
        {
            round_down(&digits, 9);
        }
    }
    else
    {
        // What parses back: everything closer to this float than to its neighbours, the halfway
        // points included when the significand is even (ties go to even). Below a power of two
        // the neighbour is half as far, except below the smallest normal float, where parsing
        // still rounds up from half a step below. Above the IEEE maximum, the upper end is where
        // parsing starts to saturate, so the text never relies on saturation.
        const Decimal upper = exact_decimal(2 * significand + 1, exponent - 1);
        const Decimal lower = fraction == 0 && biased_exponent > 1 ? exact_decimal(4 * significand - 1, exponent - 2)
                                                                   : exact_decimal(2 * significand - 1, exponent - 1);
        shortest(&digits, lower, upper, (significand & 1) == 0);
    }

    length = put_digits(out, length, digits);
    out[length] = '\0';
    return length;
}

bool parse_f32(std::string_view text, f32* out)
{
    Decimal d;
    NumberText info;

    if (!read_number(text, &d, &info))
    {
        return false;
    }

    const u32 sign = info.negative ? kSignBit : 0u;

    // Small integers convert exactly as they are.
    if (!info.has_fraction && !info.has_exponent && d.point <= 7)
    {
        u32 value = 0;
        for (s32 i = 0; i < d.point; ++i)
        {
            value = value * 10 + (static_cast<u32>(i) < d.count ? d.digits[i] : 0u);
        }

        const f32 magnitude = static_cast<f32>(value);
        *out = bit_cast<f32>(bit_cast<u32>(magnitude) | sign);
        return true;
    }

    *out = bit_cast<f32>(to_float_bits(&d) | sign);
    return true;
}

bool parse_s64(std::string_view text, s64* out)
{
    bool negative;
    u64 magnitude;

    if (!parse_integer(text, 0x7FFFFFFFFFFFFFFFull, 0x8000000000000000ull, &negative, &magnitude))
    {
        return false;
    }

    // Two's complement of the magnitude: -2^63 included.
    *out = static_cast<s64>(negative ? 0 - magnitude : magnitude);
    return true;
}

bool parse_u64(std::string_view text, u64* out)
{
    bool negative;
    u64 magnitude;

    // Only "-0" may carry a sign.
    if (!parse_integer(text, 0xFFFFFFFFFFFFFFFFull, 0, &negative, &magnitude))
    {
        return false;
    }

    *out = magnitude;
    return true;
}

} // namespace ember
