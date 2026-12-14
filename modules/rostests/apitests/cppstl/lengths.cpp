/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     printf length modifiers hh, j, t and z through the module's CRT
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
}
