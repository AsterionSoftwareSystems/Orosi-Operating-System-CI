#define STANDALONE
#include <apitest.h>

extern void func_TaskEngine(void);
extern void func_ExecXmlEmpty(void);
extern void func_Dispatch(void);

const struct test winetest_testlist[] =
{
    { "TaskEngine", func_TaskEngine },
    { "ExecXmlEmpty", func_ExecXmlEmpty },
    { "Dispatch", func_Dispatch },
    { 0, 0 }
};
