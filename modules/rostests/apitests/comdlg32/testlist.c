
#define STANDALONE
#include <apitest.h>

extern void func_itemdlg_ofn(void);

const struct test winetest_testlist[] =
{
    { "itemdlg_ofn", func_itemdlg_ofn },
    { 0, 0 }
};
