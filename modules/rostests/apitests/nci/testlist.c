#define STANDALONE
#include <apitest.h>

extern void func_NciSetConnectionName(void);

const struct test winetest_testlist[] =
{
    { "NciSetConnectionName", func_NciSetConnectionName },
    { 0, 0 }
};
