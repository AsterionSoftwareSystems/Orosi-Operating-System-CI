/*
 * PROJECT:     LiberNT CRT library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     UCRT __stdio_common_* entry points over msvcrt, for modules built on msvcrt
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

// libc++ and libc++abi are built against the UCRT headers, so their printf calls arrive as
// __stdio_common_v*printf. A module on msvcrt resolves them here, next to __acrt_iob_func,
// and the FILE it passes stays with the CRT that opened it.
#ifdef __GNUC__

#include <stdio.h>
#include <stdarg.h>
#include <wchar.h>

#define UCRT_PRINTF_LEGACY_VSPRINTF_NULL_TERMINATION 0x01
#define UCRT_PRINTF_STANDARD_SNPRINTF_BEHAVIOR       0x02

#ifdef WIN64
#define IMPORT_ALIAS(name) const void* __imp_##name = name
#else
#define IMPORT_ALIAS(name) const void* _imp__##name = name
#endif

int __cdecl __stdio_common_vfprintf(unsigned __int64 options, FILE* file, const char* format, _locale_t locale, va_list args)
{
    (void)options; (void)locale;
    return vfprintf(file, format, args);
}
IMPORT_ALIAS(__stdio_common_vfprintf);

int __cdecl __stdio_common_vfwprintf(unsigned __int64 options, FILE* file, const wchar_t* format, _locale_t locale, va_list args)
{
    (void)options; (void)locale;
    return vfwprintf(file, format, args);
}
IMPORT_ALIAS(__stdio_common_vfwprintf);

// The termination and return rules are those of the UCRT's common_vsprintf (sdk/lib/ucrt/stdio/output.cpp):
//   legacy bit (_vsnprintf, vsprintf): exact fit keeps count characters unterminated and returns count,
//     an overflow writes count characters, no terminator, returns -1;
//   standard bit (snprintf): always terminated, returns the length the whole output needs;
//   neither: terminated, an overflow truncates at count-1 and returns -2.
// msvcrt's _vsnprintf is the legacy rule itself.
int __cdecl __stdio_common_vsprintf(unsigned __int64 options, char* buffer, size_t count, const char* format, _locale_t locale, va_list args)
{
    va_list copy;
    int needed;

    (void)locale;
    va_copy(copy, args);
    needed = _vscprintf(format, copy);
    va_end(copy);
    if (needed < 0 || buffer == NULL)
        return needed;
    if (count == 0)
    {
        if (options & UCRT_PRINTF_STANDARD_SNPRINTF_BEHAVIOR)
            return needed;
        return (options & UCRT_PRINTF_LEGACY_VSPRINTF_NULL_TERMINATION) && needed == 0 ? 0 : -1;
    }
    if ((size_t)needed < count)
    {
        vsprintf(buffer, format, args);
        return needed;
    }
    if (options & UCRT_PRINTF_LEGACY_VSPRINTF_NULL_TERMINATION)
        return _vsnprintf(buffer, count, format, args);
    _vsnprintf(buffer, count - 1, format, args);
    buffer[count - 1] = 0;
    return (options & UCRT_PRINTF_STANDARD_SNPRINTF_BEHAVIOR) ? needed : -2;
}
IMPORT_ALIAS(__stdio_common_vsprintf);

int __cdecl __stdio_common_vswprintf(unsigned __int64 options, wchar_t* buffer, size_t count, const wchar_t* format, _locale_t locale, va_list args)
{
    va_list copy;
    int needed;

    (void)locale;
    va_copy(copy, args);
    needed = _vscwprintf(format, copy);
    va_end(copy);
    if (needed < 0 || buffer == NULL)
        return needed;
    if (count == 0)
    {
        if (options & UCRT_PRINTF_STANDARD_SNPRINTF_BEHAVIOR)
            return needed;
        return (options & UCRT_PRINTF_LEGACY_VSPRINTF_NULL_TERMINATION) && needed == 0 ? 0 : -1;
    }
    if ((size_t)needed < count)
    {
        _vsnwprintf(buffer, count, format, args);
        buffer[needed] = 0;
        return needed;
    }
    if (options & UCRT_PRINTF_LEGACY_VSPRINTF_NULL_TERMINATION)
        return _vsnwprintf(buffer, count, format, args);
    _vsnwprintf(buffer, count - 1, format, args);
    buffer[count - 1] = 0;
    return (options & UCRT_PRINTF_STANDARD_SNPRINTF_BEHAVIOR) ? needed : -2;
}
IMPORT_ALIAS(__stdio_common_vswprintf);

int __cdecl __stdio_common_vsprintf_s(unsigned __int64 options, char* buffer, size_t count, const char* format, _locale_t locale, va_list args)
{
    (void)options; (void)locale;
    return vsprintf_s(buffer, count, format, args);
}
IMPORT_ALIAS(__stdio_common_vsprintf_s);

int __cdecl __stdio_common_vsnprintf_s(unsigned __int64 options, char* buffer, size_t count, size_t max_count, const char* format, _locale_t locale, va_list args)
{
    (void)options; (void)locale;
    return _vsnprintf_s(buffer, count, max_count, format, args);
}
IMPORT_ALIAS(__stdio_common_vsnprintf_s);

int __cdecl __stdio_common_vswprintf_s(unsigned __int64 options, wchar_t* buffer, size_t count, const wchar_t* format, _locale_t locale, va_list args)
{
    (void)options; (void)locale;
    return vswprintf_s(buffer, count, format, args);
}
IMPORT_ALIAS(__stdio_common_vswprintf_s);

int __cdecl __stdio_common_vsnwprintf_s(unsigned __int64 options, wchar_t* buffer, size_t count, size_t max_count, const wchar_t* format, _locale_t locale, va_list args)
{
    (void)options; (void)locale;
    return _vsnwprintf_s(buffer, count, max_count, format, args);
}
IMPORT_ALIAS(__stdio_common_vsnwprintf_s);

#endif
