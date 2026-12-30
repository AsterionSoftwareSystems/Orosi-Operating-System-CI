/* Automatically generated file; DO NOT EDIT!! */

#define STANDALONE
#include <wine/test.h>

extern void func_msinfo(void);
extern void func_osprops(void);
extern void func_perf(void);
extern void func_query(void);
extern void func_services(void);

const struct test winetest_testlist[] =
{
    { "msinfo", func_msinfo },
    { "osprops", func_osprops },
    { "perf", func_perf },
    { "query", func_query },
    { "services", func_services },
    { 0, 0 }
};
