#define STANDALONE
#include <apitest.h>

extern void func_Model(void);
extern void func_Snapshot(void);

const struct test winetest_testlist[] =
{
    { "Model", func_Model },
    { "Snapshot", func_Snapshot },
    { 0, 0 }
};
