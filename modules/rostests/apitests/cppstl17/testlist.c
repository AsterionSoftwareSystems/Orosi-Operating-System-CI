#define STANDALONE
#include <apitest.h>

extern void func_atexit(void);
extern void func_stdio(void);

const struct test winetest_testlist[] =
{
    { "atexit", func_atexit },
    { "stdio", func_stdio },
    { 0, 0 }
};
