/*
 * PROJECT:     Orosi netapi32.dll API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     NetShareEnum, NetShareGetInfo, NetShareAdd, NetShareSetInfo and NetShareDel
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <lm.h>
#include <sddl.h>

#define TEST_SHARE L"OrosiShareTest$"

static BOOL IsAdmin(VOID)
{
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    PSID admins;
    BOOL member = FALSE;

    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins))
    {
        if (!CheckTokenMembership(NULL, admins, &member)) member = FALSE;
        FreeSid(admins);
    }
    return member;
}

/* Finds a share by name in a level 1 enumeration */
static BOOL FindShare1(LPCWSTR server, LPCWSTR name, DWORD *type)
{
    SHARE_INFO_1 *info = NULL;
    DWORD read = 0, total = 0, i;
    NET_API_STATUS status;
    BOOL found = FALSE;

    status = NetShareEnum((LPWSTR)server, 1, (LPBYTE *)&info, MAX_PREFERRED_LENGTH, &read, &total, NULL);
    ok(status == NERR_Success, "NetShareEnum(%S, 1) returned %lu\n", server ? server : L"NULL", status);
    if (status != NERR_Success) return FALSE;
    ok(read == total && read > 0, "read %lu total %lu\n", read, total);
    for (i = 0; i < read; i++)
    {
        if (!_wcsicmp(info[i].shi1_netname, name))
        {
            found = TRUE;
            if (type) *type = info[i].shi1_type;
        }
    }
    NetApiBufferFree(info);
    return found;
}

static VOID TestEnumLevels(LPCWSTR server)
{
    static const DWORD levels[] = { 0, 1, 2, 502 };
    BOOL admin = IsAdmin();
    DWORD type = 0, i;

    ok(FindShare1(server, L"IPC$", &type), "IPC$ not listed\n");
    ok(type == (STYPE_IPC | STYPE_SPECIAL), "IPC$ type %#lx\n", type);

    for (i = 0; i < ARRAYSIZE(levels); i++)
    {
        LPBYTE buffer = NULL;
        DWORD read = 0, total = 0;
        NET_API_STATUS status;

        status = NetShareEnum((LPWSTR)server, levels[i], &buffer, MAX_PREFERRED_LENGTH, &read, &total, NULL);
        if (levels[i] >= 2 && !admin)
        {
            ok(status == ERROR_ACCESS_DENIED, "level %lu as a standard user: %lu\n", levels[i], status);
        }
        else
        {
            ok(status == NERR_Success, "level %lu: %lu\n", levels[i], status);
            ok(read == total && read > 0, "level %lu: read %lu total %lu\n", levels[i], read, total);
            if (levels[i] == 2 && buffer)
                ok(((SHARE_INFO_2 *)buffer)->shi2_netname != NULL, "level 2: no name\n");
        }
        if (buffer) NetApiBufferFree(buffer);
    }

    /* an invalid level fails before any data is returned */
    {
        LPBYTE buffer = (LPBYTE)(INT_PTR)0xdeadbeef;
        DWORD read = 1, total = 1;
        NET_API_STATUS status = NetShareEnum((LPWSTR)server, 3, &buffer, MAX_PREFERRED_LENGTH, &read, &total, NULL);
        ok(status == ERROR_INVALID_LEVEL, "level 3: %lu\n", status);
    }
}

static VOID TestResume(VOID)
{
    SHARE_INFO_0 *info;
    DWORD read, total, resume = 0, seen = 0, full = 0, rounds = 0;
    NET_API_STATUS status;

    status = NetShareEnum(NULL, 0, (LPBYTE *)&info, MAX_PREFERRED_LENGTH, &read, &full, NULL);
    ok(status == NERR_Success, "full enumeration: %lu\n", status);
    if (status == NERR_Success) NetApiBufferFree(info);

    /* a tiny preferred length returns one entry per call and a resume handle */
    do
    {
        info = NULL;
        status = NetShareEnum(NULL, 0, (LPBYTE *)&info, 1, &read, &total, &resume);
        ok(status == NERR_Success || status == ERROR_MORE_DATA, "resume round %lu: %lu\n", rounds, status);
        if (info)
        {
            seen += read;
            NetApiBufferFree(info);
        }
    } while (status == ERROR_MORE_DATA && ++rounds < 64);
    ok(seen == full, "resumed enumeration saw %lu of %lu\n", seen, full);
}

static VOID TestGetInfo(VOID)
{
    SHARE_INFO_1 *info1 = NULL;
    NET_API_STATUS status;

    status = NetShareGetInfo(NULL, L"IPC$", 1, (LPBYTE *)&info1);
    ok(status == NERR_Success, "GetInfo(IPC$, 1): %lu\n", status);
    if (info1)
    {
        ok(info1->shi1_type == (STYPE_IPC | STYPE_SPECIAL), "IPC$ type %#lx\n", info1->shi1_type);
        NetApiBufferFree(info1);
    }
    status = NetShareGetInfo(NULL, L"OrosiNoSuchShare", 1, (LPBYTE *)&info1);
    ok(status == NERR_NetNameNotFound, "GetInfo(missing): %lu\n", status);
}

/* GetInfo 502 hands back the descriptor Add(502) stored: valid, self-relative, Everyone FA (shell32's Effective Access share entry reads this) */
static VOID TestGetInfo502Sd(LPCWSTR name)
{
    SHARE_INFO_502 *info = NULL;
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision;
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = NULL;
    ACCESS_ALLOWED_ACE *ace = NULL;
    PSID everyone = NULL;
    SID_IDENTIFIER_AUTHORITY world = { SECURITY_WORLD_SID_AUTHORITY };
    NET_API_STATUS status;

    status = NetShareGetInfo(NULL, (LPWSTR)name, 502, (LPBYTE *)&info);
    ok(status == NERR_Success, "GetInfo(502): %lu\n", status);
    if (status != NERR_Success || !info)
        return;
    ok(info->shi502_security_descriptor != NULL, "GetInfo(502) returned no security descriptor\n");
    if (info->shi502_security_descriptor)
    {
        ok(IsValidSecurityDescriptor(info->shi502_security_descriptor), "GetInfo(502) descriptor is not valid\n");
        ok(GetSecurityDescriptorControl(info->shi502_security_descriptor, &control, &revision), "control: %lu\n", GetLastError());
        ok(control & SE_SELF_RELATIVE, "GetInfo(502) descriptor is not self-relative (control 0x%x)\n", control);
        ok(GetSecurityDescriptorLength(info->shi502_security_descriptor) >= sizeof(SECURITY_DESCRIPTOR_RELATIVE),
           "GetInfo(502) descriptor length %lu\n", GetSecurityDescriptorLength(info->shi502_security_descriptor));
        ok(GetSecurityDescriptorDacl(info->shi502_security_descriptor, &present, &dacl, &defaulted) && present && dacl,
           "GetInfo(502) descriptor has no DACL\n");
        if (present && dacl && AllocateAndInitializeSid(&world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &everyone))
        {
            ok(dacl->AceCount == 1, "AceCount %u\n", dacl->AceCount);
            if (dacl->AceCount >= 1 && GetAce(dacl, 0, (PVOID *)&ace))
            {
                ok(ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE, "ACE type %u\n", ace->Header.AceType);
                ok(ace->Mask == FILE_ALL_ACCESS, "ACE mask 0x%lx\n", ace->Mask);
                ok(EqualSid((PSID)&ace->SidStart, everyone), "ACE SID is not Everyone\n");
            }
            FreeSid(everyone);
        }
    }
    NetApiBufferFree(info);
}

/* netapi32 fills in the descriptor length itself (the reserved member must be zero, as on Windows), so the
 * size a caller puts there never reaches srvsvc; the server's own size check is for direct RPC clients. */
static VOID TestSecurityDescriptors(LPWSTR path)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    SECURITY_DESCRIPTOR absolute, invalid;
    ACL acl;
    SHARE_INFO_1501 info1501;
    SHARE_INFO_502 add502 = {0};
    ULONG len = 0;
    DWORD parm_err = 0;
    NET_API_STATUS status;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAG:BAD:(A;;FA;;;WD)", SDDL_REVISION_1, &sd, &len))
    {
        skip("no security descriptor: %lu\n", GetLastError());
        return;
    }

    info1501.shi1501_reserved = 0;
    info1501.shi1501_security_descriptor = sd;
    status = NetShareSetInfo(NULL, TEST_SHARE, 1501, (LPBYTE)&info1501, &parm_err);
    ok(status == NERR_Success, "SetInfo(1501): %lu\n", status);

    /* the caller's size is ignored, short or long, as on Windows 11 */
    info1501.shi1501_reserved = len / 2;
    status = NetShareSetInfo(NULL, TEST_SHARE, 1501, (LPBYTE)&info1501, &parm_err);
    ok(status == NERR_Success, "SetInfo(1501) with a caller size: %lu\n", status);
    info1501.shi1501_reserved = 8;
    status = NetShareSetInfo(NULL, TEST_SHARE, 1501, (LPBYTE)&info1501, &parm_err);
    ok(status == NERR_Success, "SetInfo(1501) with a size below the header: %lu\n", status);
    info1501.shi1501_reserved = len * 4;
    status = NetShareSetInfo(NULL, TEST_SHARE, 1501, (LPBYTE)&info1501, &parm_err);
    ok(status == NERR_Success, "SetInfo(1501) with a size past the descriptor: %lu\n", status);

    /* an absolute descriptor is converted to the self-relative form */
    ok(InitializeAcl(&acl, sizeof(acl), ACL_REVISION), "InitializeAcl: %lu\n", GetLastError());
    ok(InitializeSecurityDescriptor(&absolute, SECURITY_DESCRIPTOR_REVISION), "InitializeSecurityDescriptor\n");
    ok(SetSecurityDescriptorDacl(&absolute, TRUE, &acl, FALSE), "SetSecurityDescriptorDacl: %lu\n", GetLastError());
    info1501.shi1501_reserved = 0;
    info1501.shi1501_security_descriptor = &absolute;
    status = NetShareSetInfo(NULL, TEST_SHARE, 1501, (LPBYTE)&info1501, &parm_err);
    ok(status == NERR_Success, "SetInfo(1501) with an absolute descriptor: %lu\n", status);

    /* a descriptor that is not valid never leaves the client; Windows 11 reports a bad parameter, SHARE_SD_PARMNUM */
    memset(&invalid, 0, sizeof(invalid));
    info1501.shi1501_security_descriptor = &invalid;
    parm_err = 0;
    status = NetShareSetInfo(NULL, TEST_SHARE, 1501, (LPBYTE)&info1501, &parm_err);
    ok(status == ERROR_INVALID_PARAMETER, "SetInfo(1501) with an invalid descriptor: %lu\n", status);
    ok(parm_err == 501, "SetInfo(1501) with an invalid descriptor, parm_err %lu\n", parm_err);

    add502.shi502_netname = TEST_SHARE L"2";
    add502.shi502_type = STYPE_DISKTREE;
    add502.shi502_remark = L"";
    add502.shi502_max_uses = (DWORD)-1;
    add502.shi502_path = path;
    add502.shi502_reserved = len / 2;
    add502.shi502_security_descriptor = sd;
    status = NetShareAdd(NULL, 502, (LPBYTE)&add502, &parm_err);
    ok(status == NERR_Success, "Add(502) with a caller size: %lu\n", status);
    if (status == NERR_Success) NetShareDel(NULL, TEST_SHARE L"2", 0);

    add502.shi502_reserved = 0;
    status = NetShareAdd(NULL, 502, (LPBYTE)&add502, &parm_err);
    ok(status == NERR_Success, "Add(502): %lu\n", status);
    if (status == NERR_Success)
    {
        TestGetInfo502Sd(TEST_SHARE L"2");
        NetShareDel(NULL, TEST_SHARE L"2", 0);
    }

    LocalFree(sd);
}

static VOID TestAddSetDel(VOID)
{
    WCHAR path[MAX_PATH], bad[MAX_PATH];
    SHARE_INFO_2 add = {0}, *info2 = NULL;
    SHARE_INFO_1004 remark;
    DWORD parm_err, type = 0;
    NET_API_STATUS status;

    if (!IsAdmin())
    {
        skip("Adding shares needs an administrator\n");
        return;
    }
    GetTempPathW(ARRAYSIZE(path), path);
    path[wcslen(path) - 1] = 0; /* no trailing backslash */
    NetShareDel(NULL, TEST_SHARE, 0);

    add.shi2_netname = TEST_SHARE;
    add.shi2_type = STYPE_DISKTREE;
    add.shi2_remark = L"Orosi share test";
    add.shi2_max_uses = (DWORD)-1;
    add.shi2_path = path;
    parm_err = 0;
    status = NetShareAdd(NULL, 2, (LPBYTE)&add, &parm_err);
    ok(status == NERR_Success, "NetShareAdd: %lu (parm %lu)\n", status, parm_err);
    if (status != NERR_Success) return;

    ok(FindShare1(NULL, TEST_SHARE, &type), "added share not listed\n");
    ok(type == STYPE_DISKTREE, "added share type %#lx\n", type);

    status = NetShareAdd(NULL, 2, (LPBYTE)&add, &parm_err);
    ok(status == NERR_DuplicateShare, "duplicate NetShareAdd: %lu\n", status);

    status = NetShareGetInfo(NULL, TEST_SHARE, 2, (LPBYTE *)&info2);
    ok(status == NERR_Success, "GetInfo(2): %lu\n", status);
    if (info2)
    {
        ok(!_wcsicmp(info2->shi2_path, path), "path %S, expected %S\n", info2->shi2_path, path);
        ok(!wcscmp(info2->shi2_remark, L"Orosi share test"), "remark %S\n", info2->shi2_remark);
        NetApiBufferFree(info2);
        info2 = NULL;
    }

    /* the header declares this member LPTSTR; netapi32 is Unicode either way */
    remark.shi1004_remark = (void *)L"changed remark";
    status = NetShareSetInfo(NULL, TEST_SHARE, 1004, (LPBYTE)&remark, &parm_err);
    ok(status == NERR_Success, "SetInfo(1004): %lu\n", status);
    status = NetShareGetInfo(NULL, TEST_SHARE, 2, (LPBYTE *)&info2);
    if (status == NERR_Success && info2)
    {
        ok(!wcscmp(info2->shi2_remark, L"changed remark"), "remark after SetInfo %S\n", info2->shi2_remark);
        NetApiBufferFree(info2);
    }

    TestSecurityDescriptors(path);

    status = NetShareDel(NULL, TEST_SHARE, 0);
    ok(status == NERR_Success, "NetShareDel: %lu\n", status);
    ok(!FindShare1(NULL, TEST_SHARE, NULL), "deleted share still listed\n");
    status = NetShareDel(NULL, TEST_SHARE, 0);
    ok(status == NERR_NetNameNotFound, "second NetShareDel: %lu\n", status);

    /* a path that is not a directory is refused and named in parm_err */
    wcscpy(bad, path);
    wcscat(bad, L"\\OrosiNoSuchDir");
    add.shi2_path = bad;
    parm_err = 0;
    status = NetShareAdd(NULL, 2, (LPBYTE)&add, &parm_err);
    ok(status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND || status == NERR_UnknownDevDir,
       "missing path: %lu\n", status);
    ok(parm_err == SHARE_PATH_PARMNUM, "missing path parm_err %lu\n", parm_err);
    if (status == NERR_Success) NetShareDel(NULL, TEST_SHARE, 0);
}

START_TEST(NetShareEnum)
{
    WCHAR name[MAX_COMPUTERNAME_LENGTH + 3] = L"\\\\";
    DWORD len = MAX_COMPUTERNAME_LENGTH + 1;

    TestEnumLevels(NULL);
    if (GetComputerNameW(name + 2, &len)) TestEnumLevels(name);
    TestResume();
    TestGetInfo();
    TestAddSetDel();
}
