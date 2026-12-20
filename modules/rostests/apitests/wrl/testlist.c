#define STANDALONE
#include <apitest.h>

extern void func_ComPtr(void);
extern void func_Implements(void);

const struct test winetest_testlist[] =
{
    { "ComPtr", func_ComPtr },
    { "Implements", func_Implements },
    { 0, 0 }
};
