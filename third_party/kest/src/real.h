#ifndef KEST_REAL_H
#define KEST_REAL_H

#include <stdbool.h>
#include <stddef.h>

// Numbers read from text and written as text, by whole numbers alone. The C
// library's own calls are not asked: they use the decimal point of the host's
// locale and round by the mode its thread is in, and whether the last digit is
// right is up to each library.

// A number read the way the language spells one, with `.` before its fraction,
// from the front of `text`: decimal or hexadecimal, of any length, or `inf`,
// `infinity` or `nan`, in any case. It is the `double` nearest to what is
// written, or the nearest `f32` where `narrow`, and of two as near the even
// one. An `f32` is not read as a `double` first, which would round it twice.
// Puts where the number ended in `end` when that is not NULL, and `text` there
// when there was none. Sets `errno` to `ERANGE` where a number is too large for
// any of its width, which is then an infinity; one too small for any is nought
// and no error.
double kest_real_read(const char *text, char **end, bool narrow);

// The same, read from the `length` bytes at `text` and nothing past them, and
// `inf` and `nan` are not read: a literal in a source file, which is as long as
// it was written and has the rest of the file after it.
double kest_real_read_within(const char *text, size_t length, bool narrow);

// And written that way: `conversion` is `g` or `a`, as `printf` writes a
// `double` in the C locale, with `digits` the precision of a `g` from 1 to 17,
// or below nought for the 6 it has when none is said. Answers how long the text
// is as written into `into`, as `kest_put` does.
size_t kest_real_write(char *into, size_t room, char conversion, int digits,
                       double value);

// A number the way the language writes one: the shortest text that reads back
// as the same number, which is an `f32` where `narrow`, with a `.0` where
// nothing else says that it is not a whole number. Answers as `kest_real_write`
// does.
int kest_write_real(char *buffer, size_t size, double value, bool narrow);

#endif
