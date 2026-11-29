/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     orostor broker: pipe identity checks, protocol and read-only verbs
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <stdio.h>
#include <orobroker.h>

using namespace orostor;
using namespace orostor::broker;

struct ServerArgs
{
    std::wstring Name;
    DWORD Pid;
    int Result;
};

static DWORD WINAPI ServerThread(LPVOID p)
{
    ServerArgs *a = (ServerArgs *)p;
    a->Result = RunServer(a->Name.c_str(), a->Pid, 20000, false);
    return 0;
}

static HANDLE StartServer(ServerArgs &a)
{
    return CreateThread(NULL, 0, ServerThread, &a, 0, NULL);
}

static bool IsElevated(void)
{
    HANDLE token;
    TOKEN_ELEVATION e = {};
    DWORD size;
    bool r = false;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        if (GetTokenInformation(token, TokenElevation, &e, sizeof(e), &size))
            r = e.TokenIsElevated != 0;
        CloseHandle(token);
    }
    return r;
}

/* A second instance of this test exe, suspended: same image, different PID */
static bool SpawnTwin(PROCESS_INFORMATION &pi)
{
    WCHAR self[MAX_PATH * 2], cmd[MAX_PATH * 2 + 16];
    STARTUPINFOW si = { sizeof(si) };
    GetModuleFileNameW(NULL, self, ARRAYSIZE(self));
    _snwprintf(cmd, ARRAYSIZE(cmd), L"\"%s\" Model", self);
    return CreateProcessW(self, cmd, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi) != FALSE;
}

static void TestNames(void)
{
    std::wstring n = NewPipeName(), m = NewPipeName();
    ok(ValidPipeName(n.c_str()), "new name %S\n", n.c_str());
    ok(n != m, "two names differ\n");
    ok(!ValidPipeName(NULL), "NULL\n");
    ok(!ValidPipeName(L"Orosi.DiskUtility.0123"), "short\n");
    ok(!ValidPipeName(L"Orosi.DiskUtility.0123456789ABCDEF0123456789abcdef"), "upper-case hex\n");
    ok(!ValidPipeName(L"Other.DiskUtility.0123456789abcdef0123456789abcdef"), "prefix\n");
    ok(!ValidPipeName(L"Orosi.DiskUtility.0123456789abcdef0123456789abcdef0"), "long\n");
    ok(!ValidPipeName(L"Orosi.DiskUtility.0123456789abcdef0123456789abcde\\"), "path character\n");

    ok_int(RunServer(L"bad", GetCurrentProcessId(), 1000, false), 2);
    ok_int(RunServer(n.c_str(), 0, 1000, false), 2);
    ok_int(RunServer(n.c_str(), 0xFFFFFFF0, 1000, false), 3);
    if (!IsElevated())
        ok_int(RunServer(n.c_str(), GetCurrentProcessId(), 1000, true), 11);
}

static const Disk *FirstDisk(const Snapshot &snap)
{
    for (const Disk &d : snap.Disks)
        if (!d.IsOptical && d.Id.Size)
            return &d;
    return nullptr;
}

static void TestSession(void)
{
    ServerArgs a = { NewPipeName(), GetCurrentProcessId(), -1 };
    HANDLE t = StartServer(a);
    HANDLE self = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentProcessId());
    Client c;

    HRESULT hr = c.Connect(a.Name.c_str(), self, 10000);
    ok_hex(hr, S_OK);
    if (SUCCEEDED(hr))
    {
        DWORD pid = 0;
        ok_hex(c.Hello(pid), S_OK);
        ok(pid == GetCurrentProcessId(), "broker pid %lu\n", pid);

        Snapshot snap;
        Enumerate(snap);
        const Disk *d = FirstDisk(snap);
        if (d)
        {
            Field<AtaSmart> smart;
            ok_hex(c.QuerySmart(*d, smart), S_OK);
            ok(smart.Ok() || (smart.Contract && smart.Contract[0]), "SMART n/a without a contract (state %d)\n", (int)smart.State);
            trace("SMART on disk %lu: state %d error %lu\n", d->Id.Number, (int)smart.State, smart.Error);

            Disk stale = *d;
            stale.Id.Serial += L"x";
            ok_hex(c.QuerySmart(stale, smart), HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST));

            BenchResult b;
            hr = c.ReadBench(*d, 64 * 1024, 1024 * 1024, 0, b);
            if (IsElevated())
            {
                ok_hex(hr, S_OK);
                ok(b.Bytes == 1024 * 1024 && b.Ios == 16, "bench %I64u bytes %lu ios\n", b.Bytes, b.Ios);
                trace("read bench: %I64u bytes in %I64u us\n", b.Bytes, b.Microseconds);
            }
            else
            {
                ok_hex(hr, HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED));
            }
            ok_hex(c.ReadBench(*d, 1000, 1024 * 1024, 0, b), HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER));
            ok_hex(c.ReadBench(*d, 65536, 1ull << 31, 0, b), HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER));
        }
        else
        {
            skip("no disk to query\n");
        }

        /* change verbs: only refusals here, nothing on disk changes */
        for (size_t di = 0; di < snap.Disks.size(); di++)
        {
            for (const Partition &p : snap.Disks[di].Parts)
            {
                if (p.Volume < 0 || !(snap.Volumes[p.Volume].Roles & RoleBoot))
                    continue;
                const Volume &v = snap.Volumes[p.Volume];
                VolumeTarget boot;
                boot.Disk = snap.Disks[di].Id;
                boot.GuidPath = v.GuidPath;
                boot.Offset = p.Offset;
                wchar_t letter = 0;
                for (const std::wstring &m : v.MountPoints)
                    if (m.size() == 3 && m[1] == L':')
                        letter = m[0];

                ok_hex(c.AssignLetter(boot, L'1'), HRESULT_FROM_WIN32(ERROR_INVALID_DRIVE));
                ok_hex(c.AssignLetter(boot, L'Q'), ORO_E_PROTECTED);
                if (letter)
                    ok_hex(c.RemoveLetter(boot, letter), ORO_E_PROTECTED);
                ok_hex(c.SetLabel(boot, std::wstring(40, L'x')), HRESULT_FROM_WIN32(ERROR_LABEL_TOO_LONG));
                ok_hex(orostor::AssignLetter(boot, L'Q'), ORO_E_PROTECTED);
                ok_hex(c.ChangeLetter(boot, letter ? letter : L'C', L'Q'), ORO_E_PROTECTED);
                ok_hex(c.ChangeLetter(boot, L'Q', L'Q'), HRESULT_FROM_WIN32(ERROR_INVALID_DRIVE));

                VolumeTarget stale = boot;
                stale.Offset += 4096;
                ok_hex(c.SetLabel(stale, L"x"), HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST));
                stale = boot;
                stale.Disk.Serial += L"x";
                ok_hex(c.RemoveLetter(stale, letter ? letter : L'C'), HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST));

            }
        }

        Header q = { Magic, Version, 77, sizeof(Header), 0 };
        Header r = {};
        ok_hex(c.Call(&q, sizeof(q), &r, sizeof(r)), HRESULT_FROM_WIN32(ERROR_INVALID_FUNCTION));
    }
    c.Close();
    ok(WaitForSingleObject(t, 10000) == WAIT_OBJECT_0, "server did not end after the client left\n");
    ok_int(a.Result, 0);
    CloseHandle(t);
    CloseHandle(self);
}

static void TestMalformed(void)
{
    ServerArgs a = { NewPipeName(), GetCurrentProcessId(), -1 };
    HANDLE t = StartServer(a);
    HANDLE self = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentProcessId());
    Client c;

    ok_hex(c.Connect(a.Name.c_str(), self, 10000), S_OK);
    BYTE junk[3] = { 1, 2, 3 }, reply[64];
    ok(FAILED(c.Call(junk, sizeof(junk), reply, sizeof(reply))), "a malformed message got an answer\n");
    ok(WaitForSingleObject(t, 10000) == WAIT_OBJECT_0, "server still running after a malformed message\n");
    ok_int(a.Result, 10);
    CloseHandle(t);
    CloseHandle(self);
}

static void TestWrongClient(void)
{
    PROCESS_INFORMATION twin = {};
    if (!SpawnTwin(twin))
    {
        skip("cannot start a second instance\n");
        return;
    }

    /* the server waits for the twin; this process connecting instead must be dropped */
    ServerArgs a = { NewPipeName(), twin.dwProcessId, -1 };
    HANDLE t = StartServer(a);
    HANDLE self = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentProcessId());
    Client c;
    if (SUCCEEDED(c.Connect(a.Name.c_str(), self, 10000)))
    {
        DWORD pid;
        ok(FAILED(c.Hello(pid)), "the broker answered a client that is not its caller\n");
    }
    ok(WaitForSingleObject(t, 10000) == WAIT_OBJECT_0, "server did not end\n");
    ok_int(a.Result, 8);
    CloseHandle(t);

    /* the client side: a pipe served by another process than the one we started is refused */
    ServerArgs b = { NewPipeName(), GetCurrentProcessId(), -1 };
    t = StartServer(b);
    Client d;
    ok_hex(d.Connect(b.Name.c_str(), twin.hProcess, 10000), HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED));
    d.Close();
    /* nobody valid connected: the server ends on its connect timeout or when this test exits */
    TerminateProcess(twin.hProcess, 0);
    CloseHandle(twin.hThread);
    CloseHandle(twin.hProcess);
    CloseHandle(self);
    WaitForSingleObject(t, 1000);
    CloseHandle(t);
}

START_TEST(Broker)
{
    TestNames();
    TestSession();
    TestMalformed();
    TestWrongClient();
}
