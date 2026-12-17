/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     conutils_ucrt writes console streams from a C++17 UCRT module
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

// The C++ headers come first: apitest.h defines ok() and friends as macros.
#include <cstring>
#include <string>
#include <windef.h>
#include <winbase.h>
#include <apitest.h>
#include <conutils.h>

START_TEST(stream)
{
    HANDLE hRead = NULL, hWrite = NULL;
    CON_STREAM Stream;
    char buf[64] = {};
    DWORD cbRead = 0;

    ok(CreatePipe(&hRead, &hWrite, NULL, 0), "CreatePipe failed\n");
    ok(ConStreamInit(&Stream, hWrite, UTF8Text, INVALID_CP), "ConStreamInit failed\n");
    ConPuts(&Stream, L"café ");
    ConPrintf(&Stream, L"%d-%s", 42, L"ok");
    CloseHandle(hWrite);

    ok(ReadFile(hRead, buf, sizeof(buf) - 1, &cbRead, NULL), "ReadFile failed\n");
    ok(std::string(buf, cbRead) == "caf\xC3\xA9 42-ok", "unexpected output: %s\n", buf);
    CloseHandle(hRead);
}
