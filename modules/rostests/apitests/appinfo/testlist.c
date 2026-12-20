/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test list for the Application Information service
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define STANDALONE
#include <apitest.h>

extern void func_Elevation(void);
extern void func_ManifestLevel(void);

const struct test winetest_testlist[] =
{
    { "Elevation", func_Elevation },
    { "ManifestLevel", func_ManifestLevel },
    { 0, 0 }
};
