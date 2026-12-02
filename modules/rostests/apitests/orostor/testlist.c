#define STANDALONE
#include <apitest.h>

extern void func_Broker(void);
extern void func_Images(void);
extern void func_Model(void);
extern void func_Snapshot(void);
extern void func_Vhdx(void);

const struct test winetest_testlist[] =
{
    { "Broker", func_Broker },
    { "Images", func_Images },
    { "Model", func_Model },
    { "Snapshot", func_Snapshot },
    { "Vhdx", func_Vhdx },
    { 0, 0 }
};
