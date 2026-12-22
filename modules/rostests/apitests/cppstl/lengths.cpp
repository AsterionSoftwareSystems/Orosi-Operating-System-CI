/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     printf length modifiers hh, j, t, z and the %n store width through the module's CRT
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

// Compiled into cppstl_apitest (msvcrt's printf engine) and cppstl17_apitest (ucrtbase).
#include <climits>
#include <cstddef>
#include <stdint.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <apitest.h>

namespace
{

void Check(const char* format, const char* expected, ...)
{
    char buffer[64];
    va_list args;
    va_start(args, expected);
    int result = _vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    ok(result == (int)strlen(expected) && strcmp(buffer, expected) == 0,
       "%s: got '%s' (%d), expected '%s'\n", format, buffer, result, expected);
}

void CheckWide(const wchar_t* format, const wchar_t* expected, ...)
{
    wchar_t buffer[64];
    va_list args;
    va_start(args, expected);
    int result = _vsnwprintf(buffer, 64, format, args);
    va_end(args);
    ok(result == (int)wcslen(expected) && wcscmp(buffer, expected) == 0,
       "%ls: got '%ls' (%d), expected '%ls'\n", format, buffer, result, expected);
}

} // namespace

START_TEST(lengths)
{
    Check("%hhd", "44", 300);
    Check("%hhu", "44", 300);
    Check("%hhd", "-1", -1);
    Check("%hhx", "ff", 0x1ff);
    Check("%hd", "-1", 0xffff);
    Check("%jd", "-9223372036854775808", (intmax_t)LLONG_MIN);
    Check("%ju", "18446744073709551615", (uintmax_t)ULLONG_MAX);
    Check("%jx", "ffffffffffffffff", (uintmax_t)ULLONG_MAX);
    Check("%td", "-5", (ptrdiff_t)-5);
    Check("%tu", "7", (ptrdiff_t)7);
    Check("%zu", "7", (size_t)7);
    Check("%zd", "-7", (ptrdiff_t)-7);
    Check("%lld %hhd %jd", "1 2 3", 1LL, 2, (intmax_t)3);
    CheckWide(L"%hhd", L"44", 300);
    CheckWide(L"%jd", L"-9223372036854775808", (intmax_t)LLONG_MIN);
    CheckWide(L"%td", L"-5", (ptrdiff_t)-5);

#ifdef _ACRTIMP
    _set_printf_count_output(1); // the UCRT keeps %n off until the module turns it on
#endif
    char buffer[16];
    signed char chars[3] = { 0x55, 0x55, 0x55 };
    _snprintf(buffer, sizeof(buffer), "abc%hhn", &chars[1]);
    ok(chars[1] == 3 && chars[0] == 0x55 && chars[2] == 0x55, "%%hhn: %d %d %d\n", chars[0], chars[1], chars[2]);
    short shorts[3] = { 0x5555, 0x5555, 0x5555 };
    _snprintf(buffer, sizeof(buffer), "abcd%hn", &shorts[1]);
    ok(shorts[1] == 4 && shorts[0] == 0x5555 && shorts[2] == 0x5555, "%%hn: %d %d %d\n", shorts[0], shorts[1], shorts[2]);
    long long wide = -1;
    _snprintf(buffer, sizeof(buffer), "abcde%lln", &wide);
    ok(wide == 5, "%%lln: %lld\n", wide);
    wide = -1;
    _snprintf(buffer, sizeof(buffer), "ab%I64n", &wide);
    ok(wide == 2, "%%I64n: %lld\n", wide);
    size_t sizes[3] = { SIZE_MAX, SIZE_MAX, SIZE_MAX };
    _snprintf(buffer, sizeof(buffer), "abcdef%zn", &sizes[1]);
    ok(sizes[1] == 6 && sizes[0] == SIZE_MAX && sizes[2] == SIZE_MAX, "%%zn: %llu\n", (unsigned long long)sizes[1]);
    sizes[1] = SIZE_MAX;
    _snprintf(buffer, sizeof(buffer), "abcdefgh%In", &sizes[1]);
    ok(sizes[1] == 8 && sizes[0] == SIZE_MAX && sizes[2] == SIZE_MAX, "%%In: %llu\n", (unsigned long long)sizes[1]);
    sizes[1] = SIZE_MAX;
    _snwprintf(reinterpret_cast<wchar_t*>(buffer), 8, L"ab%zn", &sizes[1]);
    ok(sizes[1] == 2 && sizes[0] == SIZE_MAX && sizes[2] == SIZE_MAX, "wide %%zn: %llu\n", (unsigned long long)sizes[1]);
    ptrdiff_t diffs[3] = { -1, -1, -1 };
    _snprintf(buffer, sizeof(buffer), "abcdefg%tn", &diffs[1]);
    ok(diffs[1] == 7 && diffs[0] == -1 && diffs[2] == -1, "%%tn: %lld\n", (long long)diffs[1]);
    int ints[3] = { -1, -1, -1 };
    _snprintf(buffer, sizeof(buffer), "abc%I32n", &ints[1]);
    ok(ints[1] == 3 && ints[0] == -1 && ints[2] == -1, "%%I32n: %d\n", ints[1]);
    int plain = -1;
    _snprintf(buffer, sizeof(buffer), "a%n", &plain);
    ok(plain == 1, "%%n: %d\n", plain);
    shorts[1] = 0x5555;
    _snwprintf(reinterpret_cast<wchar_t*>(buffer), 8, L"abc%hn", &shorts[1]);
    ok(shorts[1] == 3 && shorts[0] == 0x5555 && shorts[2] == 0x5555, "wide %%hn: %d %d %d\n", shorts[0], shorts[1], shorts[2]);
}
