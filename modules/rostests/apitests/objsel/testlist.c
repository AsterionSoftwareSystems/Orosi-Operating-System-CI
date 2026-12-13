#define STANDALONE
#include <apitest.h>

extern void func_InvokeDialog(void);

const struct test winetest_testlist[] =
{
    { "InvokeDialog", func_InvokeDialog },
    { 0, 0 }
};
