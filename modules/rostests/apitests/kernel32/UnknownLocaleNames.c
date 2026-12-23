/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Language names without data of their own. All values measured on Windows 11 26100.
 */

#include "precomp.h"

#define UNSPECIFIED 0x1000 /* LOCALE_CUSTOM_UNSPECIFIED */

/* Not in our headers */
typedef int (WINAPI *PFN_GetNumberFormatEx)(LPCWSTR, DWORD, LPCWSTR, const NUMBERFMTW *, LPWSTR, int);
typedef int (WINAPI *PFN_GetCurrencyFormatEx)(LPCWSTR, DWORD, LPCWSTR, const CURRENCYFMTW *, LPWSTR, int);
typedef int (WINAPI *PFN_ResolveLocaleName)(LPCWSTR, LPWSTR, int);

static const struct
{
    PCWSTR Name;
    PCWSTR Result; /* NULL: refused */
} Names[] =
{
    { L"zz", L"zz" }, { L"ZZ", L"zz" }, { L"zzz", L"zzz" }, { L"zz-ZZ", L"zz-ZZ" }, { L"ZZ_zz", L"zz-ZZ" },
    { L"zz-Latn", L"zz-Latn" }, { L"zz-LATN-zz", L"zz-Latn-ZZ" }, { L"zz-419", L"zz-419" }, { L"en-XX", L"en-XX" },
    { L"en-Latn-US", L"en-Latn-US" }, { L"de-DE_foobar", L"de-DE-foobar" }, { L"zz-ZZ-1996", L"zz-ZZ-1996" },
    { L"zz-latn-ZZ-foo", L"zz-Latn-ZZ-foo" }, { L"zz-x-private", L"zz-x-private" }, { L"x-foo", L"x-foo" },
    { L"i-klingon", L"i-klingon" }, { L"en-US-u-co-phonebk", L"en-US-u-co-phonebk" }, { L"z-ZZ", L"z-ZZ" },
    { L"zz-DE-a", L"zz-DE-a" }, { L"zz-DE-ABC1-DE", L"zz-DE-abc1-de" }, { L"zz-u-CO-Phonebk", L"zz-u-co-phonebk" },
    { L"zz-x-a-b", L"zz-x-a-b" }, { L"a-FOO", L"a-FOO" }, { L"A-foo", L"a-FOO" }, /* found again in any case */
    { L"zz-x", NULL }, { L"en_US_x", NULL }, { L"zz-1-ab", NULL }, { L"zz-DE-abcdefghi", NULL }, { L"zh-yue-HK", NULL },
    { L"a", NULL }, { L"zzzz", NULL }, { L"zzzz-ZZ", NULL }, { L"zzz-ZZZ", NULL }, { L"zz_foobar", NULL }, { L"zz-41", NULL },
    { L"en-U", NULL }, { L"en-USA", NULL }, { L"z1-ZZ", NULL }, { L"zz-1Z", NULL }, { L"zz-abcdefgh", NULL },
    { L"zz-", NULL }, { L"-zz", NULL }, { L"-", NULL }, { L"zz--ZZ", NULL }, { L"zz-ZZ-", NULL }, { L"zz+ZZ", NULL },
    { L"zz ZZ", NULL }, { L"\x00e9\x00e9", NULL }, { L"!zz", NULL },
};

static const struct
{
    PCWSTR Name;
    LCTYPE Type;
    PCWSTR Value;
} Values[] =
{
    { L"zz-ES", LOCALE_ILANGUAGE, L"1000" },
    { L"zz-ES", LOCALE_SENGLISHDISPLAYNAME, L"Unknown Locale (zz-ES)" },
    { L"zz-ES", LOCALE_SNATIVEDISPLAYNAME, L"Unknown Locale (zz-ES)" },
    { L"zz-ES", LOCALE_SENGLANGUAGE, L"Unknown Language (zz)" },
    { L"zz-ES", LOCALE_SENGCOUNTRY, L"Unknown Region (ES)" },
    { L"zz-ES", LOCALE_SABBREVLANGNAME, L"ZZZ" },
    { L"zz-ES", LOCALE_SABBREVCTRYNAME, L"ZZZ" },
    { L"zz-ES", LOCALE_ICOUNTRY, L"34" },
    { L"zz-ES", LOCALE_IDEFAULTCOUNTRY, L"1" },
    { L"zz-ES", LOCALE_SCURRENCY, L"\x20ac" },
    { L"zz-ES", LOCALE_SINTLSYMBOL, L"EUR" },
    { L"zz-ES", LOCALE_SISO639LANGNAME, L"zz" },
    { L"zz-ES", LOCALE_SISO639LANGNAME2, L"zz" },
    { L"zz-ES", LOCALE_SISO3166CTRYNAME, L"ES" },
    { L"zz-ES", LOCALE_SISO3166CTRYNAME2, L"ZZZ" },
    { L"zz-ES", LOCALE_IGEOID, L"217" },
    { L"zz-ES", LOCALE_SPARENT, L"zz" },
    { L"zz-ES", LOCALE_SSORTLOCALE, L"zz-ES" },
    { L"zz-ES", LOCALE_INEUTRAL, L"0" },
    { L"zz-ES", LOCALE_SSHORTDATE, L"MM/dd/yyyy" },
    { L"zz-Latn-ZZ", LOCALE_SENGLANGUAGE, L"Unknown Language (zz-Latn)" },
    { L"zz-Latn-ZZ", LOCALE_SPARENT, L"zz-Latn" },
    { L"zz-Latn-ZZ", LOCALE_IGEOID, L"39070" },
    { L"zz-ES-foobar", LOCALE_SENGLANGUAGE, L"Unknown Language (zz-ES)" },
    { L"zz-ES-x-foo", LOCALE_SPARENT, L"zz-ES" },
    { L"zz-x-foo", LOCALE_SPARENT, L"zz" },
    { L"zz-419", LOCALE_SCURRENCY, L"\x00a4" },
    { L"zz-x-foo", LOCALE_SENGLANGUAGE, L"Unknown Language (zz-x-foo)" },
    { L"z-ZZ", LOCALE_SENGLANGUAGE, L"Unknown Language (z-ZZ)" },
    { L"z-ZZ", LOCALE_SISO639LANGNAME, L"und" },
    { L"z-ZZ", LOCALE_SPARENT, L"" },
    { L"zz", LOCALE_IGEOID, L"244" },
    { L"zz", LOCALE_ILANGUAGE, L"1000" },
    { L"zz", LOCALE_INEUTRAL, L"1" },
    { L"zz", LOCALE_SPARENT, L"" },
    { L"zz", LOCALE_SISO3166CTRYNAME, L"ZZ" },
    { L"de-XX", LOCALE_SABBREVLANGNAME, L"DEU" },
    { L"de-XX", LOCALE_SISO639LANGNAME2, L"deu" },
    { L"de-XX", LOCALE_IDEFAULTLANGUAGE, L"0407" },
    { L"de-XX", LOCALE_ICOUNTRY, L"1" },
    { L"de-XX", LOCALE_SCURRENCY, L"\x00a4" },
    { L"de-XX", LOCALE_SINTLSYMBOL, L"XDR" },
    { L"de-XX", LOCALE_SENGCURRNAME, L"International Monetary Fund" },
    { L"de-XX", LOCALE_SDECIMAL, L"," },
    { L"de-XX", LOCALE_SPARENT, L"de" },
    { L"de-Latn", LOCALE_SINTLSYMBOL, L"XDR" },
    { L"de-Latn", LOCALE_SENGCOUNTRY, L"Unknown Region (" },
    { L"de-DE-foobar", LOCALE_SENGCOUNTRY, L"Unknown Region (DE)" },
    { L"de-DE-foobar", LOCALE_SENGCURRNAME, L"Euro" },
    { L"de-DE-foobar", LOCALE_SABBREVCTRYNAME, L"DEU" },
    { L"de-DE-foobar", LOCALE_ICOUNTRY, L"49" },
    { L"de-DE-foobar", LOCALE_IDEFAULTCOUNTRY, L"49" },
};

static void Test_Names(void)
{
    WCHAR Buffer[LOCALE_NAME_MAX_LENGTH];
    LCID Lcid;
    ULONG i;
    int Ret;

    for (i = 0; i < ARRAYSIZE(Names); i++)
    {
        PCWSTR Name = Names[i].Name, Result = Names[i].Result;

        Buffer[0] = UNICODE_NULL;
        SetLastError(0xdeadbeef);
        Ret = GetLocaleInfoEx(Name, LOCALE_SNAME, Buffer, ARRAYSIZE(Buffer));
        if (Result)
            ok(Ret == lstrlenW(Result) + 1 && !lstrcmpW(Buffer, Result), "%ls: got %d, %ls\n", Name, Ret, Buffer);
        else
            ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "%ls: got %d, error %lu\n", Name, Ret, GetLastError());

        ok(!IsValidLocaleName(Name) == !Result, "%ls: IsValidLocaleName is wrong\n", Name);

        Lcid = LocaleNameToLCID(Name, 0);
        ok(Lcid == (Result ? UNSPECIFIED : 0), "%ls: got LCID %lx\n", Name, Lcid);
        Lcid = LocaleNameToLCID(Name, LOCALE_ALLOW_NEUTRAL_NAMES);
        ok(Lcid == (Result ? UNSPECIFIED : 0), "%ls: got neutral LCID %lx\n", Name, Lcid);
    }
}

static void Test_Values(void)
{
    WCHAR Buffer[100];
    DWORD Number = 0;
    ULONG i;
    int Ret;

    for (i = 0; i < ARRAYSIZE(Values); i++)
    {
        Buffer[0] = UNICODE_NULL;
        Ret = GetLocaleInfoEx(Values[i].Name, Values[i].Type | LOCALE_NOUSEROVERRIDE, Buffer, ARRAYSIZE(Buffer));
        ok(Ret == lstrlenW(Values[i].Value) + 1 && !lstrcmpW(Buffer, Values[i].Value), "%ls type %lx: got %d, '%ls'\n",
           Values[i].Name, Values[i].Type, Ret, Buffer);
    }

    Ret = GetLocaleInfoEx(L"zz-ZZ", LOCALE_ILANGUAGE | LOCALE_RETURN_NUMBER, (PWSTR)&Number, sizeof(Number) / sizeof(WCHAR));
    ok(Ret == 2 && Number == UNSPECIFIED, "got %d, %lx\n", Ret, Number);

    Ret = GetLocaleInfoEx(L"zz-ZZ", LOCALE_SNAME, NULL, 0);
    ok(Ret == 6, "got %d\n", Ret);
    SetLastError(0xdeadbeef);
    Ret = GetLocaleInfoEx(L"zz-ZZ", LOCALE_SNAME, Buffer, 5);
    ok(!Ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "got %d, error %lu\n", Ret, GetLastError());
}

static void Test_Users(void)
{
    static const SYSTEMTIME Time = { 2026, 12, 3, 23, 13, 5, 7, 0 };
    HMODULE Kernel32 = GetModuleHandleW(L"kernel32.dll");
    PFN_GetNumberFormatEx pGetNumberFormatEx = (PFN_GetNumberFormatEx)GetProcAddress(Kernel32, "GetNumberFormatEx");
    PFN_GetCurrencyFormatEx pGetCurrencyFormatEx = (PFN_GetCurrencyFormatEx)GetProcAddress(Kernel32, "GetCurrencyFormatEx");
    PFN_ResolveLocaleName pResolveLocaleName = (PFN_ResolveLocaleName)GetProcAddress(Kernel32, "ResolveLocaleName");
    NLSVERSIONINFOEX Version = { sizeof(Version) };
    WCHAR Buffer[100];

    ok(pGetNumberFormatEx && pGetCurrencyFormatEx && pResolveLocaleName, "missing exports\n");
    if (!pGetNumberFormatEx || !pGetCurrencyFormatEx || !pResolveLocaleName)
        return;

    ok(GetDateFormatEx(L"de-XX", DATE_LONGDATE, &Time, NULL, Buffer, ARRAYSIZE(Buffer), NULL) &&
       !lstrcmpW(Buffer, L"Mittwoch, 23. Dezember 2026"), "got '%ls'\n", Buffer);
    ok(GetDateFormatEx(L"zz-ZZ", DATE_SHORTDATE, &Time, NULL, Buffer, ARRAYSIZE(Buffer), NULL) &&
       !lstrcmpW(Buffer, L"12/23/2026"), "got '%ls'\n", Buffer);
    ok(GetTimeFormatEx(L"en-XX", 0, &Time, NULL, Buffer, ARRAYSIZE(Buffer)) &&
       !lstrcmpW(Buffer, L"1:05:07 PM"), "got '%ls'\n", Buffer);
    ok(pGetNumberFormatEx(L"de-XX", 0, L"-1234567.891", NULL, Buffer, ARRAYSIZE(Buffer)) &&
       !lstrcmpW(Buffer, L"-1.234.567,89"), "got '%ls'\n", Buffer);
    ok(pGetCurrencyFormatEx(L"de-XX", 0, L"-1234567.891", NULL, Buffer, ARRAYSIZE(Buffer)) &&
       !lstrcmpW(Buffer, L"-1.234.567,89 \x00a4"), "got '%ls'\n", Buffer);

    /* Known names without an LCID of their own keep their formats too */
    ok(GetDateFormatEx(L"en-150", DATE_SHORTDATE | LOCALE_NOUSEROVERRIDE, &Time, NULL, Buffer, ARRAYSIZE(Buffer), NULL) &&
       !lstrcmpW(Buffer, L"23/12/2026"), "got '%ls'\n", Buffer);
    ok(pGetNumberFormatEx(L"es-419", LOCALE_NOUSEROVERRIDE, L"1234567.891", NULL, Buffer, ARRAYSIZE(Buffer)) &&
       !lstrcmpW(Buffer, L"1,234,567.89"), "got '%ls'\n", Buffer);

    SetLastError(0xdeadbeef);
    ok(!GetDateFormatEx(L"zz-", 0, &Time, NULL, Buffer, ARRAYSIZE(Buffer), NULL), "succeeded\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got error %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!GetTimeFormatEx(L"zz-", 0, &Time, NULL, Buffer, ARRAYSIZE(Buffer)), "succeeded\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got error %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!pGetCurrencyFormatEx(L"zz-", 0, L"1", NULL, Buffer, ARRAYSIZE(Buffer)), "succeeded\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got error %lu\n", GetLastError());
    ok(CompareStringEx(L"zz-ZZ", 0, L"a", -1, L"B", -1, NULL, NULL, 0) == CSTR_LESS_THAN, "wrong order\n");
    ok(LCMapStringEx(L"zz-ZZ", LCMAP_UPPERCASE, L"i\x00f1", -1, Buffer, ARRAYSIZE(Buffer), NULL, NULL, 0) == 3 &&
       !lstrcmpW(Buffer, L"I\x00d1"), "got '%ls'\n", Buffer);
    ok(GetNLSVersionEx(COMPARE_STRING, L"zz-ZZ", &Version) && Version.dwEffectiveId == UNSPECIFIED,
       "got id %lx\n", Version.dwEffectiveId);

    /* No substitute with data: the parent, or an empty name */
    ok(pResolveLocaleName(L"en-XX", Buffer, ARRAYSIZE(Buffer)) == 6 && !lstrcmpW(Buffer, L"en-US"), "got '%ls'\n", Buffer);
    ok(pResolveLocaleName(L"zz-ZZ", Buffer, ARRAYSIZE(Buffer)) == 1 && !Buffer[0], "got '%ls'\n", Buffer);
}

START_TEST(UnknownLocaleNames)
{
    Test_Names();
    Test_Values();
    Test_Users();
}
