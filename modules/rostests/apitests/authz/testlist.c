#define STANDALONE
#include <apitest.h>

extern void func_AccessCheck(void);

const struct test winetest_testlist[] =
{
    { "AccessCheck", func_AccessCheck },
    { 0, 0 }
};
