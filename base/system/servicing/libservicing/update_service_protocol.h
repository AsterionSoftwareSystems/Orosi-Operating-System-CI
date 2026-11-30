/*
 * PROJECT:     LiberNT Update
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Fixed wire contract for LiberNTUpdateSvc's local pipe
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#ifndef LIBERNT_UPDATE_SERVICE_PROTOCOL_H
#define LIBERNT_UPDATE_SERVICE_PROTOCOL_H

#include <windows.h>

#define LN_UPDATE_SERVICE_PIPE L"\\\\.\\pipe\\LiberNTUpdateSvc"
#define LN_UPDATE_SERVICE_PROTOCOL 1
#define LN_UPDATE_SERVICE_VERB_MAX 32
#define LN_UPDATE_SERVICE_ID_MAX 65

typedef struct _LN_UPDATE_SERVICE_REQUEST
{
    DWORD protocol;
    WCHAR verb[LN_UPDATE_SERVICE_VERB_MAX];
    WCHAR packageId[LN_UPDATE_SERVICE_ID_MAX];
    WCHAR version[LN_UPDATE_SERVICE_ID_MAX];
} LN_UPDATE_SERVICE_REQUEST;

typedef struct _LN_UPDATE_SERVICE_RESPONSE
{
    DWORD protocol;
    DWORD error;
    WCHAR operation[32];
    char manifestSha256[65];
    char transaction[65];
} LN_UPDATE_SERVICE_RESPONSE;

#endif
