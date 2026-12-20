#define STANDALONE
#include <apitest.h>

extern void func_TaskEngine(void);
extern void func_ExecXmlEmpty(void);
extern void func_Creds(void);
extern void func_History(void);
extern void func_Dispatch(void);
extern void func_PersistReg(void);
extern void func_PersistVerify(void);
extern void func_SdFile(void);

const struct test winetest_testlist[] =
{
    { "TaskEngine", func_TaskEngine },
    { "ExecXmlEmpty", func_ExecXmlEmpty },
    { "Creds", func_Creds },
    { "History", func_History },
    { "Dispatch", func_Dispatch },
    { "PersistReg", func_PersistReg },
    { "PersistVerify", func_PersistVerify },
    { "SdFile", func_SdFile },
    { 0, 0 }
};
