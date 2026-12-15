/*
 * PROJECT:     LiberNT netapi32.dll API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     How net.exe reports an outcome: which stream, the HELPMSG hint and the exit code
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <lm.h>
#include "netcmd.h"

START_TEST(NetCmdErrors)
{
    NET_RUN Run;

    /* Success: the output and 3500 on stdout, nothing on stderr, exit code 0 (Windows 11 26100) */
    if (RunNetCommand(L"config", L"", &Run))
    {
        ok(Run.ExitCode == 0, "net config exited with %lu\n", Run.ExitCode);
        ok(Run.Out[0] != 0, "net config printed nothing on stdout\n");
        ok(Run.Err[0] == 0, "net config wrote to stderr: %s\n", Run.Err);
    }
    if (RunNetCommand(L"helpmsg", L"2221", &Run))
    {
        ok(Run.ExitCode == 0, "net helpmsg 2221 exited with %lu\n", Run.ExitCode);
        ok(Run.Out[0] != 0, "net helpmsg 2221 printed nothing on stdout\n");
        ok(Run.Err[0] == 0, "net helpmsg 2221 wrote to stderr: %s\n", Run.Err);
    }

    /* A net error: its text with the inserted number, then "NET HELPMSG 3871", all on stderr, exit code 2 */
    if (RunNetCommand(L"helpmsg", L"99999", &Run))
    {
        ok(Run.ExitCode == 2, "net helpmsg 99999 exited with %lu, expected 2\n", Run.ExitCode);
        ok(Run.Out[0] == 0, "net helpmsg 99999 wrote to stdout: %s\n", Run.Out);
        ok(strstr(Run.Err, "99999") != NULL, "net helpmsg 99999: stderr does not name the number: %s\n", Run.Err);
        ok(strstr(Run.Err, "NET HELPMSG 3871") != NULL, "net helpmsg 99999: stderr has no HELPMSG 3871 hint: %s\n",
           Run.Err);
    }

    /* A net error from an API: net user with an unknown name gives 2221 with its hint, exit code 2 */
    if (RunNetCommand(L"user", L"LntNoSuchUser9", &Run))
    {
        ok(Run.ExitCode == 2, "net user LntNoSuchUser9 exited with %lu, expected 2\n", Run.ExitCode);
        ok(Run.Out[0] == 0, "net user LntNoSuchUser9 wrote to stdout: %s\n", Run.Out);
        ok(strstr(Run.Err, "NET HELPMSG 2221") != NULL, "net user LntNoSuchUser9: stderr has no HELPMSG 2221 hint: %s\n",
           Run.Err);
    }

    /* A system error (access denied without privilege, or no such server): "System error N has occurred." and the
       system text on stderr, no HELPMSG hint, exit code 2 */
    if (RunNetCommand(L"session", L"\\\\LntNoSuchPc9", &Run))
    {
        ok(Run.ExitCode == 2, "net session \\\\LntNoSuchPc9 exited with %lu, expected 2\n", Run.ExitCode);
        ok(Run.Out[0] == 0, "net session \\\\LntNoSuchPc9 wrote to stdout: %s\n", Run.Out);
        ok(Run.Err[0] != 0, "net session \\\\LntNoSuchPc9 reported nothing\n");
        ok(strstr(Run.Err, "NET HELPMSG") == NULL, "A system error got a HELPMSG hint: %s\n", Run.Err);
    }
}
