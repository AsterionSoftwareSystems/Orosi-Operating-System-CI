/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     DwmGetColorizationColor result for the stored colour and balance
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Expected values are results measured on Windows 11 26100 with the stored
 * colour and afterglow given in each row. The alpha is exact; the colour
 * channels are a fit and are checked within a tolerance. Not asserted
 * because it was not measured: a single missing value, and balances above
 * 100 other than 103 and 120.
 */

#include <apitest.h>
#include <dwmapi.h>

#define DWM_KEY L"Software\\Microsoft\\Windows\\DWM"
#define CHANNEL_TOLERANCE 8

/* Afterglow 0 means the same value as the stored colour */
static const struct
{
    DWORD Stored;
    DWORD Balance;
    DWORD Afterglow;
    DWORD Expected;
} Rows[] =
{
    { 0xC4000000, 89, 0, 0xE3000000 }, { 0xC40000FF, 89, 0, 0xE30000E5 }, { 0xC400FF00, 89, 0, 0xE300F300 },
    { 0xC4FF0000, 89, 0, 0xE3E80000 }, { 0xC4FFFF00, 89, 0, 0xE3F8F800 }, { 0xC4FFFFFF, 89, 0, 0xE3FAFAFA },
    { 0xC4808080, 89, 0, 0xE3787878 }, { 0xC4E81123, 89, 0, 0xE3D41020 }, { 0xC40078D4, 89, 0, 0xE3006FC4 },
    { 0x400078D4, 20, 0, 0x3300192C }, { 0x800078D4, 53, 0, 0x87004275 }, { 0xC00078D4, 87, 0, 0xDE006DC0 },
    { 0x200078D4, 3, 0, 0x08000407 }, { 0x600078D4, 36, 0, 0x5C002D4F }, { 0xA00078D4, 70, 0, 0xB300579A },
    { 0xE00078D4, 103, 0xC40078D4, 0x2B00223C }, { 0x0078D4, 120, 0, 0x2B00223C },
    { 0xC4FF0000, 103, 0xC40078D4, 0x2B450101 }, { 0xC4808080, 103, 0xC40078D4, 0x2B232425 },
    { 0xE0FF0000, 103, 0xC40078D4, 0x2B450101 },
};

static const PCWSTR Names[] =
{
    L"ColorizationColor", L"ColorizationColorBalance", L"ColorizationAfterglow", L"ColorizationAfterglowBalance"
};
#define VALUE_COUNT ARRAYSIZE(Names)

static void
SetDword(HKEY Key, PCWSTR Name, DWORD Value)
{
    RegSetValueExW(Key, Name, 0, REG_DWORD, (const BYTE *)&Value, sizeof(Value));
}

START_TEST(DwmColorizationColor)
{
    HKEY Key;
    BOOL Had[VALUE_COUNT];
    DWORD Old[VALUE_COUNT], Size, Color;
    BOOL Opaque;
    HRESULT hr;
    UINT i, Shift;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, DWM_KEY, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &Key, NULL) != ERROR_SUCCESS)
    {
        skip("Cannot open the DWM key\n");
        return;
    }
    for (i = 0; i < VALUE_COUNT; i++)
    {
        Size = sizeof(Old[i]);
        Had[i] = RegQueryValueExW(Key, Names[i], NULL, NULL, (BYTE *)&Old[i], &Size) == ERROR_SUCCESS;
    }

    /* Windows answers E_INVALIDARG and writes neither output */
    Color = 0xA5A5A5A5;
    Opaque = (BOOL)0x5A5A5A5A;
    hr = DwmGetColorizationColor(NULL, &Opaque);
    ok(hr == E_INVALIDARG, "NULL colour: hr = %08lx\n", hr);
    ok(Opaque == (BOOL)0x5A5A5A5A, "NULL colour wrote the flag\n");
    hr = DwmGetColorizationColor(&Color, NULL);
    ok(hr == E_INVALIDARG, "NULL flag: hr = %08lx\n", hr);
    ok(Color == 0xA5A5A5A5, "NULL flag wrote the colour\n");
    hr = DwmGetColorizationColor(NULL, NULL);
    ok(hr == E_INVALIDARG, "both NULL: hr = %08lx\n", hr);

    for (i = 0; i < ARRAYSIZE(Rows); i++)
    {
        SetDword(Key, L"ColorizationColor", Rows[i].Stored);
        SetDword(Key, L"ColorizationColorBalance", Rows[i].Balance);
        SetDword(Key, L"ColorizationAfterglow", Rows[i].Afterglow ? Rows[i].Afterglow : Rows[i].Stored);
        SetDword(Key, L"ColorizationAfterglowBalance", 10);
        Color = 0;
        Opaque = FALSE;
        hr = DwmGetColorizationColor(&Color, &Opaque);
        ok(hr == S_OK, "row %u: hr = %08lx\n", i, hr);
        ok(Opaque == TRUE, "row %u: opaque = %d\n", i, Opaque);
        ok((Color >> 24) == (Rows[i].Expected >> 24), "row %u: alpha %02lx, expected %02lx\n",
           i, Color >> 24, Rows[i].Expected >> 24);
        for (Shift = 0; Shift <= 16; Shift += 8)
        {
            int Got = (Color >> Shift) & 0xFF, Want = (Rows[i].Expected >> Shift) & 0xFF;

            ok(abs(Got - Want) <= CHANNEL_TOLERANCE, "row %u: channel at %u is %02x, expected %02x\n", i, Shift, Got, Want);
        }
    }

    /* Both values deleted: Windows answers file-not-found and writes neither output */
    RegDeleteValueW(Key, L"ColorizationColor");
    RegDeleteValueW(Key, L"ColorizationColorBalance");
    Color = 0xA5A5A5A5;
    Opaque = (BOOL)0x5A5A5A5A;
    hr = DwmGetColorizationColor(&Color, &Opaque);
    ok(hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), "values missing: hr = %08lx\n", hr);
    ok(Color == 0xA5A5A5A5 && Opaque == (BOOL)0x5A5A5A5A, "values missing: outputs written\n");

    for (i = 0; i < VALUE_COUNT; i++)
    {
        if (Had[i])
            SetDword(Key, Names[i], Old[i]);
        else
            RegDeleteValueW(Key, Names[i]);
    }
    RegCloseKey(Key);
}
