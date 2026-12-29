/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     ISO mount API-test registration
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define STANDALONE
#include <apitest.h>

extern void func_isoreg(void);

const struct test winetest_testlist[] =
{
    { "isoreg", func_isoreg },
    { 0, 0 }
};
