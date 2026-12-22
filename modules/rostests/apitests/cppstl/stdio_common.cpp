/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     __stdio_common_vs*printf: termination and return value per option bits
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

// Compiled into cppstl_apitest (a module on msvcrt: msvcrt_stdio_common answers) and into
// cppstl17_apitest (ucrtbase.dll answers). The rules are those of the UCRT's common_vsprintf.
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <apitest.h>

#ifndef _CRT_INTERNAL_PRINTF_STANDARD_SNPRINTF_BEHAVIOR
// The classic CRT headers: declare what libc++ imports and the UCRT option bits.
#define _CRT_INTERNAL_PRINTF_LEGACY_VSPRINTF_NULL_TERMINATION (1ULL << 0)
#define _CRT_INTERNAL_PRINTF_STANDARD_SNPRINTF_BEHAVIOR       (1ULL << 1)
#define _CRT_INTERNAL_PRINTF_LEGACY_WIDE_SPECIFIERS           (1ULL << 2)
extern "C" int __cdecl __stdio_common_vsprintf(unsigned __int64, char*, size_t, const char*, _locale_t, va_list);
extern "C" int __cdecl __stdio_common_vswprintf(unsigned __int64, wchar_t*, size_t, const wchar_t*, _locale_t, va_list);
extern "C" int __cdecl __stdio_common_vsnprintf_s(unsigned __int64, char*, size_t, size_t, const char*, _locale_t, va_list);
#endif

namespace
{

const unsigned __int64 Legacy = _CRT_INTERNAL_PRINTF_LEGACY_VSPRINTF_NULL_TERMINATION;
const unsigned __int64 Standard = _CRT_INTERNAL_PRINTF_STANDARD_SNPRINTF_BEHAVIOR;
const unsigned __int64 Neither = 0;

int Narrow(unsigned __int64 options, char* buffer, size_t count, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    int result = __stdio_common_vsprintf(options, buffer, count, format, NULL, args);
    va_end(args);
    return result;
}

int Wide(unsigned __int64 options, wchar_t* buffer, size_t count, const wchar_t* format, ...)
{
    va_list args;
    va_start(args, format);
    int result = __stdio_common_vswprintf(options, buffer, count, format, NULL, args);
    va_end(args);
    return result;
}

int NarrowS(char* buffer, size_t count, size_t maxCount, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    int result = __stdio_common_vsnprintf_s(0, buffer, count, maxCount, format, NULL, args);
    va_end(args);
    return result;
}

// buffer[0..count) is the output, buffer[count] must stay untouched.
void Check(const char* what, unsigned __int64 options, size_t count, int expectedResult, const char* expectedBytes, size_t expectedLength)
{
    char buffer[8];
    memset(buffer, 'x', sizeof(buffer));
    int result = Narrow(options, buffer, count, "%s", "abc");
    ok(result == expectedResult, "%s: returned %d, expected %d\n", what, result, expectedResult);
    ok(memcmp(buffer, expectedBytes, expectedLength) == 0, "%s: buffer '%.*s'\n", what, (int)expectedLength, buffer);
    ok(buffer[count] == 'x' || expectedLength > count, "%s: wrote past count %u\n", what, (unsigned)count);
}

} // namespace

START_TEST(stdio_common)
{
    // legacy bit (_vsnprintf, vsprintf): exact fit stays unterminated and returns the count,
    // overflow fills the buffer, no terminator, returns -1; room left -> terminated.
    Check("legacy exact fit", Legacy, 3, 3, "abcx", 4);
    Check("legacy overflow", Legacy, 2, -1, "abx", 3);
    Check("legacy room", Legacy, 4, 3, "abc\0x", 5);
    {
        char buffer[4] = { 'x', 'x', 'x', 'x' };
        int result = Narrow(Legacy, buffer, 0, "%s", "abc");
        ok(result == -1, "legacy count 0: returned %d, expected -1\n", result);
        result = Narrow(Legacy, buffer, 0, "%s", "");
        ok(result == 0, "legacy count 0 empty: returned %d, expected 0\n", result);
        ok(buffer[0] == 'x', "legacy count 0 wrote to the buffer\n");
    }

    // standard bit (snprintf): always terminated, returns the length the whole output needs.
    Check("standard exact fit", Standard, 3, 3, "ab\0x", 4);
    Check("standard overflow", Standard, 2, 3, "a\0x", 3);
    Check("standard room", Standard, 4, 3, "abc\0x", 5);
    {
        char buffer[4] = { 'x', 'x', 'x', 'x' };
        int result = Narrow(Standard, buffer, 0, "%s", "abc");
        ok(result == 3, "standard count 0: returned %d, expected 3\n", result);
        ok(buffer[0] == 'x', "standard count 0 wrote to the buffer\n");
        result = Narrow(Standard, NULL, 0, "%s", "abcdef");
        ok(result == 6, "standard NULL buffer: returned %d, expected 6\n", result);
    }

    // neither bit (_vsnprintf_l and friends through the headers): terminated, overflow and
    // exact fit truncate at count-1 and return -2, count 0 returns -1.
    Check("neither exact fit", Neither, 3, -2, "ab\0x", 4);
    Check("neither overflow", Neither, 2, -2, "a\0x", 3);
    Check("neither room", Neither, 4, 3, "abc\0x", 5);
    {
        char buffer[4] = { 'x', 'x', 'x', 'x' };
        int result = Narrow(Neither, buffer, 0, "%s", "abc");
        ok(result == -1, "neither count 0: returned %d, expected -1\n", result);
    }

    // _vsnprintf_s: exact fit is a full write with the terminator; _TRUNCATE overflow keeps
    // count-1 characters, terminates and returns -1.
    {
        char buffer[8];
        memset(buffer, 'x', sizeof(buffer));
        int result = NarrowS(buffer, 4, 3, "%s", "abc");
        ok(result == 3, "_vsnprintf_s exact fit: returned %d, expected 3\n", result);
        ok(memcmp(buffer, "abc\0x", 5) == 0, "_vsnprintf_s exact fit: buffer '%.4s'\n", buffer);
        memset(buffer, 'x', sizeof(buffer));
        result = NarrowS(buffer, 4, _TRUNCATE, "%s", "abcdef");
        ok(result == -1, "_vsnprintf_s truncate: returned %d, expected -1\n", result);
        ok(memcmp(buffer, "abc\0x", 5) == 0, "_vsnprintf_s truncate: buffer '%.4s'\n", buffer);
        memset(buffer, 'x', sizeof(buffer));
        result = NarrowS(buffer, 8, _TRUNCATE, "%s", "abc");
        ok(result == 3, "_vsnprintf_s room: returned %d, expected 3\n", result);
        ok(memcmp(buffer, "abc\0x", 5) == 0, "_vsnprintf_s room: buffer '%.4s'\n", buffer);
    }

    // The wide entry point follows the same rules.
    {
        wchar_t buffer[8];
        wmemset(buffer, L'x', 8);
        int result = Wide(Legacy, buffer, 3, L"%ls", L"abc");
        ok(result == 3 && wmemcmp(buffer, L"abcx", 4) == 0, "wide legacy exact fit: returned %d, buffer '%.4ls'\n", result, buffer);
        wmemset(buffer, L'x', 8);
        result = Wide(Legacy, buffer, 2, L"%ls", L"abc");
        ok(result == -1 && wmemcmp(buffer, L"abx", 3) == 0, "wide legacy overflow: returned %d, buffer '%.3ls'\n", result, buffer);
        wmemset(buffer, L'x', 8);
        result = Wide(Standard, buffer, 3, L"%ls", L"abc");
        ok(result == 3 && wmemcmp(buffer, L"ab\0x", 4) == 0, "wide standard exact fit: returned %d, buffer '%.2ls'\n", result, buffer);
        wmemset(buffer, L'x', 8);
        result = Wide(Neither, buffer, 3, L"%ls", L"abc");
        ok(result == -2 && wmemcmp(buffer, L"ab\0x", 4) == 0, "wide neither exact fit: returned %d, buffer '%.2ls'\n", result, buffer);
        wmemset(buffer, L'x', 8);
        result = Wide(Standard, buffer, 8, L"%hs", "abc");
        ok(result == 3 && wcscmp(buffer, L"abc") == 0, "wide %%hs: returned %d, buffer '%ls'\n", result, buffer);
        // %s with the legacy wide specifiers bit is the natural width: a wchar_t string.
        wmemset(buffer, L'x', 8);
        result = Wide(Standard | _CRT_INTERNAL_PRINTF_LEGACY_WIDE_SPECIFIERS, buffer, 8, L"%s", L"abc");
        ok(result == 3 && wcscmp(buffer, L"abc") == 0, "wide legacy %%s: returned %d, buffer '%ls'\n", result, buffer);
        wmemset(buffer, L'x', 8);
        result = Wide(Standard, buffer, 0, L"%ls", L"abc");
        ok(result == 3 && buffer[0] == L'x', "wide standard count 0: returned %d\n", result);
        result = Wide(Legacy, buffer, 0, L"%ls", L"abc");
        ok(result == -1 && buffer[0] == L'x', "wide legacy count 0: returned %d\n", result);
    }
}
