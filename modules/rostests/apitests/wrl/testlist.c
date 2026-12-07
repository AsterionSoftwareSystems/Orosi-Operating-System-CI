#define STANDALONE
#include <apitest.h>

extern void func_ComPtr(void);

const struct test winetest_testlist[] =
{
    { "ComPtr", func_ComPtr },
    { 0, 0 }
};
