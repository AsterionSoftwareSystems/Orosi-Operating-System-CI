#define STANDALONE
#include <apitest.h>

extern void func_stream(void);

const struct test winetest_testlist[] =
{
    { "stream", func_stream },
    { 0, 0 }
};
