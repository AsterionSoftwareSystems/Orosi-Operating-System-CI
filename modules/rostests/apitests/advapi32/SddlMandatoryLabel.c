/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests SDDL output of mandatory label ACEs inside a SACL, and SID abbreviations
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <sddl.h>

static void
TestRoundTrip(PCWSTR Input, SECURITY_INFORMATION Information, PCWSTR Expected)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PWSTR Output = NULL;
    ULONG Length = 0;

    ok(ConvertStringSecurityDescriptorToSecurityDescriptorW(Input, SDDL_REVISION_1, &Descriptor, NULL),
       "%s: parse failed with %lu\n", wine_dbgstr_w(Input), GetLastError());
    if (!Descriptor)
        return;

    ok(ConvertSecurityDescriptorToStringSecurityDescriptorW(Descriptor, SDDL_REVISION_1, Information, &Output, &Length),
       "%s: print failed with %lu\n", wine_dbgstr_w(Input), GetLastError());
    if (Output)
    {
        ok(!wcscmp(Output, Expected), "%s: got %s, expected %s\n",
           wine_dbgstr_w(Input), wine_dbgstr_w(Output), wine_dbgstr_w(Expected));
        ok(Length == wcslen(Output) + 1, "%s: length %lu for %s\n", wine_dbgstr_w(Input), Length, wine_dbgstr_w(Output));
        LocalFree(Output);
    }
    LocalFree(Descriptor);
}

static void
TestAbbreviation(PCWSTR Abbreviation, PCWSTR Numeric)
{
    PSID Sid = NULL;
    PWSTR Text = NULL;
    WCHAR Sddl[64];
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PWSTR Output = NULL;

    ok(ConvertStringSidToSidW(Abbreviation, &Sid), "%s: not accepted (%lu)\n", wine_dbgstr_w(Abbreviation), GetLastError());
    if (Sid)
    {
        ok(ConvertSidToStringSidW(Sid, &Text), "%s: no string form\n", wine_dbgstr_w(Abbreviation));
        if (Text)
        {
            ok(!wcscmp(Text, Numeric), "%s: is %s, expected %s\n", wine_dbgstr_w(Abbreviation),
               wine_dbgstr_w(Text), wine_dbgstr_w(Numeric));
            LocalFree(Text);
        }
        LocalFree(Sid);
    }

    /* The SDDL writer uses the abbreviation for the same SID */
    _snwprintf(Sddl, ARRAYSIZE(Sddl) - 1, L"D:(A;;FA;;;%s)", Numeric);
    Sddl[ARRAYSIZE(Sddl) - 1] = UNICODE_NULL;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Descriptor, NULL))
    {
        WCHAR Expected[64];

        _snwprintf(Expected, ARRAYSIZE(Expected) - 1, L"D:(A;;FA;;;%s)", Abbreviation);
        Expected[ARRAYSIZE(Expected) - 1] = UNICODE_NULL;
        ok(ConvertSecurityDescriptorToStringSecurityDescriptorW(Descriptor, SDDL_REVISION_1, DACL_SECURITY_INFORMATION,
                                                                &Output, NULL),
           "%s: print failed\n", wine_dbgstr_w(Numeric));
        if (Output)
        {
            ok(!wcscmp(Output, Expected), "%s: printed %s\n", wine_dbgstr_w(Numeric), wine_dbgstr_w(Output));
            LocalFree(Output);
        }
        LocalFree(Descriptor);
    }
    else
    {
        ok(0, "%s: parse failed with %lu\n", wine_dbgstr_w(Sddl), GetLastError());
    }
}

static void
TestMask(PCWSTR Input, BOOL Accepted, ACCESS_MASK Mask)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    BOOL Present, Defaulted, Result;
    PACL Dacl = NULL;
    PACCESS_ALLOWED_ACE Ace;

    Result = ConvertStringSecurityDescriptorToSecurityDescriptorW(Input, SDDL_REVISION_1, &Descriptor, NULL);
    ok(Result == Accepted, "%s: result %d\n", wine_dbgstr_w(Input), Result);
    if (!Result)
    {
        ok(GetLastError() == ERROR_INVALID_ACL, "%s: error %lu\n", wine_dbgstr_w(Input), GetLastError());
        return;
    }

    ok(GetSecurityDescriptorDacl(Descriptor, &Present, &Dacl, &Defaulted) && Present && Dacl, "%s: no DACL\n", wine_dbgstr_w(Input));
    if (Dacl && GetAce(Dacl, 0, (PVOID *)&Ace))
        ok(Ace->Mask == Mask, "%s: mask 0x%lx, expected 0x%lx\n", wine_dbgstr_w(Input), Ace->Mask, Mask);
    LocalFree(Descriptor);
}

START_TEST(SddlMandatoryLabel)
{
    /* A mask can be a number, zero included */
    TestMask(L"D:(A;;0x1200a9;;;WD)", TRUE, 0x1200a9);
    TestMask(L"D:(A;;0x0;;;WD)", TRUE, 0);
    TestMask(L"D:(A;;0;;;WD)", TRUE, 0);
    TestMask(L"D:(A;;0x;;;WD)", FALSE, 0);

    /* A label ACE printed as part of the SACL keeps its type and policy */
    TestRoundTrip(L"S:(ML;OICI;NW;;;HI)", SACL_SECURITY_INFORMATION, L"S:(ML;OICI;NW;;;HI)");
    TestRoundTrip(L"S:(ML;;NWNRNX;;;LW)", SACL_SECURITY_INFORMATION, L"S:(ML;;NRNWNX;;;LW)");
    TestRoundTrip(L"S:(AU;SA;FA;;;WD)(ML;CIID;NW;;;ME)", SACL_SECURITY_INFORMATION,
                  L"S:(AU;SA;FA;;;WD)(ML;CIID;NW;;;ME)");
    TestRoundTrip(L"S:(AU;SA;FA;;;WD)(ML;CIID;NW;;;ME)", LABEL_SECURITY_INFORMATION, L"S:(ML;CIID;NW;;;ME)");
    TestRoundTrip(L"D:(A;;FA;;;BA)S:(ML;;NW;;;SI)", DACL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION,
                  L"D:(A;;FA;;;BA)S:(ML;;NW;;;SI)");

    TestAbbreviation(L"MP", L"S-1-16-8448");
    TestAbbreviation(L"LU", L"S-1-5-32-559");
    TestAbbreviation(L"MU", L"S-1-5-32-558");
    TestAbbreviation(L"IS", L"S-1-5-32-568");
    TestAbbreviation(L"CY", L"S-1-5-32-569");
    TestAbbreviation(L"ER", L"S-1-5-32-573");
    TestAbbreviation(L"CD", L"S-1-5-32-574");
    TestAbbreviation(L"RA", L"S-1-5-32-575");
    TestAbbreviation(L"ES", L"S-1-5-32-576");
    TestAbbreviation(L"HA", L"S-1-5-32-578");
    TestAbbreviation(L"AA", L"S-1-5-32-579");
    TestAbbreviation(L"RM", L"S-1-5-32-580");
    TestAbbreviation(L"WR", L"S-1-5-33");
    TestAbbreviation(L"AS", L"S-1-18-1");
    TestAbbreviation(L"SS", L"S-1-18-2");
    TestAbbreviation(L"UD", L"S-1-5-84-0-0-0-0-0");
}
