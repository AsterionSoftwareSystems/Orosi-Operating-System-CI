/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests ConvertToAutoInheritPrivateObjectSecurity
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <aclapi.h>
#include <sddl.h>

static GENERIC_MAPPING FileMapping =
{
    FILE_GENERIC_READ,
    FILE_GENERIC_WRITE,
    FILE_GENERIC_EXECUTE,
    (STANDARD_RIGHTS_ALL | FILE_ALL_ACCESS)
};

static CHAR DaclBuffer[256];
static CHAR ParentDaclBuffer[256];
static CHAR SidBuffer[128];
static SECURITY_DESCRIPTOR CurrentSd, ParentSd;

static PSID
BuildAdminSid(VOID)
{
    PSID Sid = (PSID)SidBuffer;
    SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;

    ok(InitializeSid(Sid, &NtAuthority, 2), "InitializeSid failed %lu\n", GetLastError());
    *GetSidSubAuthority(Sid, 0) = SECURITY_BUILTIN_DOMAIN_RID;
    *GetSidSubAuthority(Sid, 1) = DOMAIN_ALIAS_RID_ADMINS;
    return Sid;
}

static PACL
BuildOneAceDacl(PACL Acl, PSID Sid, ACCESS_MASK Mask, UCHAR Flags)
{
    ok(InitializeAcl(Acl, 256, ACL_REVISION), "InitializeAcl failed %lu\n", GetLastError());
    ok(AddAccessAllowedAce(Acl, ACL_REVISION, Mask, Sid), "AddAccessAllowedAce failed %lu\n", GetLastError());
    ((PACE_HEADER)((PUCHAR)Acl + sizeof(ACL)))->AceFlags = Flags;
    return Acl;
}

static PACL
BuildTwoAceDacl(PACL Acl, PSID FirstSid, ACCESS_MASK FirstMask, UCHAR FirstFlags,
                PSID SecondSid, ACCESS_MASK SecondMask, UCHAR SecondFlags)
{
    ok(InitializeAcl(Acl, 256, ACL_REVISION), "InitializeAcl failed %lu\n", GetLastError());
    ok(AddAccessAllowedAceEx(Acl, ACL_REVISION, FirstFlags, FirstMask, FirstSid),
       "AddAccessAllowedAceEx 1 failed %lu\n", GetLastError());
    ok(AddAccessAllowedAceEx(Acl, ACL_REVISION, SecondFlags, SecondMask, SecondSid),
       "AddAccessAllowedAceEx 2 failed %lu\n", GetLastError());
    return Acl;
}

static VOID
BuildSd(PSECURITY_DESCRIPTOR Sd, PACL Dacl, PSID Owner)
{
    ok(InitializeSecurityDescriptor(Sd, SECURITY_DESCRIPTOR_REVISION),
       "InitializeSecurityDescriptor failed %lu\n", GetLastError());
    ok(SetSecurityDescriptorOwner(Sd, Owner, FALSE), "SetSecurityDescriptorOwner failed\n");
    ok(SetSecurityDescriptorDacl(Sd, TRUE, Dacl, FALSE), "SetSecurityDescriptorDacl failed\n");
}

static PACCESS_ALLOWED_ACE
AceAt(PACL Acl, ULONG Index)
{
    PACCESS_ALLOWED_ACE Ace;

    ok(GetAce(Acl, Index, (PVOID *)&Ace), "GetAce %lu failed %lu\n", Index, GetLastError());
    return Ace;
}

/* Converts Child against Parent as a container and checks every ACE comes back inherited and unprotected */
static VOID
TestAllInherited(PCWSTR Name, PCWSTR ParentSddl, PCWSTR ChildSddl, WORD ExpectedCount)
{
    PSECURITY_DESCRIPTOR Parent = NULL, Child = NULL, NewSd = NULL;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    BOOL Present = FALSE, Defaulted = FALSE;
    DWORD Revision = 0;
    PACL Dacl = NULL;
    WORD Index;

    ok(ConvertStringSecurityDescriptorToSecurityDescriptorW(ParentSddl, SDDL_REVISION_1, &Parent, NULL),
       "%S parent SDDL failed %lu\n", Name, GetLastError());
    ok(ConvertStringSecurityDescriptorToSecurityDescriptorW(ChildSddl, SDDL_REVISION_1, &Child, NULL),
       "%S child SDDL failed %lu\n", Name, GetLastError());
    if (!Parent || !Child) goto Cleanup;
    if (!ConvertToAutoInheritPrivateObjectSecurity(Parent, Child, &NewSd, NULL, TRUE, &FileMapping))
    {
        ok(FALSE, "%S convert failed %lu\n", Name, GetLastError());
        goto Cleanup;
    }
    ok(GetSecurityDescriptorControl(NewSd, &Control, &Revision), "%S control failed\n", Name);
    ok((Control & (SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED)) == SE_DACL_AUTO_INHERITED,
       "%S control %x, expected auto-inherited and not protected\n", Name, Control);
    ok(GetSecurityDescriptorDacl(NewSd, &Present, &Dacl, &Defaulted), "%S DACL failed\n", Name);
    ok(Dacl && Dacl->AceCount == ExpectedCount, "%S count %u, expected %u\n",
       Name, Dacl ? Dacl->AceCount : 0, ExpectedCount);
    for (Index = 0; Dacl && Index < Dacl->AceCount; ++Index)
    {
        PACCESS_ALLOWED_ACE Ace = AceAt(Dacl, Index);
        ok(Ace->Header.AceFlags & INHERITED_ACE, "%S ACE %u flags %x, expected inherited\n",
           Name, Index, Ace->Header.AceFlags);
    }
Cleanup:
    if (NewSd) DestroyPrivateObjectSecurity(&NewSd);
    LocalFree(Parent);
    LocalFree(Child);
}

START_TEST(ConvertToAutoInherit)
{
    static SID_IDENTIFIER_AUTHORITY WorldAuthority = SECURITY_WORLD_SID_AUTHORITY;
    PSID UsersSid, AdminSid, OwnerSid;
    PACL Dacl, ParentDacl;
    PSECURITY_DESCRIPTOR NewSd;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    DWORD Revision = 0, Error;
    BOOL Present = FALSE, Defaulted = FALSE;
    BOOL okResult;

    UsersSid = RtlAllocateHeap(RtlGetProcessHeap(), 0, RtlLengthRequiredSid(1));
    ok(UsersSid != NULL, "RtlAllocateHeap failed\n");
    if (!UsersSid) return;
    ok(InitializeSid(UsersSid, &WorldAuthority, 1), "InitializeSid failed %lu\n", GetLastError());
    *GetSidSubAuthority(UsersSid, 0) = SECURITY_WORLD_RID;

    AdminSid = BuildAdminSid();
    OwnerSid = AdminSid;

    ParentDacl = BuildOneAceDacl((PACL)ParentDaclBuffer, UsersSid, FILE_GENERIC_READ,
                                 OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE);
    BuildSd(&ParentSd, ParentDacl, OwnerSid);

    /* T1: explicit ACE stays explicit first; the on-object inherited copy (already
     * mapped and flagged INHERITED, as stored) is classified inherited and follows. */
    Dacl = BuildTwoAceDacl((PACL)DaclBuffer,
                           AdminSid, (DELETE | WRITE_DAC), 0,
                           UsersSid, FILE_GENERIC_READ, INHERITED_ACE);
    BuildSd(&CurrentSd, Dacl, OwnerSid);

    NewSd = NULL;
    SetLastError(0xdeadbeef);
    okResult = ConvertToAutoInheritPrivateObjectSecurity(&ParentSd, &CurrentSd, &NewSd,
                                                         NULL, FALSE, &FileMapping);
    Error = GetLastError();
    ok(okResult, "T1 convert failed %lu\n", Error);
    if (okResult)
    {
        PACCESS_ALLOWED_ACE ExplicitAce, InheritedAce;

        ok(GetSecurityDescriptorDacl(NewSd, &Present, &Dacl, &Defaulted),
           "T1 GetSecurityDescriptorDacl failed\n");
        ok(Present && Dacl && Dacl->AceCount == 2, "T1 DACL %p count %u, expected 2\n",
           Dacl, Dacl ? Dacl->AceCount : 0);
        if (Dacl && Dacl->AceCount == 2)
        {
            ExplicitAce = AceAt(Dacl, 0);
            InheritedAce = AceAt(Dacl, 1);

            ok((ExplicitAce->Header.AceFlags & INHERITED_ACE) == 0, "T1 explicit flags %x\n",
               ExplicitAce->Header.AceFlags);
            ok(ExplicitAce->Mask == (DELETE | WRITE_DAC), "T1 explicit mask %lx\n", ExplicitAce->Mask);
            ok(RtlEqualSid((PSID)&ExplicitAce->SidStart, AdminSid), "T1 explicit SID is not the admin\n");
            ok((InheritedAce->Header.AceFlags & INHERITED_ACE) != 0,
               "T1 inherited flag missing %x\n", InheritedAce->Header.AceFlags);
            ok(InheritedAce->Mask == FILE_GENERIC_READ, "T1 inherited mask %lx\n", InheritedAce->Mask);
            ok(RtlEqualSid((PSID)&InheritedAce->SidStart, UsersSid), "T1 inherited SID is not Users\n");
        }
        ok(GetSecurityDescriptorControl(NewSd, &Control, &Revision),
           "T1 GetSecurityDescriptorControl failed\n");
        ok((Control & (SE_DACL_AUTO_INHERITED | SE_DACL_AUTO_INHERIT_REQ)) == SE_DACL_AUTO_INHERITED,
           "T1 control %x\n", Control);
        LocalFree(NewSd);
    }

    /* T2: an explicit generic ACE whose mapped rights equal what the parent
     * grants is classified as inherited from the parent; the auto-inherited
     * form carries no GENERIC_* bits. */
    Dacl = BuildOneAceDacl((PACL)DaclBuffer, UsersSid, GENERIC_READ, 0);
    BuildSd(&CurrentSd, Dacl, OwnerSid);
    NewSd = NULL;
    okResult = ConvertToAutoInheritPrivateObjectSecurity(&ParentSd, &CurrentSd, &NewSd,
                                                         NULL, FALSE, &FileMapping);
    ok(okResult, "T2 convert failed %lu\n", GetLastError());
    if (okResult)
    {
        ok(GetSecurityDescriptorDacl(NewSd, &Present, &Dacl, &Defaulted),
           "T2 GetSecurityDescriptorDacl failed\n");
        ok(Dacl && Dacl->AceCount == 1, "T2 DACL count %u, expected 1\n",
           Dacl ? Dacl->AceCount : 0);
        if (Dacl && Dacl->AceCount == 1)
        {
            PACCESS_ALLOWED_ACE Ace = AceAt(Dacl, 0);

            ok((Ace->Header.AceFlags & INHERITED_ACE) != 0, "T2 inherited flag missing %x\n",
               Ace->Header.AceFlags);
            ok(Ace->Mask == FILE_GENERIC_READ, "T2 mask %lx, expected mapped FILE_GENERIC_READ\n", Ace->Mask);
            ok((Ace->Mask & (GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | GENERIC_ALL)) == 0,
               "T2 generic bits left in mask %lx\n", Ace->Mask);
        }
        LocalFree(NewSd);
    }

    /* T3: an inheritable ACE the current descriptor does not carry is not
     * imported; the conversion classifies what the current descriptor has. */
    Dacl = BuildOneAceDacl((PACL)DaclBuffer, AdminSid, (DELETE | WRITE_DAC), 0);
    BuildSd(&CurrentSd, Dacl, OwnerSid);
    NewSd = NULL;
    okResult = ConvertToAutoInheritPrivateObjectSecurity(&ParentSd, &CurrentSd, &NewSd,
                                                         NULL, FALSE, &FileMapping);
    ok(okResult, "T3 convert failed %lu\n", GetLastError());
    if (okResult)
    {
        ok(GetSecurityDescriptorDacl(NewSd, &Present, &Dacl, &Defaulted),
           "T3 GetSecurityDescriptorDacl failed\n");
        ok(Dacl && Dacl->AceCount == 1, "T3 DACL count %u, expected 1 (no import)\n",
           Dacl ? Dacl->AceCount : 0);
        if (Dacl && Dacl->AceCount == 1)
        {
            PACCESS_ALLOWED_ACE Ace = AceAt(Dacl, 0);

            ok((Ace->Header.AceFlags & INHERITED_ACE) == 0, "T3 flags %x\n", Ace->Header.AceFlags);
            ok(Ace->Mask == (DELETE | WRITE_DAC), "T3 mask %lx\n", Ace->Mask);
        }
        LocalFree(NewSd);
    }

    /* T5: a container that holds exactly what a parent with generic inherit-only pairs
     * gives it; the inherit-only ACEs keep GA while the effective ones are mapped. */
    TestAllInherited(L"T5",
                     L"O:BAG:SYD:AI(A;;FA;;;BA)(A;OICIIO;GA;;;BA)(A;;0x1200a9;;;BU)(A;OICIIO;GXGR;;;BU)(A;OICIIO;GA;;;CO)",
                     L"O:BAG:SYD:(A;ID;FA;;;BA)(A;OICIIOID;GA;;;BA)(A;ID;0x1200a9;;;BU)(A;OICIIOID;GXGR;;;BU)(A;OICIIOID;GA;;;CO)",
                     5);

    /* T6: the same ACEs as non-inherited copies, as a child of a legacy parent stores
     * them; Windows classifies the copies as inherited. */
    TestAllInherited(L"T6",
                     L"O:BAG:SYD:(A;;FA;;;BA)(A;OICIIO;GA;;;BA)(A;;FA;;;SY)(A;OICIIO;GA;;;SY)",
                     L"O:BAG:SYD:(A;;FA;;;BA)(A;OICIIO;GA;;;BA)(A;;FA;;;SY)(A;OICIIO;GA;;;SY)",
                     4);

    /* T4: error contract */
    SetLastError(0xdeadbeef);
    okResult = ConvertToAutoInheritPrivateObjectSecurity(&ParentSd, NULL, &NewSd,
                                                         NULL, FALSE, &FileMapping);
    ok(!okResult && GetLastError() == ERROR_INVALID_PARAMETER,
       "T4 result %d error %lu\n", okResult, GetLastError());

    RtlFreeHeap(RtlGetProcessHeap(), 0, UsersSid);
}
