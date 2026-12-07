#define STANDALONE
#include <apitest.h>

extern void func_Channel(void);
extern void func_EvtFormatMessage(void);
extern void func_EvtQuery(void);
extern void func_Export(void);
extern void func_Storage(void);

const struct test winetest_testlist[] =
{
    { "Channel", func_Channel },
    { "EvtFormatMessage", func_EvtFormatMessage },
    { "EvtQuery", func_EvtQuery },
    { "Export", func_Export },
    { "Storage", func_Storage },
    { 0, 0 }
};
