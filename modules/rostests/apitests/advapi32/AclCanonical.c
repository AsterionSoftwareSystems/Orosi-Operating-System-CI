/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests the shared ACL order and length checks in reactos/aclcanonical.h
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <sddl.h>
#include <reactos/aclcanonical.h>

static PACL
DaclOf(PCWSTR Sddl, PSECURITY_DESCRIPTOR *Descriptor)
{
    BOOL Present, Defaulted;
    PACL Dacl = NULL;

    *Descriptor = NULL;
    ok(ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, Descriptor, NULL),
       "%s: parse failed with %lu\n", wine_dbgstr_w(Sddl), GetLastError());
    if (*Descriptor)
        GetSecurityDescriptorDacl(*Descriptor, &Present, &Dacl, &Defaulted);
    return Dacl;
}

static void
TestOrder(PCWSTR Sddl, BOOLEAN Expected, ULONG ExpectedBad)
{
    PSECURITY_DESCRIPTOR Descriptor;
    PACL Dacl = DaclOf(Sddl, &Descriptor);
    ULONG Bad = MAXULONG;

    if (Dacl)
    {
        ok(AclLengthIsConsistent(Dacl), "%s: length not consistent\n", wine_dbgstr_w(Sddl));
        ok(AclIsCanonical(Dacl, &Bad) == Expected, "%s: canonical is not %d\n", wine_dbgstr_w(Sddl), Expected);
        if (!Expected)
            ok(Bad == ExpectedBad, "%s: first bad ACE %lu, expected %lu\n", wine_dbgstr_w(Sddl), Bad, ExpectedBad);
    }
    LocalFree(Descriptor);
}

static void
TestLength(void)
{
    PSECURITY_DESCRIPTOR Descriptor;
    PACL Dacl = DaclOf(L"D:(A;;FA;;;WD)(A;;FR;;;BU)", &Descriptor);
    BYTE Copy[256];
    PACL Broken = (PACL)Copy;

    if (!Dacl || Dacl->AclSize > sizeof(Copy))
    {
        LocalFree(Descriptor);
        return;
    }
    memcpy(Copy, Dacl, Dacl->AclSize);
    ok(AclLengthIsConsistent(Broken), "intact copy rejected\n");

    Broken->AceCount++;
    ok(!AclLengthIsConsistent(Broken), "an extra AceCount was accepted\n");
    Broken->AceCount--;

    Broken->AclSize -= 4;
    ok(!AclLengthIsConsistent(Broken), "a short AclSize was accepted\n");
    Broken->AclSize += 4;

    ((PACE_HEADER)(Copy + sizeof(ACL)))->AceSize = 2;
    ok(!AclLengthIsConsistent(Broken), "an ACE smaller than its header was accepted\n");

    Broken->AclSize = sizeof(ACL) - 1;
    ok(!AclLengthIsConsistent(Broken), "an AclSize below the header was accepted\n");
    LocalFree(Descriptor);
}

START_TEST(AclCanonical)
{
    TestOrder(L"D:", TRUE, 0);
    TestOrder(L"D:(D;;FA;;;BG)(A;;FA;;;WD)(A;ID;FA;;;BA)", TRUE, 0);
    /* Inherited ACEs keep their ancestors' order, so an inherited deny after an inherited grant is fine */
    TestOrder(L"D:(A;ID;FR;;;WD)(D;ID;FW;;;BG)", TRUE, 0);
    TestOrder(L"D:(A;;FA;;;WD)(D;;FA;;;BG)", FALSE, 1);
    TestOrder(L"D:(A;ID;FA;;;WD)(A;;FA;;;BU)", FALSE, 1);
    TestOrder(L"D:(D;;FA;;;BG)(A;ID;FA;;;WD)(D;;FA;;;BU)", FALSE, 2);
    TestLength();
}
