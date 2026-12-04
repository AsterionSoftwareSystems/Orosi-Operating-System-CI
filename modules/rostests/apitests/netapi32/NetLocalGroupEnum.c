/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     NetLocalGroupEnum returns every alias, pages by preferred length, and honours resume handles
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <lmcons.h>
#include <lmaccess.h>
#include <lmapibuf.h>
#include <lmerr.h>

/* Every local account has at least Administrators and Users */
#define MIN_ALIASES 2

/* With MAX_PREFERRED_LENGTH and no resume handle, every alias comes back in one call */
static VOID
TestAllAliasesAtOnce(DWORD *AliasCount)
{
    DWORD Read = 0, Total = 0, Index;
    LOCALGROUP_INFO_1 *Aliases = NULL;
    LOCALGROUP_INFO_0 *Names = NULL;
    NET_API_STATUS Status;

    *AliasCount = 0;

    Status = NetLocalGroupEnum(NULL, 1, (LPBYTE *)&Aliases, MAX_PREFERRED_LENGTH, &Read, &Total, NULL);
    ok(Status == NERR_Success, "NetLocalGroupEnum(1) returned %lu, expected success, not ERROR_MORE_DATA\n", Status);
    ok(Read >= MIN_ALIASES, "NetLocalGroupEnum(1) read %lu aliases, expected at least %u\n", Read, MIN_ALIASES);
    ok(Read == Total, "NetLocalGroupEnum(1) read %lu of %lu aliases\n", Read, Total);
    for (Index = 0; Aliases != NULL && Index < Read; Index++)
    {
        ok(Aliases[Index].lgrpi1_name != NULL && Aliases[Index].lgrpi1_name[0],
           "Alias %lu has no name\n", Index);
        ok(Aliases[Index].lgrpi1_comment != NULL, "Alias %lu has a NULL comment\n", Index);
    }
    if (Aliases != NULL)
        NetApiBufferFree(Aliases);
    *AliasCount = Read;

    /* Level 0 gives the same count */
    Read = Total = 0;
    Status = NetLocalGroupEnum(NULL, 0, (LPBYTE *)&Names, MAX_PREFERRED_LENGTH, &Read, &Total, NULL);
    ok(Status == NERR_Success, "NetLocalGroupEnum(0) returned %lu\n", Status);
    ok(Read == *AliasCount, "NetLocalGroupEnum(0) read %lu aliases, level 1 read %lu\n", Read, *AliasCount);
    for (Index = 0; Names != NULL && Index < Read; Index++)
        ok(Names[Index].lgrpi0_name != NULL && Names[Index].lgrpi0_name[0], "Alias %lu has no name\n", Index);
    if (Names != NULL)
        NetApiBufferFree(Names);
}

/* A tiny preferred length pages one alias per call; the resume handle walks all of them */
static VOID
TestPagedWithResumeHandle(DWORD AliasCount)
{
    DWORD Read, Total, Collected = 0, Calls = 0;
    DWORD_PTR Resume = 0;
    LOCALGROUP_INFO_0 *Names;
    NET_API_STATUS Status;

    do
    {
        Names = NULL;
        Read = Total = 0;
        Status = NetLocalGroupEnum(NULL, 0, (LPBYTE *)&Names, 1, &Read, &Total, &Resume);
        ok(Status == NERR_Success || Status == ERROR_MORE_DATA,
           "NetLocalGroupEnum(paged) returned %lu\n", Status);
        ok(Read == 1 || (Status == NERR_Success && Read <= 1),
           "NetLocalGroupEnum(paged) read %lu entries with a 1-byte preferred length\n", Read);
        if (Status == ERROR_MORE_DATA)
            ok(Resume != 0, "ERROR_MORE_DATA without a resume handle\n");
        if (Names != NULL)
            NetApiBufferFree(Names);
        Collected += Read;
        Calls++;
    } while (Status == ERROR_MORE_DATA && Calls < 1000);

    ok(Status == NERR_Success, "paged enumeration ended with %lu\n", Status);
    ok(Resume == 0, "resume handle is %Iu after the last page, expected 0\n", (size_t)Resume);
    ok(Collected == AliasCount, "paged enumeration collected %lu aliases, one call gave %lu\n", Collected, AliasCount);
}

/* A resume handle no enumeration of this process gave out yields nothing and no crash */
static VOID
TestStaleResumeHandle(VOID)
{
    DWORD Read = 0xDEADBEEF, Total = 0xDEADBEEF;
    DWORD_PTR Resume = 0x7FFF0001;
    LPBYTE Buffer = NULL;
    NET_API_STATUS Status;

    Status = NetLocalGroupEnum(NULL, 0, &Buffer, MAX_PREFERRED_LENGTH, &Read, &Total, &Resume);
    ok(Status == ERROR_INVALID_PARAMETER, "NetLocalGroupEnum with a stale resume handle returned %lu\n", Status);
    ok(Read == 0, "stale resume handle read %lu\n", Read);
    ok(Buffer == NULL, "stale resume handle returned a buffer\n");
    if (Buffer != NULL)
        NetApiBufferFree(Buffer);
}

START_TEST(NetLocalGroupEnum)
{
    DWORD AliasCount = 0;
    DWORD Read = 0xDEADBEEF, Total = 0xDEADBEEF;
    LPBYTE Buffer = NULL;
    NET_API_STATUS Status;

    /* Invalid level fails cleanly */
    Status = NetLocalGroupEnum(NULL, 2, &Buffer, MAX_PREFERRED_LENGTH, &Read, &Total, NULL);
    ok(Status == ERROR_INVALID_LEVEL, "NetLocalGroupEnum(2) returned %lu\n", Status);
    ok(Read == 0 && Buffer == NULL, "NetLocalGroupEnum(2) read %lu, buffer %p\n", Read, Buffer);
    if (Buffer != NULL)
        NetApiBufferFree(Buffer);

    TestAllAliasesAtOnce(&AliasCount);
    if (AliasCount != 0)
        TestPagedWithResumeHandle(AliasCount);
    TestStaleResumeHandle();
}
