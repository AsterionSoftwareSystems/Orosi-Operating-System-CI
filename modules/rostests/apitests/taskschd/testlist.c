#define STANDALONE
#include <apitest.h>

extern void func_TaskEngine(void);
extern void func_ExecXmlEmpty(void);
extern void func_Creds(void);

const struct test winetest_testlist[] =
{
    { "TaskEngine", func_TaskEngine },
    { "ExecXmlEmpty", func_ExecXmlEmpty },
    { "Creds", func_Creds },
    { 0, 0 }
};
