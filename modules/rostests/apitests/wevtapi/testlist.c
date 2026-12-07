#define STANDALONE
#include <apitest.h>

extern void func_Channel(void);
extern void func_EvtFormatMessage(void);
extern void func_EvtQuery(void);
extern void func_PublisherMetadata(void);
extern void func_QueryList(void);

const struct test winetest_testlist[] =
{
    { "Channel", func_Channel },
    { "EvtFormatMessage", func_EvtFormatMessage },
    { "EvtQuery", func_EvtQuery },
    { "PublisherMetadata", func_PublisherMetadata },
    { "QueryList", func_QueryList },
    { 0, 0 }
};
