/*
 * PROJECT:     Orosi kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Run the isolated filesystem sector information fixture
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <kmt_test.h>

START_TEST(FsRtlSectorInfo)
{
    DWORD Error = KmtLoadAndOpenDriver(L"FsRtlSectorInfo", FALSE);

    ok_eq_ulong(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS)
        return;

    Error = KmtSendToDriver(1);
    ok_eq_ulong(Error, ERROR_SUCCESS);
    KmtCloseDriver();
    KmtUnloadDriver();
}
