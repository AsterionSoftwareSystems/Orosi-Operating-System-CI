#define STANDALONE
#include <apitest.h>

extern void func_backend(void);
extern void func_backend_dump(void);
extern void func_notify(void);
extern void func_setall(void);
extern void func_tables(void);

const struct test winetest_testlist[] =
{
    { "backend", func_backend },
    { "backend_dump", func_backend_dump },
    { "notify", func_notify },
    { "setall", func_setall },
    { "tables", func_tables },
    { 0, 0 }
};
