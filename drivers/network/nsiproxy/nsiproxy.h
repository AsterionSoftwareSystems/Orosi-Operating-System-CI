/*
 * PROJECT:     LiberNT Network Store Interface proxy driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Serves the \Device\Nsi ioctls of nsi.dll from the netio.sys network store
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * The wire format is defined once, in sdk/include/wine/nsi.h, which is a
 * user-mode header: the four typedefs below give it the Win32 names it uses
 * (UINT comes from ndis.h) and _WINIOCTL_ keeps the user-mode ioctl header
 * out, since wdm.h already defines CTL_CODE and FILE_DEVICE_NETWORK.
 *
 * The device is read-only by design: every ioctl it serves is a query, and
 * its security descriptor grants query access to every authenticated user
 * (netstat, ipconfig and GetIfTable2 run unprivileged) and full access to
 * SYSTEM and Administrators. A set, add or delete ioctl must not be added to
 * this device without revisiting that descriptor.
 */

#ifndef _NSIPROXY_H_
#define _NSIPROXY_H_

#include <ntifs.h>
#include <ndis.h>
#include <wdmsec.h>
#include <netiodef.h>
#include <ws2def.h>
#include <ws2ipdef.h>
#include <nsikm.h>

typedef UCHAR BYTE;
typedef ULONG DWORD;
typedef struct _OVERLAPPED OVERLAPPED;
#define WINAPI NTAPI

#define _WINIOCTL_
#include <wine/nsi.h>

/* NsiSetAllParameters is declared in nsikm.h behind NSIKM_STORE_CALLS, which
 * this driver cannot define: that block also declares NsiGetAllParameters,
 * NsiGetParameter, NsiAllocateAndGetTable and NsiFreeTable, whose user-mode
 * namesakes come in with wine/nsi.h above. The prototype is repeated here
 * exactly as nsikm.h has it, as iphlpnsi.c does for the same reason. Without
 * it this driver would call a kernel export through the user-mode prototype,
 * which happens to pass on x64 and is wrong everywhere. */
NTSTATUS
NTAPI
NsiSetAllParameters(
    _In_ ULONG Store,
    _In_ ULONG Action,
    _In_ const NPI_MODULEID *Module,
    _In_ ULONG Table,
    _In_reads_bytes_(KeySize) const VOID *Key,
    _In_ ULONG KeySize,
    _In_reads_bytes_(RwSize) const VOID *Rw,
    _In_ ULONG RwSize);

#define TAG_NSIPROXY 'xPsN'
#define NSIPROXY_MAX_KEY_SIZE 1024

#endif
