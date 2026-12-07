#define STANDALONE
#include <apitest.h>

extern void func_TaskEngine(void);
extern void func_ExecXmlEmpty(void);
extern void func_Dispatch(void);
extern void func_PersistReg(void);
extern void func_PersistVerify(void);

const struct test winetest_testlist[] =
{
    { "TaskEngine", func_TaskEngine },
    { "ExecXmlEmpty", func_ExecXmlEmpty },
    { "Dispatch", func_Dispatch },
    { "PersistReg", func_PersistReg },
    { "PersistVerify", func_PersistVerify },
    { 0, 0 }
};
