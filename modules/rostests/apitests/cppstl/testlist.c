#define STANDALONE
#include <apitest.h>

extern void func_lengths(void);
extern void func_stdio_common(void);
#ifndef _MSC_VER
extern void func_to_string(void);
#endif

const struct test winetest_testlist[] =
{
    { "lengths", func_lengths },
    { "stdio_common", func_stdio_common },
#ifndef _MSC_VER
    { "to_string", func_to_string },
#endif
    { 0, 0 }
};
