/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Interface between crashctl.exe and crashtest.sys
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#pragma once

#define CRASHTEST_DEVICE_NAME   L"\\Device\\CrashTest"
#define CRASHTEST_LINK_NAME     L"\\DosDevices\\CrashTest"
#define CRASHTEST_USER_PATH     L"\\\\.\\CrashTest"
#define CRASHTEST_SERVICE_NAME  L"crashtest"

#define IOCTL_CRASHTEST_RUN \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#define CRASHTEST_MAGIC 0x48535243

typedef enum _CRASHTEST_SCENARIO
{
    CrashTestBugCheck = 1,
    CrashTestAccessViolation,
    CrashTestIrql,
    CrashTestBugCheckDispatch,
    CrashTestBugCheckHigh,
    CrashTestDoubleFault,
    CrashTestNestedCallback,
    CrashTestNestedDumpIo,
    CrashTestStorageCompletion,
    CrashTestMaxScenario
} CRASHTEST_SCENARIO;

typedef struct _CRASHTEST_REQUEST
{
    ULONG Magic;
    ULONG Scenario;
    ULONG BugCheckCode;
    ULONG Reserved;
    ULONG64 Parameter[4];
} CRASHTEST_REQUEST, *PCRASHTEST_REQUEST;
