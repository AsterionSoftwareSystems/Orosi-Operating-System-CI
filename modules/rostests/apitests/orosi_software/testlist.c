#define STANDALONE
#include <apitest.h>

extern void func_inventory(void);
extern void func_version(void);

const struct test winetest_testlist[] =
{
    { "inventory", func_inventory },
    { "version", func_version },
    { 0, 0 }
};
