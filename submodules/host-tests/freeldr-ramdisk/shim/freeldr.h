/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Minimal freeldr.h for building the FreeLdr RAM disk format on the host
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */
#pragma once
#include <stdint.h>
#include <string.h>
#include <typedefs.h>

#ifndef C_ASSERT
#define C_ASSERT(e) typedef char __C_ASSERT__[(e) ? 1 : -1]
#endif
#ifndef RTL_FIELD_SIZE
#define RTL_FIELD_SIZE(type, field) (sizeof(((type *)0)->field))
#endif
#ifndef UNREFERENCED_PARAMETER
#define UNREFERENCED_PARAMETER(P) ((void)(P))
#endif

#ifndef _In_
#define _In_
#endif
#ifndef _Out_
#define _Out_
#endif
#ifndef _Inout_
#define _Inout_
#endif
#ifndef _In_opt_
#define _In_opt_
#endif

typedef ULONG ARC_STATUS;
typedef ULONGLONG *PULONGLONG;
typedef ULONG_PTR PFN_NUMBER;

typedef struct _FILEINFORMATION
{
    LARGE_INTEGER StartingAddress;
    LARGE_INTEGER EndingAddress;
    LARGE_INTEGER CurrentAddress;
    ULONG Type;
    ULONG FileNameLength;
    UCHAR Attributes;
    CHAR FileName[32];
} FILEINFORMATION;

typedef struct _DEVVTBL
{
    void *Functions[8];
} DEVVTBL;
