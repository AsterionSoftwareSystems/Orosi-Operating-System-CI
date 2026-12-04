/*
 * PROJECT:     Orosi crash test harness
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Interface between crashctl.exe and crashtest.sys
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

/* Lab use only: every scenario stops the machine on purpose. */

#define CRASHTEST_DEVICE_NAME   L"\Device\CrashTest"
#define CRASHTEST_LINK_NAME     L"\DosDevices\CrashTest"
#define CRASHTEST_USER_PATH     L"\\.\CrashTest"
#define CRASHTEST_SERVICE_NAME  L"crashtest"

#define IOCTL_CRASHTEST_RUN \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_WRITE_ACCESS)

/* Must be in every request, so that a stray IOCTL never stops the machine */
#define CRASHTEST_MAGIC 0x48535243 /* 'CRSH' */

typedef enum _CRASHTEST_SCENARIO
{
    CrashTestBugCheck = 1,       /* KeBugCheckEx at PASSIVE_LEVEL with the given code and parameters */
    CrashTestAccessViolation,    /* Invalid write from the driver: module attribution */
    CrashTestIrql,               /* Invalid read at DISPATCH_LEVEL: IRQL_NOT_LESS_OR_EQUAL family */
    CrashTestBugCheckDispatch,   /* KeBugCheckEx at DISPATCH_LEVEL */
    CrashTestBugCheckHigh,       /* KeBugCheckEx at HIGH_LEVEL */
    CrashTestDoubleFault,        /* Kernel stack overflow */
    CrashTestNestedCallback,     /* A bugcheck callback stops the machine again */
    CrashTestNestedDumpIo,       /* A KbCallbackDumpIo reason callback stops the machine again */
    CrashTestStorageCompletion,  /* KeBugCheckEx from a disk read completion routine */
    CrashTestMaxScenario
} CRASHTEST_SCENARIO;

typedef struct _CRASHTEST_REQUEST
{
    ULONG Magic;
    ULONG Scenario;
    ULONG BugCheckCode;          /* 0 selects MANUALLY_INITIATED_CRASH */
    ULONG Reserved;
    ULONG64 Parameter[4];
} CRASHTEST_REQUEST, *PCRASHTEST_REQUEST;
