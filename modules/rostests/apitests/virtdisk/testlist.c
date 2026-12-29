/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     virtdisk API-test registration
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define STANDALONE
#include <apitest.h>

extern void func_virtdisk(void);

const struct test winetest_testlist[] =
{
    { "virtdisk", func_virtdisk },
    { 0, 0 }
};
