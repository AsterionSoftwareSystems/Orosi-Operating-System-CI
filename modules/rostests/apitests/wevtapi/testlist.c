#define STANDALONE
#include <apitest.h>

extern void func_Channel(void);
extern void func_EvtFormatMessage(void);
extern void func_EvtQuery(void);

const struct test winetest_testlist[] =
{
    { "Channel", func_Channel },
    { "EvtFormatMessage", func_EvtFormatMessage },
    { "EvtQuery", func_EvtQuery },
    { 0, 0 }
};
