
#define STANDALONE
#include <apitest.h>

extern void func_wlanapi(void);
extern void func_WlanAdapterIdentity(void);
extern void func_WlanAutoConnect(void);
extern void func_WlanConnectionRecovery(void);
extern void func_WlanFullFrame(void);

const struct test winetest_testlist[] =
{
    { "wlanapi", func_wlanapi },
    { "WlanAdapterIdentity", func_WlanAdapterIdentity },
    { "WlanAutoConnect", func_WlanAutoConnect },
    { "WlanConnectionRecovery", func_WlanConnectionRecovery },
    { "WlanFullFrame", func_WlanFullFrame },
    { 0, 0 }
};
