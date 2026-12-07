#define STANDALONE
#include <apitest.h>

extern void func_contracts(void);
extern void func_registration(void);
extern void func_signed_lists(void);

const struct test winetest_testlist[] =
{
    { "contracts", func_contracts },
    { "registration", func_registration },
    { "signed_lists", func_signed_lists },
    { 0, 0 }
};
