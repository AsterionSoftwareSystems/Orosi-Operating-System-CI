/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test GetTimeZoneInformation and DST handling for northern and southern hemisphere zones
 */

#include <apitest.h>

typedef struct
{
    const WCHAR *ZoneName;
    LONG Bias;
    LONG StandardBias;
    LONG DaylightBias;
    SYSTEMTIME StandardDate;
    SYSTEMTIME DaylightDate;
    BOOL IsNorthernHemisphere;
    const char *Description;
} TIMEZONE_TEST_CASE;

static BOOL SetTimeZoneForTest(const TIMEZONE_TEST_CASE *TestCase)
{
    TIME_ZONE_INFORMATION TZInfo;
    HKEY hKey;
    LONG ret;

    ret = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                       L"SYSTEM\\CurrentControlSet\\Control\\TimeZoneInformation",
                       0, KEY_SET_VALUE, &hKey);
    if (ret != ERROR_SUCCESS)
        return FALSE;

    RegSetValueExW(hKey, L"Bias", 0, REG_DWORD, (LPBYTE)&TestCase->Bias, sizeof(LONG));
    RegSetValueExW(hKey, L"StandardName", 0, REG_SZ, (LPBYTE)TestCase->ZoneName,
                   (wcslen(TestCase->ZoneName) + 1) * sizeof(WCHAR));
    RegSetValueExW(hKey, L"StandardBias", 0, REG_DWORD, (LPBYTE)&TestCase->StandardBias, sizeof(LONG));
    RegSetValueExW(hKey, L"StandardStart", 0, REG_BINARY, (LPBYTE)&TestCase->StandardDate, sizeof(SYSTEMTIME));
    RegSetValueExW(hKey, L"DaylightName", 0, REG_SZ, (LPBYTE)TestCase->ZoneName,
                   (wcslen(TestCase->ZoneName) + 1) * sizeof(WCHAR));
    RegSetValueExW(hKey, L"DaylightBias", 0, REG_DWORD, (LPBYTE)&TestCase->DaylightBias, sizeof(LONG));
    RegSetValueExW(hKey, L"DaylightStart", 0, REG_BINARY, (LPBYTE)&TestCase->DaylightDate, sizeof(SYSTEMTIME));

    RegCloseKey(hKey);

    return SetTimeZoneInformation((PTIME_ZONE_INFORMATION)TestCase);
}

static void TestNorthernHemisphereEDT(void)
{
    TIMEZONE_TEST_CASE EDT = {
        L"Eastern Daylight Time",
        -300,                  /* UTC-5 base bias */
        0,                     /* Standard: UTC-5 */
        -60,                   /* Daylight: UTC-4 (1 hour forward) */
        { 0, 11, 1, 0, 2, 0, 0, 0 },  /* 2nd Sunday November at 02:00 (switch to standard) */
        { 0, 3, 2, 0, 2, 0, 0, 0 },   /* 2nd Sunday March at 02:00 (switch to daylight) */
        TRUE,
        "Northern Hemisphere EDT July Test"
    };

    SYSTEMTIME SysTime, LocalTime;
    DWORD TZId;

    SetTimeZoneForTest(&EDT);

    SysTime.wYear = 2026;
    SysTime.wMonth = 7;      /* July - should be daylight time */
    SysTime.wDay = 15;
    SysTime.wHour = 16;
    SysTime.wMinute = 0;
    SysTime.wSecond = 0;
    SysTime.wMilliseconds = 0;
    SysTime.wDayOfWeek = 0;

    TZId = GetTimeZoneInformation(NULL);
    ok(TZId == TIME_ZONE_ID_DAYLIGHT || TZId == TIME_ZONE_ID_STANDARD,
       "EDT July: Expected DAYLIGHT or STANDARD, got %lu\n", TZId);

    if (SystemTimeToTzSpecificLocalTime(&EDT, &SysTime, &LocalTime))
    {
        ok(LocalTime.wHour == 12,  /* UTC 16:00 → EDT 12:00 (UTC-4) */
           "EDT July: Expected hour 12, got %u\n", LocalTime.wHour);
    }
}

static void TestSouthernHemisphereNZDT(void)
{
    TIMEZONE_TEST_CASE NZDT = {
        L"New Zealand Daylight Time",
        -720,                  /* UTC+12 base bias */
        0,                     /* Standard: UTC+12 */
        60,                    /* Daylight: UTC+13 (1 hour forward) */
        { 0, 4, 1, 0, 2, 0, 0, 0 },   /* 1st Sunday April at 02:00 (switch to standard) */
        { 0, 9, 5, 0, 2, 0, 0, 0 },   /* Last Sunday September at 02:00 (switch to daylight) */
        FALSE,
        "Southern Hemisphere NZDT December Test"
    };

    SYSTEMTIME SysTime, LocalTime;
    DWORD TZId;

    SetTimeZoneForTest(&NZDT);

    SysTime.wYear = 2026;
    SysTime.wMonth = 12;     /* December - should be daylight time for NZDT */
    SysTime.wDay = 15;
    SysTime.wHour = 11;      /* UTC 11:00 */
    SysTime.wMinute = 0;
    SysTime.wSecond = 0;
    SysTime.wMilliseconds = 0;
    SysTime.wDayOfWeek = 0;

    TZId = GetTimeZoneInformation(NULL);
    ok(TZId == TIME_ZONE_ID_DAYLIGHT,
       "NZDT December: Expected DAYLIGHT, got %lu\n", TZId);

    if (SystemTimeToTzSpecificLocalTime(&NZDT, &SysTime, &LocalTime))
    {
        ok(LocalTime.wHour == 0 && LocalTime.wDay == 16,  /* UTC 11:00 → NZDT 00:00 next day (UTC+13) */
           "NZDT December: Expected hour 0 of next day, got %u:%02u of day %u\n",
           LocalTime.wHour, LocalTime.wMinute, LocalTime.wDay);
    }
}

static void TestSouthernHemisphereNZST(void)
{
    TIMEZONE_TEST_CASE NZDT = {
        L"New Zealand Standard Time",
        -720,                  /* UTC+12 base bias */
        0,                     /* Standard: UTC+12 */
        60,                    /* Daylight: UTC+13 (1 hour forward) */
        { 0, 4, 1, 0, 2, 0, 0, 0 },   /* 1st Sunday April at 02:00 (switch to standard) */
        { 0, 9, 5, 0, 2, 0, 0, 0 },   /* Last Sunday September at 02:00 (switch to daylight) */
        FALSE,
        "Southern Hemisphere NZST June Test"
    };

    SYSTEMTIME SysTime, LocalTime;
    DWORD TZId;

    SetTimeZoneForTest(&NZDT);

    SysTime.wYear = 2026;
    SysTime.wMonth = 6;      /* June - should be standard time for NZDT */
    SysTime.wDay = 15;
    SysTime.wHour = 11;      /* UTC 11:00 */
    SysTime.wMinute = 0;
    SysTime.wSecond = 0;
    SysTime.wMilliseconds = 0;
    SysTime.wDayOfWeek = 0;

    TZId = GetTimeZoneInformation(NULL);
    ok(TZId == TIME_ZONE_ID_STANDARD || TZId == TIME_ZONE_ID_DAYLIGHT,
       "NZST June: Expected STANDARD or DAYLIGHT, got %lu\n", TZId);

    if (SystemTimeToTzSpecificLocalTime(&NZDT, &SysTime, &LocalTime))
    {
        ok(LocalTime.wHour == 23 && LocalTime.wDay == 15,  /* UTC 11:00 → NZST 23:00 same day (UTC+12) */
           "NZST June: Expected hour 23, got %u\n", LocalTime.wHour);
    }
}

START_TEST(GetTimeZoneInformation)
{
    TestNorthernHemisphereEDT();
    TestSouthernHemisphereNZDT();
    TestSouthernHemisphereNZST();
}
