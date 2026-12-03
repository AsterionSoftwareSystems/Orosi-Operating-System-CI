/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test list for file and registry virtualization
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define STANDALONE
#include <apitest.h>

extern void func_Virtualization(void);

const struct test winetest_testlist[] =
{
    { "Virtualization", func_Virtualization },
    { 0, 0 }
};
