/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests that SetEntriesInAclW GRANT_ACCESS combines with the trustee's existing allowed rights
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <aclapi.h>
#include <sddl.h>

static PACL
Grant(PCWSTR OldSddl, PCWSTR Sid, ACCESS_MASK Mask, DWORD Inheritance, PSECURITY_DESCRIPTOR *Descriptor)
{
    EXPLICIT_ACCESS_W Entry = {0};
    BOOL Present, Defaulted;
    PACL Old = NULL, New = NULL;
    PSID TrusteeSid = NULL;
    DWORD Error;

    *Descriptor = NULL;
    ok(ConvertStringSecurityDescriptorToSecurityDescriptorW(OldSddl, SDDL_REVISION_1, Descriptor, NULL),
       "parse %s\n", wine_dbgstr_w(OldSddl));
    ok(ConvertStringSidToSidW(Sid, &TrusteeSid), "sid %s\n", wine_dbgstr_w(Sid));
    if (!*Descriptor || !TrusteeSid)
        return NULL;
    GetSecurityDescriptorDacl(*Descriptor, &Present, &Old, &Defaulted);
    Entry.grfAccessPermissions = Mask;
    Entry.grfAccessMode = GRANT_ACCESS;
    Entry.grfInheritance = Inheritance;
    Entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    Entry.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
    Entry.Trustee.ptstrName = TrusteeSid;
    Error = SetEntriesInAclW(1, &Entry, Old, &New);
    ok(Error == ERROR_SUCCESS, "SetEntriesInAclW: %lu\n", Error);
    LocalFree(TrusteeSid);
    return New;
}

static ULONG
CountFor(PACL Acl, PCWSTR Sid, ACCESS_MASK *FirstMask)
{
    PSID Wanted = NULL;
    ULONG Count = 0, i;

    *FirstMask = 0;
    if (!Acl || !ConvertStringSidToSidW(Sid, &Wanted))
        return 0;
    for (i = 0; i < Acl->AceCount; i++)
    {
        PACCESS_ALLOWED_ACE Ace;
        if (!GetAce(Acl, i, (PVOID *)&Ace) || Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE ||
            !EqualSid(&Ace->SidStart, Wanted))
            continue;
        if (!Count++)
            *FirstMask = Ace->Mask;
    }
    LocalFree(Wanted);
    return Count;
}

START_TEST(SetEntriesGrant)
{
    PSECURITY_DESCRIPTOR Descriptor;
    ACCESS_MASK Mask;
    PACL New;
    ULONG Count;

    /* Same trustee, same inheritance: one ACE with both sets of rights */
    New = Grant(L"D:(A;;0x1200a9;;;BU)(A;;FA;;;WD)", L"S-1-5-32-545", 0x100116, NO_INHERITANCE, &Descriptor);
    Count = CountFor(New, L"S-1-5-32-545", &Mask);
    ok(Count == 1 && Mask == (0x1200a9 | 0x100116), "merge: %lu ACEs, mask 0x%lx\n", Count, Mask);
    ok(New && New->AceCount == 2, "merge: %u ACEs in all\n", New ? New->AceCount : 0);
    LocalFree(New);
    LocalFree(Descriptor);

    /* A different inheritance is a different ACE */
    New = Grant(L"D:(A;;0x1200a9;;;BU)", L"S-1-5-32-545", 0x100116, SUB_CONTAINERS_AND_OBJECTS_INHERIT, &Descriptor);
    Count = CountFor(New, L"S-1-5-32-545", &Mask);
    ok(Count == 2, "inheritance differs: %lu ACEs\n", Count);
    LocalFree(New);
    LocalFree(Descriptor);

    /* An inherited ACE is not touched */
    New = Grant(L"D:(A;ID;0x1200a9;;;BU)", L"S-1-5-32-545", 0x100116, NO_INHERITANCE, &Descriptor);
    Count = CountFor(New, L"S-1-5-32-545", &Mask);
    ok(Count == 2, "inherited kept apart: %lu ACEs\n", Count);
    LocalFree(New);
    LocalFree(Descriptor);
}
