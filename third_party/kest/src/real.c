#include "real.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "diag.h"

// How many significant digits a number is read with. A `double` is decided by
// no more than 767 of them, so past these what is left can only say whether
// the rest is nought, and a digit after the last one kept says that.
#define KEST_REAL_KEPT 800

// A whole number of any size this needs, its lowest thirty-two bits first and
// no nought at the top. The widest is a number of `KEST_REAL_KEPT` digits, or
// what is divided by the five to the power that such a one can have under it,
// and both are under 2720 bits.
#define KEST_REAL_LIMBS 88

typedef struct {
    uint32_t count;
    uint32_t limbs[KEST_REAL_LIMBS];
} Whole;

// Five to the power of nought to thirteen, the most that fits.
#define FIVES 13
static const uint32_t FIVE_TO[FIVES + 1] = {
    1,     5,      25,      125,     625,      3125,      15625,
    78125, 390625, 1953125, 9765625, 48828125, 244140625, 1220703125,
};

static const uint64_t TEN_TO[19] = {
    1,
    10,
    100,
    1000,
    10000,
    100000,
    1000000,
    10000000,
    100000000,
    1000000000,
    10000000000,
    100000000000,
    1000000000000,
    10000000000000,
    100000000000000,
    1000000000000000,
    10000000000000000,
    100000000000000000,
    1000000000000000000,
};

static void whole_set(Whole *whole, uint64_t value) {
    whole->limbs[0] = (uint32_t)value;
    whole->limbs[1] = (uint32_t)(value >> 32);
    whole->count = whole->limbs[1] != 0 ? 2 : whole->limbs[0] != 0 ? 1 : 0;
}

static void whole_times(Whole *whole, uint32_t by, uint32_t more) {
    uint64_t carry = more;
    for (uint32_t i = 0; i < whole->count; i++) {
        carry += (uint64_t)whole->limbs[i] * by;
        whole->limbs[i] = (uint32_t)carry;
        carry >>= 32;
    }
    if (carry != 0) {
        whole->limbs[whole->count++] = (uint32_t)carry;
    }
}

static void whole_times_fives(Whole *whole, int32_t power) {
    for (; power > FIVES; power -= FIVES) {
        whole_times(whole, FIVE_TO[FIVES], 0);
    }
    whole_times(whole, FIVE_TO[power], 0);
}

// Divided, and whether anything was left over.
static bool whole_over(Whole *whole, uint32_t by) {
    uint64_t left = 0;
    for (uint32_t i = whole->count; i-- > 0;) {
        left = (left << 32) | whole->limbs[i];
        whole->limbs[i] = (uint32_t)(left / by);
        left %= by;
    }
    while (whole->count > 0 && whole->limbs[whole->count - 1] == 0) {
        whole->count--;
    }
    return left != 0;
}

// Divided in steps, which leaves the same whole number as at once, and
// something over where any step did.
static bool whole_over_fives(Whole *whole, int32_t power) {
    bool more = false;
    for (; power > FIVES; power -= FIVES) {
        more = whole_over(whole, FIVE_TO[FIVES]) || more;
    }
    return whole_over(whole, FIVE_TO[power]) || more;
}

static void whole_double(Whole *whole, int32_t times) {
    uint32_t across = (uint32_t)times / 32;
    whole_times(whole, UINT32_C(1) << ((uint32_t)times % 32), 0);
    if (across > 0 && whole->count > 0) {
        memmove(whole->limbs + across, whole->limbs,
                whole->count * sizeof(whole->limbs[0]));
        memset(whole->limbs, 0, across * sizeof(whole->limbs[0]));
        whole->count += across;
    }
}

static int32_t bits_in(uint64_t value) {
    int32_t bits = 0;
    for (int32_t step = 32; step > 0; step /= 2) {
        if (value >> step != 0) {
            value >>= step;
            bits += step;
        }
    }
    return bits + (value != 0 ? 1 : 0);
}

static int32_t whole_bits(const Whole *whole) {
    return whole->count == 0 ? 0
                             : (int32_t)(whole->count - 1) * 32 +
                                   bits_in(whole->limbs[whole->count - 1]);
}

// The first sixty-four bits of a number, of which the highest is one, times two
// to the power `raised`, and whether there is more under them.
typedef struct {
    uint64_t bits;
    int32_t raised;
    bool more;
} Top;

static Top top_of(uint64_t value, int32_t raised, bool more) {
    int32_t empty = 64 - bits_in(value);
    Top top = {value << empty, raised - empty, more};
    return top;
}

static Top whole_top(const Whole *whole, int32_t raised, bool more) {
    uint32_t count = whole->count;
    if (count <= 2) {
        uint64_t high = count > 1 ? whole->limbs[1] : 0;
        return top_of(high << 32 | whole->limbs[0], raised, more);
    }
    uint64_t bits =
        (uint64_t)whole->limbs[count - 1] << 32 | whole->limbs[count - 2];
    uint32_t next = whole->limbs[count - 3];
    int32_t empty = 32 - bits_in(whole->limbs[count - 1]);
    if (empty > 0) {
        bits = bits << empty | next >> (32 - empty);
        next <<= empty;
    }
    more = more || next != 0;
    for (uint32_t i = 0; !more && i < count - 3; i++) {
        more = whole->limbs[i] != 0;
    }
    Top top = {bits, raised + (int32_t)(count - 2) * 32 - empty, more};
    return top;
}

static double real_of_bits(uint64_t bits, bool negative) {
    double value = 0.0;
    bits |= (uint64_t)negative << 63;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

#define ENDLESS (UINT64_C(0x7ff) << 52)

// The bits of the `double` nearest to a number, and of two as near the even
// one, or where `narrow` those of the nearest `f32` as a `double`. Rounded once
// either way: the `f32` nearest to the nearest `double` may be another. Those
// of an infinity where it is past the largest.
static uint64_t nearest(Top top, bool narrow) {
    int32_t least = narrow ? -126 : -1022;
    int32_t most = narrow ? 127 : 1023;
    int32_t power = top.raised + 63;
    if (power > most) {
        return ENDLESS;
    }
    // Under the smallest normal number there is a bit less for each power.
    int32_t drop = (narrow ? 40 : 11) + (power < least ? least - power : 0);
    if (drop > 64) {
        return 0;
    }
    uint64_t kept = drop < 64 ? top.bits >> drop : 0;
    uint64_t rest = drop < 64 ? top.bits << (64 - drop) : top.bits;
    uint64_t half = UINT64_C(1) << 63;
    if (rest > half || (rest == half && (top.more || (kept & 1) != 0))) {
        kept++;
    }
    if (kept == 0) {
        return 0;
    }
    // What is kept is a whole number of the last bit's size, which the rounding
    // may have made one bit longer, and then all under the highest is nought.
    int32_t bits = bits_in(kept);
    power = top.raised + drop + bits - 1;
    if (power > most) {
        return ENDLESS;
    }
    if (power < -1022) {
        return kept;
    }
    // The highest bit is one that a normal number does not write down, and
    // adding it makes up for the power being one too low.
    kept = bits > 53 ? kept >> 1 : kept << (53 - bits);
    return ((uint64_t)(power + 1022) << 52) + kept;
}

// The number `whole` times ten to the power `raised`, which is not nought.
static uint64_t scaled(Whole *whole, int32_t raised, bool narrow) {
    if (raised >= 0) {
        whole_times_fives(whole, raised);
        return nearest(whole_top(whole, raised, false), narrow);
    }
    // Five to the power is under two to this one, so what is left of the
    // division has more bits than are asked for.
    int32_t under = -raised * 1189 / 512 + 1;
    int32_t twice = 66 + under - whole_bits(whole);
    if (twice > 0) {
        whole_double(whole, twice);
    } else {
        twice = 0;
    }
    bool more = whole_over_fives(whole, -raised);
    return nearest(whole_top(whole, raised - twice, more), narrow);
}

static int digit_value(char c, bool hex) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (hex && c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (hex && c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

// The character `ahead` places on from `at`, and the end of the text where
// that is at or past `stop`: a number in a source file is a span with the rest
// of the file after it and no end of its own, and a NULL `stop` is a string
// that has one.
static char char_at(const char *at, size_t ahead, const char *stop) {
    return stop == NULL || (size_t)(stop - at) > ahead ? at[ahead] : '\0';
}

// Where `word` ends if it is at the front of `text` in any case, or NULL.
static const char *past_word(const char *text, const char *word) {
    for (; *word != '\0'; word++, text++) {
        if ((*text | 0x20) != *word) {
            return NULL;
        }
    }
    return text;
}

// What is written of a number so far. The digits go into `whole` nine at a
// time, and a hexadecimal one is all in `top` but for whether there is more.
typedef struct {
    Whole whole;
    uint64_t top;
    uint32_t held;
    uint32_t held_count;
    int32_t count;
    // How many digits the point is to the right of the last one kept.
    long long moved;
    bool more;
} Digits;

static void digits_flush(Digits *digits) {
    if (digits->held_count > 0) {
        whole_times(&digits->whole, (uint32_t)TEN_TO[digits->held_count],
                    digits->held);
    }
    digits->held = 0;
    digits->held_count = 0;
}

static void digits_add(Digits *digits, uint32_t digit) {
    digits->held = digits->held * 10 + digit;
    digits->count++;
    if (++digits->held_count == 9) {
        digits_flush(digits);
    }
}

// The exponent at `*at` when there is one written whole, and `*at` past it.
static long long exponent_at(const char **at, const char *stop, char letter) {
    if ((char_at(*at, 0, stop) | 0x20) != letter) {
        return 0;
    }
    const char *after = *at + 1;
    char sign = char_at(after, 0, stop);
    if (sign == '+' || sign == '-') {
        after++;
    }
    char d = char_at(after, 0, stop);
    if (d < '0' || d > '9') {
        return 0;
    }
    long long exponent = 0;
    for (; d >= '0' && d <= '9'; d = char_at(++after, 0, stop)) {
        // Far past where every number is nought or too large to hold, and past
        // what the digits of any text in memory could make up for.
        if (exponent < INT64_C(1000000000000000)) {
            exponent = exponent * 10 + (d - '0');
        }
    }
    *at = after;
    return sign == '-' ? -exponent : exponent;
}

static double real_read(const char *text, const char *stop, char **end,
                        bool narrow) {
    const char *at = text;
    while (char_at(at, 0, stop) == ' ' ||
           (char_at(at, 0, stop) >= '\t' && char_at(at, 0, stop) <= '\r')) {
        at++;
    }
    bool negative = char_at(at, 0, stop) == '-';
    if (char_at(at, 0, stop) == '+' || char_at(at, 0, stop) == '-') {
        at++;
    }
    bool hex = char_at(at, 0, stop) == '0' &&
               (char_at(at, 1, stop) == 'x' || char_at(at, 1, stop) == 'X') &&
               (digit_value(char_at(at, 2, stop), true) >= 0 ||
                (char_at(at, 2, stop) == '.' &&
                 digit_value(char_at(at, 3, stop), true) >= 0));
    if (hex) {
        at += 2;
    }
    if (digit_value(char_at(at, 0, stop), hex) < 0 &&
        !(char_at(at, 0, stop) == '.' &&
          digit_value(char_at(at, 1, stop), hex) >= 0)) {
        // A number with an end is a literal of the language, which is never
        // one of these, so they are read only from a whole string.
        const char *endless = stop == NULL ? past_word(at, "inf") : NULL;
        const char *none = stop == NULL ? past_word(at, "nan") : NULL;
        if (endless != NULL) {
            const char *whole = past_word(endless, "inity");
            at = whole != NULL ? whole : endless;
        } else {
            at = none != NULL ? none : text;
        }
        if (end != NULL) {
            *end = (char *)at;
        }
        // Not a number has one spelling here and no sign.
        return endless != NULL ? real_of_bits(ENDLESS, negative)
               : none != NULL ? real_of_bits(ENDLESS | UINT64_C(1) << 51, false)
                              : 0.0;
    }
    Digits digits;
    digits.whole.count = 0;
    digits.top = 0;
    digits.held = 0;
    digits.held_count = 0;
    digits.count = 0;
    digits.moved = 0;
    digits.more = false;
    bool fraction = false;
    // Noughts before the first digit that is not one are left out, so a number
    // written with a thousand of them is read whole.
    for (;; at++) {
        char c = char_at(at, 0, stop);
        if (c == '.' && !fraction) {
            fraction = true;
            continue;
        }
        int digit = digit_value(c, hex);
        if (digit < 0) {
            break;
        }
        if (digits.count == 0 && digit == 0) {
            digits.moved -= fraction ? 1 : 0;
        } else if (digits.count < (hex ? 16 : KEST_REAL_KEPT)) {
            digits.moved -= fraction ? 1 : 0;
            if (hex) {
                digits.top = digits.top << 4 | (uint32_t)digit;
                digits.count++;
            } else {
                digits_add(&digits, (uint32_t)digit);
            }
        } else {
            digits.more = digits.more || digit != 0;
            digits.moved += fraction ? 0 : 1;
        }
    }
    long long exponent = exponent_at(&at, stop, hex ? 'p' : 'e');
    if (end != NULL) {
        *end = (char *)at;
    }
    if (digits.count == 0) {
        return real_of_bits(0, negative);
    }
    exponent += hex ? digits.moved * 4 : digits.moved;
    // One past the last bit or digit, which says about how large the number is
    // before anything is worked out: what is nought or an infinity is so here.
    long long size = exponent + (hex ? bits_in(digits.top) : digits.count);
    uint64_t bits = 0;
    if (size > (hex ? 1024 : 309)) {
        bits = ENDLESS;
    } else if (size < (hex ? -1074 : -323)) {
        bits = 0;
    } else if (hex) {
        bits =
            nearest(top_of(digits.top, (int32_t)exponent, digits.more), narrow);
    } else {
        if (digits.more) {
            digits_add(&digits, 1);
            exponent--;
        }
        digits_flush(&digits);
        bits = scaled(&digits.whole, (int32_t)exponent, narrow);
    }
    if (bits == ENDLESS) {
        errno = ERANGE;
    }
    return real_of_bits(bits, negative);
}

double kest_real_read(const char *text, char **end, bool narrow) {
    return real_read(text, NULL, end, narrow);
}

double kest_real_read_within(const char *text, size_t length, bool narrow) {
    return real_read(text, text + length, NULL, narrow);
}

// The first digits of a number that is not nought, as a whole number of
// eighteen of them, whether there is more after them, and the power of ten the
// first one stands at.
typedef struct {
    uint64_t digits;
    int32_t power;
    bool more;
} Decimal;

#define DECIMAL_DIGITS 18

static Decimal decimal_of(uint64_t bits) {
    uint64_t kept = bits & ((UINT64_C(1) << 52) - 1);
    int32_t raised = (int32_t)(bits >> 52 & 0x7ff);
    if (raised != 0) {
        kept |= UINT64_C(1) << 52;
    } else {
        raised = 1;
    }
    raised -= 1075;
    // The power of ten of the highest bit, which is that of the number or one
    // under it: times the logarithm of two, which is near enough for every
    // power there is, and rounded down, where a division rounds to nought.
    int32_t highest = raised + bits_in(kept) - 1;
    int32_t power = (highest * 78913 + 400 * (1 << 18)) / (1 << 18) - 400;
    int32_t tens = DECIMAL_DIGITS - 1 - power;
    Whole whole;
    whole_set(&whole, kept);
    bool more = false;
    if (tens >= 0) {
        whole_times_fives(&whole, tens);
        raised += tens;
    } else {
        // Where a number is this large there are more twos in it than fives are
        // taken out.
        whole_double(&whole, raised + tens);
        raised = 0;
        more = whole_over_fives(&whole, -tens);
    }
    Top top = whole_top(&whole, raised, more);
    // Under twice the most that eighteen digits say, so it has bits to spare.
    uint32_t drop = (uint32_t)-top.raised;
    Decimal decimal = {top.bits >> drop, power, top.more};
    decimal.more = decimal.more || top.bits << (64 - drop) != 0;
    if (decimal.digits >= TEN_TO[DECIMAL_DIGITS]) {
        decimal.more = decimal.more || decimal.digits % 10 != 0;
        decimal.digits /= 10;
        decimal.power++;
    }
    return decimal;
}

// The same number to `count` digits, which is fewer: the nearest, and of two as
// near the even one.
static Decimal decimal_to(Decimal decimal, int count) {
    uint64_t unit = TEN_TO[DECIMAL_DIGITS - count];
    uint64_t rest = decimal.digits % unit;
    Decimal to = {decimal.digits / unit, decimal.power, false};
    if (rest > unit / 2 ||
        (rest == unit / 2 && (decimal.more || (to.digits & 1) != 0))) {
        to.digits++;
    }
    if (to.digits == TEN_TO[count]) {
        to.digits /= 10;
        to.power++;
    }
    return to;
}

// The most any of these is long: a sign, seventeen digits, a point, four
// noughts before them or an exponent after them.
#define KEST_REAL_ROOM 32

// A decimal of `count` digits as `%.*g` writes it, and how long that is.
static size_t decimal_text(char *into, Decimal decimal, int count,
                           bool negative) {
    char digits[DECIMAL_DIGITS];
    for (int i = count; i-- > 0;) {
        digits[i] = (char)('0' + decimal.digits % 10);
        decimal.digits /= 10;
    }
    int kept = count;
    while (kept > 1 && digits[kept - 1] == '0') {
        kept--;
    }
    size_t at = 0;
    if (negative) {
        into[at++] = '-';
    }
    int32_t power = decimal.power;
    bool raised = power < -4 || power >= count;
    int before = raised ? 1 : power + 1;
    if (before <= 0) {
        into[at++] = '0';
        into[at++] = '.';
        for (int i = before; i < 0; i++) {
            into[at++] = '0';
        }
    }
    for (int i = 0; i < kept || i < before; i++) {
        if (i == before && i > 0) {
            into[at++] = '.';
        }
        into[at++] = i < kept ? digits[i] : '0';
    }
    if (raised) {
        into[at++] = 'e';
        into[at++] = power < 0 ? '-' : '+';
        uint32_t size = (uint32_t)(power < 0 ? -power : power);
        if (size >= 100) {
            into[at++] = (char)('0' + size / 100);
        }
        into[at++] = (char)('0' + size / 10 % 10);
        into[at++] = (char)('0' + size % 10);
    }
    into[at] = '\0';
    return at;
}

// A number as `%a` writes it: a bit, the rest of them in hexadecimal without
// the noughts at the end, and the power of two.
static size_t hexadecimal_text(char *into, uint64_t bits, bool negative) {
    uint64_t kept = bits & ((UINT64_C(1) << 52) - 1);
    int32_t raised = (int32_t)(bits >> 52 & 0x7ff);
    int32_t power = raised != 0 ? raised - 1023 : kept != 0 ? -1022 : 0;
    size_t at = 0;
    if (negative) {
        into[at++] = '-';
    }
    into[at++] = '0';
    into[at++] = 'x';
    into[at++] = raised != 0 ? '1' : '0';
    if (kept != 0) {
        into[at++] = '.';
    }
    for (; kept != 0; kept = kept << 4 & ((UINT64_C(1) << 52) - 1)) {
        into[at++] = "0123456789abcdef"[kept >> 48];
    }
    into[at++] = 'p';
    into[at++] = power < 0 ? '-' : '+';
    char digits[4];
    size_t count = 0;
    for (uint32_t left = (uint32_t)(power < 0 ? -power : power);
         left != 0 || count == 0; left /= 10) {
        digits[count++] = (char)('0' + left % 10);
    }
    while (count > 0) {
        into[at++] = digits[--count];
    }
    into[at] = '\0';
    return at;
}

static uint64_t bits_of(double value) {
    uint64_t bits = 0;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

size_t kest_real_write(char *into, size_t room, char conversion, int digits,
                       double value) {
    char made[KEST_REAL_ROOM];
    uint64_t bits = bits_of(value);
    bool negative = bits >> 63 != 0;
    bits &= ~(UINT64_C(1) << 63);
    if (room == 0) {
        return 0;
    }
    if (bits >= ENDLESS) {
        return kest_put(into, room, 0, "%s",
                        bits > ENDLESS ? "nan"
                        : negative     ? "-inf"
                                       : "inf");
    }
    if (conversion == 'a') {
        hexadecimal_text(made, bits, negative);
    } else if (bits == 0) {
        return kest_put(into, room, 0, "%s", negative ? "-0" : "0");
    } else {
        int count = digits < 0 ? 6 : digits < 1 ? 1 : digits > 17 ? 17 : digits;
        decimal_text(made, decimal_to(decimal_of(bits), count), count,
                     negative);
    }
    return kest_put(into, room, 0, "%s", made);
}

// How many bits a number has after its first one: all there are room for, or
// fewer where it is so small that the last of them is the least there is.
static int32_t bits_after_the_first(uint64_t bits, bool narrow) {
    int32_t raised = (int32_t)(bits >> 52);
    if (narrow) {
        return raised > 1023 - 126   ? 23
               : raised > 1023 - 149 ? raised - (1023 - 149)
                                     : 0;
    }
    return raised != 0 ? 52 : bits_in(bits) - 1;
}

// Whether a decimal of `count` digits is read as the number with these bits,
// which is `whole` to eighteen.
static bool reads_back(Decimal decimal, int count, Decimal whole, uint64_t bits,
                       bool narrow) {
    // What is read as a number is no farther from it than a half of its last
    // bit, which is under a part in two to the 53 of it, or to the 24, and to
    // fewer where the number is so small that it has fewer. Twice that is asked
    // here, which leaves what is cut off room, and most decimals that are too
    // short are told by it without being read.
    if (decimal.power == whole.power) {
        uint64_t near = decimal.digits * TEN_TO[DECIMAL_DIGITS - count];
        uint64_t off =
            near > whole.digits ? near - whole.digits : whole.digits - near;
        if (off > (whole.digits >> bits_after_the_first(bits, narrow)) + 1) {
            return false;
        }
    }
    Whole read_from;
    whole_set(&read_from, decimal.digits);
    return scaled(&read_from, decimal.power - count + 1, narrow) == bits;
}

int kest_write_real(char *buffer, size_t size, double value, bool narrow) {
    uint64_t bits = bits_of(value);
    bool negative = bits >> 63 != 0;
    bits &= ~(UINT64_C(1) << 63);
    // Not a number has no sign worth printing: which one comes out of a
    // divide is the machine's business and `-nan` says something about the
    // bits rather than about the value. It is also the one answer here that
    // cannot be read back, because there is no way to write it in the
    // language; an infinity is the same and keeps its sign, which does mean
    // something.
    if (bits >= ENDLESS) {
        return (int)kest_real_write(buffer, size, 'g', 17, value);
    }
    if (bits == 0) {
        return (int)kest_put(buffer, size, 0, "%s", negative ? "-0.0" : "0.0");
    }
    char made[KEST_REAL_ROOM];
    char longer[KEST_REAL_ROOM];
    Decimal whole = decimal_of(bits);
    int most = narrow ? 9 : 17;
    // Counting up is where the answer usually is: most numbers a program
    // prints are short.
    int count = 1;
    Decimal decimal = decimal_to(whole, count);
    while (count < most && !reads_back(decimal, count, whole, bits, narrow)) {
        decimal = decimal_to(whole, ++count);
    }
    size_t length = decimal_text(made, decimal, count, negative);
    // Shortest is counted in characters and not in digits, because a number
    // whose digits run out before its point is written with an exponent:
    // `123456792` reads back at nine and at eight it is `1.2345679e+08`, which
    // is fewer digits and more to read. So it is tried again with the digits
    // that reach the point.
    if (decimal.power >= count) {
        for (int wide = decimal.power + 1; wide <= most; wide++) {
            Decimal other = decimal_to(whole, wide);
            if (other.power >= wide ||
                !reads_back(other, wide, whole, bits, narrow)) {
                continue;
            }
            if (decimal_text(longer, other, wide, negative) < length) {
                memcpy(made, longer, sizeof(made));
            }
            break;
        }
    }
    // A float with nothing after the point still gets one, because `3` and
    // `3.0` are not the same value in this language.
    return (int)kest_put(buffer, size, 0, "%s%s", made,
                         strpbrk(made, ".e") == NULL ? ".0" : "");
}
