#define STANDALONE
#include <apitest.h>

extern void func_lengths(void);
#ifndef _MSC_VER
extern void func_stdio_common(void);
extern void func_to_string(void);
#endif

const struct test winetest_testlist[] =
{
    { "lengths", func_lengths },
#ifndef _MSC_VER
    { "stdio_common", func_stdio_common },
    { "to_string", func_to_string },
#endif
    { 0, 0 }
};
