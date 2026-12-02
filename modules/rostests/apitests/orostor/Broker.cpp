/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     orostor broker: pipe identity checks, protocol, read-only verbs, image operations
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
    bool NoConfirm;
};

static LONG s_confirmCalls;

/* The test never lets a destructive change run: it always answers "cancel" */
static bool DenyConfirm(const ChangeRequest &r, const Proposal &p, void *ctx)
{
    (void)r;
    (void)ctx;
    InterlockedIncrement(&s_confirmCalls);
    ok(!p.Device.empty() && !p.ConfirmText.empty() && !p.Regions.empty(), "proposal without identity or map\n");
    return false;
}

static DWORD WINAPI ServerThread(LPVOID p)
{
    ServerArgs *a = (ServerArgs *)p;
    a->Result = RunServer(a->Name.c_str(), a->Pid, 20000, false, a->NoConfirm ? nullptr : DenyConfirm, nullptr);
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

    ok_int(RunServer(L"bad", GetCurrentProcessId(), 1000, false, nullptr, nullptr), 2);
    ok_int(RunServer(n.c_str(), 0, 1000, false, nullptr, nullptr), 2);
    ok_int(RunServer(n.c_str(), 0xFFFFFFF0, 1000, false, nullptr, nullptr), 3);
    if (!IsElevated())
        ok_int(RunServer(n.c_str(), GetCurrentProcessId(), 1000, true, nullptr, nullptr), 11);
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

                /* First Aid verify is read-only: allowed on the boot volume */
                VerifyResult vr;
                HRESULT vhr = c.Verify(boot, vr);
                if (IsElevated())
                {
                    ok_hex(vhr, S_OK);
                    ok(vr.Completed, "verify did not complete\n");
                }
                else
                {
                    ok(SUCCEEDED(vhr) || vhr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED), "verify 0x%lx\n", vhr);
                    /* in process as a standard user: "requires administrator", never a verdict */
                    VerifyResult dr;
                    HRESULT dhr = orostor::VerifyVolume(boot, dr);
                    ok(dhr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) ? (!dr.Completed && !dr.Clean) : (SUCCEEDED(dhr) && dr.Clean),
                       "standard-user verify gave hr 0x%lx completed %d clean %d status 0x%lx\n", dhr, dr.Completed, dr.Clean, dr.Status);
                }
                trace("verify %S: hr 0x%lx completed %d clean %d status 0x%lx dirty %d/%d lines %u\n", v.GuidPath.c_str(),
                      vhr, vr.Completed, vr.Clean, vr.Status, (int)vr.Dirty.State, vr.Dirty.Value, (unsigned)vr.Lines.size());

                VolumeTarget stale = boot;
                stale.Offset += 4096;
                ok_hex(c.SetLabel(stale, L"x"), HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST));
                stale = boot;
                stale.Disk.Serial += L"x";
                ok_hex(c.RemoveLetter(stale, letter ? letter : L'C'), HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST));

            }
        }

        /* destructive verbs: refused before the window, or cancelled in it; never executed */
        for (size_t di = 0; di < snap.Disks.size(); di++)
        {
            const Disk &dd = snap.Disks[di];
            if (dd.IsOptical || !dd.LayoutRead.Ok())
                continue;
            {
                /* whole-disk verbs: a protected disk is refused before the window, an
                   initialized disk cannot be initialized again */
                ChangeRequest e;
                e.Disk = dd.Id;
                e.Revision = LayoutRevision(dd);
                e.Kind = ChangeKind::EraseDisk;
                LONG before = s_confirmCalls;
                if (DiskHasProtected(snap, di))
                {
                    ok_hex(c.Change(e), ORO_E_PROTECTED);
                    ok(s_confirmCalls == before, "the window was asked to erase a protected disk\n");
                }
                if (dd.Id.Style != PARTITION_STYLE_RAW)
                {
                    e.Kind = ChangeKind::InitializeDisk;
                    ok_hex(c.Change(e), HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED));
                }
                /* unmount / mount all: refused on a disk with a protected volume, before the window */
                if (DiskHasProtected(snap, di))
                {
                    before = s_confirmCalls;
                    e.Kind = ChangeKind::UnmountAll;
                    ok_hex(c.Change(e), ORO_E_PROTECTED);
                    e.Kind = ChangeKind::MountAll;
                    ok_hex(c.Change(e), ORO_E_PROTECTED);
                    e.Kind = ChangeKind::EjectDisk;
                    HRESULT ehr = c.Change(e);
                    ok(ehr == ORO_E_PROTECTED || ehr == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), "eject of a protected disk: 0x%lx\n", ehr);
                    ok(s_confirmCalls == before, "the window was asked to unmount a protected disk\n");
                }
            }
            for (const Partition &p : dd.Parts)
            {
                ChangeRequest r;
                r.Disk = dd.Id;
                r.Revision = LayoutRevision(dd);
                r.Offset = p.Offset;
                r.FileSystem = L"NTFS";
                LONG before = s_confirmCalls;
                if (p.Kind == PartKind::Free && !p.InExtended && p.Length >= 16 * 1024 * 1024)
                {
                    r.Kind = ChangeKind::CreateVolume;
                    r.Length = 16 * 1024 * 1024;
                    ok_hex(c.Change(r), HRESULT_FROM_WIN32(ERROR_CANCELLED));
                    ok(s_confirmCalls == before + 1, "the window was not asked for a valid proposal\n");
                    r.Revision ^= 1;
                    ok_hex(c.Change(r), ORO_E_CHANGED);
                }
                else if (PartIsProtected(snap, p) && p.Kind != PartKind::Extended)
                {
                    r.Kind = ChangeKind::DeletePartition;
                    ok_hex(c.Change(r), ORO_E_PROTECTED);
                    ok(s_confirmCalls == before, "the window was asked for a protected partition\n");
                    Proposal pr;
                    ok_hex(ProposeChange(r, pr), ORO_E_PROTECTED);
                    if (p.Volume >= 0)
                    {
                        /* the system, boot or page-file volume is never unmounted */
                        r.Kind = snap.Volumes[p.Volume].MountPoints.empty() ? ChangeKind::MountVolume
                                                                            : ChangeKind::UnmountVolume;
                        ok_hex(c.Change(r), ORO_E_PROTECTED);
                        ok(s_confirmCalls == before, "the window was asked to unmount a protected volume\n");
                        /* Change Drive Letter and Paths: the system/boot letter never changes */
                        r.Kind = ChangeKind::AddPath;
                        r.Path = L"Q:\\";
                        ok_hex(c.Change(r), ORO_E_PROTECTED);
                        if (!snap.Volumes[p.Volume].MountPoints.empty())
                        {
                            r.Kind = ChangeKind::RemovePath;
                            r.Path = snap.Volumes[p.Volume].MountPoints[0];
                            ok_hex(c.Change(r), ORO_E_PROTECTED);
                        }
                        ok(s_confirmCalls == before, "the window was asked to change a protected volume's paths\n");
                    }
                }
                else if (p.Volume >= 0 && p.Kind != PartKind::Free)
                {
                    /* an unprotected volume: a valid proposal reaches the window, which cancels */
                    r.Kind = snap.Volumes[p.Volume].MountPoints.empty() ? ChangeKind::MountVolume
                                                                        : ChangeKind::UnmountVolume;
                    ok_hex(c.Change(r), HRESULT_FROM_WIN32(ERROR_CANCELLED));
                    ok(s_confirmCalls == before + 1, "the window was not asked to %s\n",
                       r.Kind == ChangeKind::MountVolume ? "mount" : "unmount");
                }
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

/* Polls an operation to its end (bounded) */
static HRESULT WaitOp(Client &c, ULONG op, ImageOperationStatus &st)
{
    for (int i = 0; i < 600; i++)
    {
        HRESULT hr = c.ImageStatus(op, st);
        if (FAILED(hr))
            return hr;
        if (st.State != ImageOpRunning)
            return S_OK;
        Sleep(50);
    }
    return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
}

static void TestImageOps(void)
{
    ServerArgs a = { NewPipeName(), GetCurrentProcessId(), -1 };
    HANDLE t = StartServer(a);
    HANDLE self = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentProcessId());
    Client c;
    if (SUCCEEDED(c.Connect(a.Name.c_str(), self, 10000)))
    {
        ImageOperationStatus st;
        ULONG op = 0;
        ok_hex(c.ImageStatus(1, st), HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
        ok_hex(c.ImageCancel(1), HRESULT_FROM_WIN32(ERROR_NOT_FOUND));

        Snapshot snap;
        Enumerate(snap);
        const Disk *prot = nullptr;
        for (size_t di = 0; di < snap.Disks.size() && !prot; di++)
            if (!snap.Disks[di].IsOptical && snap.Disks[di].LayoutRead.Ok() && DiskHasProtected(snap, di))
                prot = &snap.Disks[di];
        if (!prot)
            skip("no protected disk: the refusal rows need one\n");
        else
        {
            /* every row targets a protected disk, which the engine refuses before any lock: the
               broker protocol is exercised and nothing is ever read or written */
            ImageSource s;
            s.Disk = prot->Id;
            s.Revision = LayoutRevision(*prot);
            ImageOptions opt;
            opt.Format = ImageFormat::Raw;
            opt.SkipUnused = false;

            /* a handle value that is not ours */
            ok_hex(c.ImageCreate(s, (HANDLE)(ULONG_PTR)0x7FFF0001, opt, op), HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE));
            /* a directory and a read-only file fail the hygiene check */
            WCHAR dir[MAX_PATH], path[MAX_PATH];
            GetTempPathW(ARRAYSIZE(dir), dir);
            HANDLE d = CreateFileW(dir, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
            ok_hex(c.ImageCreate(s, d, opt, op), ORO_E_IMAGE_HANDLE);
            CloseHandle(d);
            _snwprintf(path, ARRAYSIZE(path), L"%sorostor-broker-%lu.img", dir, GetCurrentProcessId());
            HANDLE f = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            HANDLE ro = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            ok(f != INVALID_HANDLE_VALUE && ro != INVALID_HANDLE_VALUE, "temp image file %lu\n", GetLastError());
            ok_hex(c.ImageCreate(s, ro, opt, op), ORO_E_IMAGE_HANDLE);

            /* a good handle: the operation starts, then fails with ORO_E_PROTECTED; the file stays empty */
            ok_hex(c.ImageCreate(s, f, opt, op), S_OK);
            ok(op != 0, "no operation id\n");
            ok_hex(WaitOp(c, op, st), S_OK);
            ok(st.State == ImageOpFailed && st.Status == ORO_E_PROTECTED, "create on a protected disk: state %lu status 0x%lx\n", st.State, st.Status);
            LARGE_INTEGER sz = {};
            GetFileSizeEx(f, &sz);
            ok(sz.QuadPart == 0, "the image file was touched (%I64d bytes)\n", sz.QuadPart);
            /* a finished operation can be cancelled (no effect) and still answers Status */
            ok_hex(c.ImageCancel(op), S_OK);
            ok_hex(c.ImageStatus(op, st), S_OK);
            ok_hex(c.ImageStatus(op + 1, st), HRESULT_FROM_WIN32(ERROR_NOT_FOUND));

            /* a stale revision fails before the protection check is even needed; a new id is issued */
            ImageSource stale = s;
            stale.Revision ^= 1;
            ULONG op2 = 0;
            ok_hex(c.ImageCreate(stale, f, opt, op2), S_OK);
            ok(op2 == op + 1, "operation ids %lu then %lu\n", op, op2);
            ok_hex(WaitOp(c, op2, st), S_OK);
            ok(st.State == ImageOpFailed && st.Status == ORO_E_CHANGED, "stale create: state %lu status 0x%lx\n", st.State, st.Status);
            ok_hex(c.ImageStatus(op, st), HRESULT_FROM_WIN32(ERROR_NOT_FOUND));   /* replaced */

            /* verify against the device takes a read-only handle and goes the same way */
            ok_hex(c.ImageVerify(stale, ro, op2), S_OK);
            ok_hex(WaitOp(c, op2, st), S_OK);
            ok(st.State == ImageOpFailed && st.Status == ORO_E_CHANGED, "stale verify: state %lu status 0x%lx\n", st.State, st.Status);

            /* restore: a one-sector raw image onto the protected disk is refused before the window */
            BYTE sector[512] = { 0x55 };
            DWORD put = 0;
            WriteFile(f, sector, sizeof(sector), &put, NULL);
            ChangeRequest r;
            r.Kind = ChangeKind::RestoreImage;
            r.Disk = prot->Id;
            r.Revision = LayoutRevision(*prot);
            r.Image = ro;
            LONG before = s_confirmCalls;
            ok_hex(c.ImageRestore(r, op), ORO_E_PROTECTED);
            ok(s_confirmCalls == before, "the window was asked to restore onto a protected disk\n");
            r.Revision ^= 1;
            ok_hex(c.ImageRestore(r, op), ORO_E_CHANGED);
            /* the restore needs a readable handle: a write-only one is refused */
            HANDLE wo = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            r.Image = wo;
            ok_hex(c.ImageRestore(r, op), ORO_E_IMAGE_HANDLE);
            CloseHandle(wo);
            /* a protected partition the same way */
            for (const Partition &p : prot->Parts)
                if (p.Kind != PartKind::Free && p.Kind != PartKind::Extended && PartIsProtected(snap, p))
                {
                    r.Image = ro;
                    r.Revision = LayoutRevision(*prot);
                    r.Offset = p.Offset;
                    r.Length = p.Length;
                    before = s_confirmCalls;
                    ok_hex(c.ImageRestore(r, op), ORO_E_PROTECTED);
                    ok(s_confirmCalls == before, "the window was asked to restore onto a protected partition\n");
                    break;
                }
            /* the client-side kind check */
            r.Kind = ChangeKind::EraseDisk;
            ok_hex(c.ImageRestore(r, op), E_INVALIDARG);

            CloseHandle(ro);
            CloseHandle(f);
            DeleteFileW(path);
        }
    }
    c.Close();
    ok(WaitForSingleObject(t, 10000) == WAIT_OBJECT_0, "server did not end after the client left\n");
    ok_int(a.Result, 0);
    CloseHandle(t);
    CloseHandle(self);
}

static void TestNoConfirm(void)
{
    /* a server without a confirmation window refuses every destructive verb */
    ServerArgs a = { NewPipeName(), GetCurrentProcessId(), -1, true };
    HANDLE t = StartServer(a);
    HANDLE self = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentProcessId());
    Client c;
    if (SUCCEEDED(c.Connect(a.Name.c_str(), self, 10000)))
    {
        ChangeRequest r;
        r.Kind = ChangeKind::DeletePartition;
        r.FileSystem = L"NTFS";
        ok_hex(c.Change(r), HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED));
        /* an image restore with a good handle is refused the same way, before any proposal */
        WCHAR dir[MAX_PATH], path[MAX_PATH];
        GetTempPathW(ARRAYSIZE(dir), dir);
        _snwprintf(path, ARRAYSIZE(path), L"%sorostor-noconfirm-%lu.img", dir, GetCurrentProcessId());
        HANDLE f = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        Snapshot snap;
        Enumerate(snap);
        ULONG op = 0;
        r.Kind = ChangeKind::RestoreImage;
        r.Image = f;
        if (!snap.Disks.empty())
            r.Disk = snap.Disks[0].Id;
        ok_hex(c.ImageRestore(r, op), HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED));
        CloseHandle(f);
        DeleteFileW(path);
    }
    c.Close();
    WaitForSingleObject(t, 10000);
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
    TestImageOps();
    TestNoConfirm();
    TestMalformed();
    TestWrongClient();
}
