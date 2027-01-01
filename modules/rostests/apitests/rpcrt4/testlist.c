/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test list for rpcrt4.dll
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_EmbeddedPointers(void);
extern void func_LocalAuth(void);
extern void func_MessageSize(void);
extern void func_ServerIdentity(void);
extern void func_ServerPid(void);
extern void func_ServerRestart(void);
extern void func_TcpEpmapper(void);
extern void func_TcpListen(void);

const struct test winetest_testlist[] =
{
    { "EmbeddedPointers", func_EmbeddedPointers },
    { "LocalAuth", func_LocalAuth },
    { "MessageSize", func_MessageSize },
    { "ServerIdentity", func_ServerIdentity },
    { "ServerPid", func_ServerPid },
    { "ServerRestart", func_ServerRestart },
    { "TcpEpmapper", func_TcpEpmapper },
    { "TcpListen", func_TcpListen },
    { 0, 0 }
};
