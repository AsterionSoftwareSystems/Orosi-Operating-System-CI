/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Windows Filtering Platform management enumeration test, user side
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include <kmt_test.h>

#include "wfp_enum.h"

START_TEST(WfpEnum)
{
    DWORD Error;

    Error = KmtLoadAndOpenDriver(L"WfpEnum", TRUE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
    {
        return;
    }

    /* the checks run in the driver, which imports the exports under test from fwpkclnt.sys */
    ok_eq_int(KmtSendUlongToDriver(IOCTL_WFPENUM_RUN, 0), ERROR_SUCCESS);

    KmtCloseDriver();
    KmtUnloadDriver();
}
