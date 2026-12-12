/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         Test for FormatMessage and resources
 * PROGRAMMERS:     Pierre Schweitzer
 *                  Copyright 2026 Leeway Open Software (Spanish system message table)
 */

#include <apitest.h>
#include <string.h>
#include <FormatMessage.h>

WCHAR First[] = L"This is a test message.\r\n";
WCHAR Second[] = L"This is a second test message.\r\n";

/* The system table of kernel32 (errcodes.mc) carries one Spanish block under
 * MAKELANGID(LANG_SPANISH, SUBLANG_NEUTRAL), which the loader finds for every
 * Spanish sub-language. errcodes_es.py writes every message of the table into
 * that block (a row still pending in errcodes-es.tsv would carry the English
 * text), so a Spanish caller never sees ERROR_MR_MID_NOT_FOUND; today every
 * row is translated. */
static const WCHAR FileNotFoundEs[] = L"El sistema no puede encontrar el archivo especificado.\r\n";
static const WCHAR FileNotFoundEn[] = L"The system cannot find the file specified.\r\n";

static PWSTR
SystemMessage(DWORD Id, LANGID Lang)
{
    PWSTR Buffer = NULL;
    DWORD Written;

    SetLastError(0xdeadbeef); /* FormatMessage keeps the last error on success */
    Written = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, Id, Lang, (LPWSTR)&Buffer, 0, NULL);
    ok(Written != 0, "Lang %04x id %lu: unexpected error: %lx\n", Lang, Id, GetLastError());
    ok(GetLastError() != ERROR_MR_MID_NOT_FOUND, "Lang %04x id %lu: message missing from the table\n", Lang, Id);
    ok(Buffer != NULL, "Lang %04x id %lu: no buffer allocated\n", Lang, Id);
    return Buffer;
}

static void
TestSystemSpanish(LANGID Lang)
{
    PWSTR Spanish, English;
    /* One id from each part of the translation, across the whole id space */
    static const DWORD Sample[] = { ERROR_INVALID_PIXEL_FORMAT, ERROR_NOT_CONNECTED, ERROR_PRINTER_NOT_FOUND,
                                    ERROR_DS_BUSY, DNS_ERROR_RCODE_NAME_ERROR, ERROR_SXS_CANT_GEN_ACTCTX,
                                    ERROR_EVT_CHANNEL_NOT_FOUND };
    ULONG i;

    /* A known message comes back with the exact Spanish text */
    Spanish = SystemMessage(ERROR_FILE_NOT_FOUND, Lang);
    if (Spanish)
    {
        ok(wcscmp(Spanish, FileNotFoundEs) == 0, "Lang %04x: mismatching string: %S (expected: %S)\n", Lang, Spanish, FileNotFoundEs);
        LocalFree(Spanish);
    }

    /* Across the table the Spanish text is present and is not the English one */
    for (i = 0; i < ARRAYSIZE(Sample); i++)
    {
        Spanish = SystemMessage(Sample[i], Lang);
        English = SystemMessage(Sample[i], MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US));
        if (Spanish && English)
        {
            ok(Spanish[0] != UNICODE_NULL, "Lang %04x id %lu: empty text\n", Lang, Sample[i]);
            ok(wcscmp(Spanish, English) != 0, "Lang %04x id %lu: still English: %S\n", Lang, Sample[i], Spanish);
        }
        if (Spanish) LocalFree(Spanish);
        if (English) LocalFree(English);
    }
}

START_TEST(FormatMessage)
{
    PWSTR Buffer;
    DWORD Written;

    Buffer = NULL;
    Written = FormatMessageW(FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_ALLOCATE_BUFFER,
                             NULL, MSG_FIRST_MESSAGE, 0, (LPWSTR)&Buffer, 0, NULL);
    ok(Written != 0, "Unexpected error: %lx\n", GetLastError());
    ok(Buffer != NULL, "No buffer allocated\n");
    ok(Written == (sizeof(First) - sizeof(UNICODE_NULL)) / sizeof(WCHAR),
       "Invalid size: %ld (expected: %Iu)\n",
       Written, (sizeof(First) - sizeof(UNICODE_NULL)) / sizeof(WCHAR));
    ok(RtlCompareMemory(Buffer, First, sizeof(First) - sizeof(UNICODE_NULL)) ==
                        sizeof(First) - sizeof(UNICODE_NULL),
       "Mismatching string: %S (expected : %S)\n", Buffer, First);
    LocalFree(Buffer);

    Buffer = NULL;
    Written = FormatMessageW(FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_ALLOCATE_BUFFER,
                             NULL, MSG_SECOND_MESSAGE, 0, (LPWSTR)&Buffer, 0, NULL);
    ok(Written != 0, "Unexpected error: %lx\n", GetLastError());
    ok(Buffer != NULL, "No buffer allocated\n");
    ok(Written == (sizeof(Second) - sizeof(UNICODE_NULL)) / sizeof(WCHAR),
       "Invalid size: %ld (expected: %Iu)\n",
       Written, (sizeof(Second) - sizeof(UNICODE_NULL)) / sizeof(WCHAR));
    ok(RtlCompareMemory(Buffer, Second, sizeof(Second) - sizeof(UNICODE_NULL)) ==
       sizeof(Second) - sizeof(UNICODE_NULL),
       "Mismatching string: %S (expected: %S)\n", Buffer, Second);
    LocalFree(Buffer);

    Buffer = NULL;
    Written = FormatMessageW(FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_ALLOCATE_BUFFER,
                             NULL, MSG_SECOND_MESSAGE + 1, 0, (LPWSTR)&Buffer, 0, NULL);
    ok(Written == 0, "Unexpected success: %ld\n", Written);
    ok(Buffer == NULL, "Unexpected success: %p\n", Buffer);
    ok(GetLastError() == 0x13d, "Unexpected error: %lx\n", GetLastError());

    /* System table: English stays English with an explicit en-US id */
    Buffer = NULL;
    Written = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, ERROR_FILE_NOT_FOUND, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), (LPWSTR)&Buffer, 0, NULL);
    ok(Written != 0, "en-US: unexpected error: %lx\n", GetLastError());
    if (Buffer)
    {
        ok(wcscmp(Buffer, FileNotFoundEn) == 0, "en-US: mismatching string: %S\n", Buffer);
        LocalFree(Buffer);
    }

    /* System table: Spanish (Spain, both sorts) and a Latin American sub-language all reach the neutral Spanish block */
    TestSystemSpanish(MAKELANGID(LANG_SPANISH, SUBLANG_SPANISH_MODERN));   /* 0x0C0A */
    TestSystemSpanish(MAKELANGID(LANG_SPANISH, SUBLANG_SPANISH));          /* 0x040A */
    TestSystemSpanish(MAKELANGID(LANG_SPANISH, SUBLANG_SPANISH_MEXICAN));  /* 0x080A */
}
