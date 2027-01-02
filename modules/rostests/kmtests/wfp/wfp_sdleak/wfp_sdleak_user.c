/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform: a closed session must not leave its objects'
 *              security descriptors behind in the engine
 * COPYRIGHT:   Copyright 2027 LeewayOpenSoftware
 */

/*
 * A dynamic session's objects are swept away when the session closes. The descriptors the engine
 * recorded for those objects have to go with them: one left behind is inherited by the next object
 * created with the same key, which is one caller's access control silently applied to another
 * caller's object.
 *
 * That inheritance is what matters, but it cannot be observed yet - the only thing separating one
 * caller's default descriptor from another's is the primary group, and two sessions of the same
 * user have the same one, so a leaked descriptor and a fresh one are byte for byte identical. A
 * test written that way would pass whether or not the engine leaks.
 *
 * What a leak does leave is pool. An abandoned descriptor is never freed unless an object with the
 * same key happens to be created later, so a session that adds N objects and closes strands N of
 * them for good. This measures exactly that: the engine's pool tag before and after many rounds of
 * add-and-close. It is a proxy for the inheritance, chosen because it is the part that is
 * falsifiable today, and it fails loudly against an engine that leaks.
 */

#include <kmt_test.h>
#include <winsock2.h>
#include <rpc.h>
#include <initguid.h>
#include <fwpmu.h>
#include <ndk/exfuncs.h>

/* The engine's own pool tag, 'pfWN', which reads as NWfp in a pool listing. */
#define WFP_POOL_TAG 'pfWN'

#define LEAK_ROUNDS      4
#define LEAK_PER_ROUND   256

/*
 * A stranded entry is a list link, a type, a key, two flags, a length and the descriptor itself,
 * so it cannot be smaller than about 48 bytes even before the descriptor. LEAK_ROUNDS rounds of
 * LEAK_PER_ROUND objects therefore strand at least 1024 * 48 bytes, near 48 KB, and in practice
 * several times that once each descriptor is counted. Anything under this bound cannot be the
 * leak; anything over it cannot be noise from the few objects the test itself holds briefly.
 */
#define LEAK_BOUND_BYTES 32768

DEFINE_GUID(SDLEAK_PROVIDER_BASE, 0x7c4d1ae2, 0x93b5, 0x4f08, 0xa2, 0x71, 0x5e, 0x3d, 0x88, 0x0c, 0x00, 0x00);

static
BOOLEAN
QueryWfpPoolBytes(
    _Out_ SIZE_T *Bytes)
{
    NTSTATUS Status;
    ULONG Length = 64 * 1024;
    PVOID Buffer = NULL;
    PSYSTEM_POOLTAG_INFORMATION Info;
    ULONG i;

    *Bytes = 0;

    for (;;)
    {
        Buffer = HeapAlloc(GetProcessHeap(), 0, Length);
        if (Buffer == NULL)
        {
            return FALSE;
        }
        Status = NtQuerySystemInformation(SystemPoolTagInformation, Buffer, Length, NULL);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
        {
            break;
        }
        HeapFree(GetProcessHeap(), 0, Buffer);
        Buffer = NULL;
        Length *= 2;
        if (Length > 8 * 1024 * 1024)
        {
            return FALSE;
        }
    }

    if (!NT_SUCCESS(Status))
    {
        HeapFree(GetProcessHeap(), 0, Buffer);
        return FALSE;
    }

    Info = (PSYSTEM_POOLTAG_INFORMATION)Buffer;
    for (i = 0; i < Info->Count; i++)
    {
        if (*(PULONG)Info->TagInfo[i].Tag == WFP_POOL_TAG)
        {
            *Bytes = Info->TagInfo[i].PagedUsed + Info->TagInfo[i].NonPagedUsed;
            HeapFree(GetProcessHeap(), 0, Buffer);
            return TRUE;
        }
    }

    HeapFree(GetProcessHeap(), 0, Buffer);
    /* The tag is absent until the engine allocates, which the caller arranges before measuring. */
    return FALSE;
}

static
BOOLEAN
AddAndCloseOneSession(
    _In_ ULONG Round,
    _Out_ DWORD *FailedAt)
{
    FWPM_SESSION0 Session;
    FWPM_PROVIDER0 Provider;
    HANDLE Engine = NULL;
    GUID Key;
    DWORD Error;
    ULONG i;

    *FailedAt = ERROR_SUCCESS;

    ZeroMemory(&Session, sizeof(Session));
    Session.flags = FWPM_SESSION_FLAG_DYNAMIC;

    Error = FwpmEngineOpen0(NULL, RPC_C_AUTHN_WINNT, NULL, &Session, &Engine);
    if (Error != ERROR_SUCCESS)
    {
        *FailedAt = Error;
        return FALSE;
    }

    for (i = 0; i < LEAK_PER_ROUND; i++)
    {
        Key = SDLEAK_PROVIDER_BASE;
        Key.Data4[6] = (UCHAR)(i & 0xff);
        Key.Data4[7] = (UCHAR)(Round & 0xff);

        ZeroMemory(&Provider, sizeof(Provider));
        Provider.providerKey = Key;
        Provider.displayData.name = L"WfpSdLeak";

        Error = FwpmProviderAdd0(Engine, &Provider, NULL);
        if (Error != ERROR_SUCCESS)
        {
            *FailedAt = Error;
            break;
        }
    }

    /* The close is the point of the test: it sweeps every provider added above. */
    FwpmEngineClose0(Engine);
    return (*FailedAt == ERROR_SUCCESS);
}

START_TEST(WfpSdLeak)
{
    SIZE_T Before = 0;
    SIZE_T After = 0;
    SIZE_T Grew;
    DWORD FailedAt = ERROR_SUCCESS;
    ULONG Round;
    WSADATA WsaData;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
    {
        skip(FALSE, "no winsock\n");
        return;
    }

    /*
     * One round first, so the engine has allocated under its tag and the tag exists to be read.
     * Its own descriptors are freed by the close, so this does not bias the baseline; what it
     * does is make a missing tag mean "pool tagging is unavailable" rather than "nothing yet".
     */
    if (!AddAndCloseOneSession(0, &FailedAt))
    {
        skip(FALSE, "the engine would not take a dynamic session and a provider (0x%lx)\n", FailedAt);
        WSACleanup();
        return;
    }

    if (!QueryWfpPoolBytes(&Before))
    {
        /*
         * Deliberately a skip and not a pass. Without pool accounting this test cannot tell a
         * leaking engine from a sound one, and a green result here would mean only that it could
         * not look.
         */
        skip(FALSE, "pool tag accounting is not available, so a leak cannot be measured\n");
        WSACleanup();
        return;
    }
    trace("WfpSdLeak: engine pool before %Iu bytes\n", Before);

    for (Round = 1; Round <= LEAK_ROUNDS; Round++)
    {
        if (!AddAndCloseOneSession(Round, &FailedAt))
        {
            skip(FALSE, "round %lu stopped at 0x%lx, too few objects to measure\n", Round, FailedAt);
            WSACleanup();
            return;
        }
    }

    ok(QueryWfpPoolBytes(&After), "the engine pool tag disappeared mid-test\n");
    trace("WfpSdLeak: engine pool after %Iu bytes (%lu rounds of %lu)\n",
          After, (ULONG)LEAK_ROUNDS, (ULONG)LEAK_PER_ROUND);

    Grew = (After > Before) ? (After - Before) : 0;
    ok(Grew < LEAK_BOUND_BYTES,
       "the engine kept %Iu bytes after %lu closed sessions; a closed session must not strand its "
       "objects' security descriptors (bound %lu)\n",
       Grew, (ULONG)LEAK_ROUNDS, (ULONG)LEAK_BOUND_BYTES);

    WSACleanup();
}
