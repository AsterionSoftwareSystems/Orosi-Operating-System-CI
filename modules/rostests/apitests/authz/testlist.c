#define STANDALONE
#include <apitest.h>

extern void func_AccessCheck(void);
extern void func_ContextGroups(void);

const struct test winetest_testlist[] =
{
    { "AccessCheck", func_AccessCheck },
    { "ContextGroups", func_ContextGroups },
    { 0, 0 }
};
