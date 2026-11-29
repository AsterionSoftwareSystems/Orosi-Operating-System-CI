/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Elevated broker: pipe server with identity checks, client, read-only verbs
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ostorint.h"
#include "orobroker.h"

#include <winuser.h>
#include <sddl.h>
#include <strsafe.h>

namespace orostor
{
namespace broker
{

static const wchar_t PipePrefix[] = L"Orosi.DiskUtility.";

bool ValidPipeName(const wchar_t *name)
{
    size_t prefix = wcslen(PipePrefix);
    if (!name || wcsncmp(name, PipePrefix, prefix) != 0 || wcslen(name) != prefix + 32)
        return false;
    for (const wchar_t *p = name + prefix; *p; p++)
        if (!((*p >= L'0' && *p <= L'9') || (*p >= L'a' && *p <= L'f')))
            return false;
    return true;
}

std::wstring NewPipeName()
{
    typedef BOOLEAN (WINAPI *PGENRANDOM)(PVOID, ULONG);
    PGENRANDOM gen = (PGENRANDOM)(void *)GetProcAddress(LoadLibraryW(L"advapi32.dll"), "SystemFunction036");
    BYTE r[16] = {};
    WCHAR hex[33];

    if (!gen || !gen(r, sizeof(r)))
        return std::wstring();
    for (int i = 0; i < 16; i++)
        StringCchPrintfW(hex + i * 2, 3, L"%02x", r[i]);
    return std::wstring(PipePrefix) + hex;
}

static void CopyString(WCHAR *dst, size_t cch, const std::wstring &src)
{
    StringCchCopyNW(dst, cch, src.c_str(), src.size());
}

void ToWire(const DiskIdentity &id, WireKey &out)
{
    ZeroMemory(&out, sizeof(out));
    CopyString(out.InstanceId, ARRAYSIZE(out.InstanceId), id.InstanceId);
    CopyString(out.Serial, ARRAYSIZE(out.Serial), id.Serial);
    out.Number = id.Number;
    out.Style = (ULONG)id.Style;
    out.GptId = id.GptId;
    out.MbrSignature = id.MbrSignature;
    out.Size = id.Size;
}

bool FromWire(const WireKey &in, DiskIdentity &out)
{
    if (wcsnlen(in.InstanceId, ARRAYSIZE(in.InstanceId)) == ARRAYSIZE(in.InstanceId) ||
        wcsnlen(in.Serial, ARRAYSIZE(in.Serial)) == ARRAYSIZE(in.Serial) ||
        in.Style > PARTITION_STYLE_RAW)
        return false;
    out.InstanceId = in.InstanceId;
    out.Serial = in.Serial;
    out.Number = in.Number;
    out.Style = (PARTITION_STYLE)in.Style;
    out.GptId = in.GptId;
    out.MbrSignature = in.MbrSignature;
    out.Size = in.Size;
    return true;
}

/* ---------------- server ---------------- */

static std::wstring ImagePath(HANDLE process)
{
    WCHAR path[MAX_PATH * 2];
    DWORD len = ARRAYSIZE(path);
    if (!QueryFullProcessImageNameW(process, 0, path, &len))
        return std::wstring();
    return std::wstring(path, len);
}

/* D:P(A;;GA;;;<caller user SID>) with a medium mandatory label, so the unelevated client
   (same user, medium IL) can open it and nobody else can */
static PSECURITY_DESCRIPTOR CallerOnlySd(HANDLE process)
{
    HANDLE token;
    PSECURITY_DESCRIPTOR sd = NULL;

    if (!OpenProcessToken(process, TOKEN_QUERY, &token))
        return NULL;
    BYTE buf[256];
    DWORD len;
    LPWSTR sid = NULL;
    if (GetTokenInformation(token, TokenUser, buf, sizeof(buf), &len) &&
        ConvertSidToStringSidW(((TOKEN_USER *)buf)->User.Sid, &sid))
    {
        /* NETWORK denied first, until kernel32 honours PIPE_REJECT_REMOTE_CLIENTS */
        std::wstring sddl = std::wstring(L"D:P(D;;GA;;;NU)(A;;GA;;;") + sid + L")S:(ML;;NW;;;ME)";
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, NULL))
            sd = NULL;
        LocalFree(sid);
    }
    CloseHandle(token);
    return sd;
}

static const Disk *FindKey(const Snapshot &snap, const WireKey &key, DWORD &status)
{
    DiskIdentity id;
    if (!FromWire(key, id))
    {
        status = ERROR_INVALID_DATA;
        return nullptr;
    }
    for (const Disk &d : snap.Disks)
        if (SameDevice(d.Id, id))
            return &d;
    status = ERROR_DEV_NOT_EXIST;   /* gone or changed since the client looked */
    return nullptr;
}

static DWORD Handle1(const BYTE *msg, DWORD size, std::vector<BYTE> &reply, ConfirmFn confirm, void *ctx)
{
    const Header *h = (const Header *)msg;

    if (size < sizeof(Header) || h->Magic != Magic || h->Version != Version || h->Size != size)
        return ERROR_INVALID_DATA;

    switch (h->Verb)
    {
        case VerbHello:
        {
            if (size != sizeof(Header))
                return ERROR_INVALID_DATA;
            reply.assign(sizeof(HelloReply), 0);
            ((HelloReply *)reply.data())->BrokerPid = GetCurrentProcessId();
            return ERROR_SUCCESS;
        }
        case VerbQuerySmart:
        {
            if (size != sizeof(KeyRequest))
                return ERROR_INVALID_DATA;
            Snapshot snap;
            Enumerate(snap);
            DWORD status = ERROR_SUCCESS;
            const Disk *d = FindKey(snap, ((const KeyRequest *)msg)->Key, status);
            if (!d)
                return status;
            Field<AtaSmart> f = QueryAtaSmart(*d);
            reply.assign(sizeof(SmartReply), 0);
            SmartReply *r = (SmartReply *)reply.data();
            r->State = (ULONG)f.State;
            r->Error = f.Error;
            r->Smart = f.Value;
            StringCchCopyW(r->Contract, ARRAYSIZE(r->Contract), f.Contract ? f.Contract : L"");
            return ERROR_SUCCESS;
        }
        case VerbReadBench:
        {
            if (size != sizeof(BenchRequest))
                return ERROR_INVALID_DATA;
            const BenchRequest *q = (const BenchRequest *)msg;
            Snapshot snap;
            Enumerate(snap);
            DWORD status = ERROR_SUCCESS;
            const Disk *d = FindKey(snap, q->Key, status);
            if (!d)
                return status;
            BenchResult b;
            HRESULT hr = ReadBenchmark(*d, q->Block, q->Total, q->Offset, b);
            if (FAILED(hr))
                return HRESULT_FACILITY(hr) == FACILITY_WIN32 ? HRESULT_CODE(hr) : ERROR_INVALID_PARAMETER;
            reply.assign(sizeof(BenchReply), 0);
            BenchReply *r = (BenchReply *)reply.data();
            r->Bytes = b.Bytes;
            r->Microseconds = b.Microseconds;
            r->Ios = b.Ios;
            return ERROR_SUCCESS;
        }
    }
    if (h->Verb == VerbSetLabel || h->Verb == VerbAssignLetter || h->Verb == VerbRemoveLetter ||
        h->Verb == VerbChangeLetter)
    {
        if (size != sizeof(VolumeRequest))
            return ERROR_INVALID_DATA;
        const VolumeRequest *q = (const VolumeRequest *)msg;
        VolumeTarget t;
        size_t glen = wcsnlen(q->GuidPath, ARRAYSIZE(q->GuidPath));
        if (!FromWire(q->Key, t.Disk) || glen == ARRAYSIZE(q->GuidPath) ||
            wcsnlen(q->Label, ARRAYSIZE(q->Label)) == ARRAYSIZE(q->Label) ||
            glen < 12 || wcsncmp(q->GuidPath, L"\\\\?\\Volume{", 11) != 0 || q->GuidPath[glen - 1] != L'\\')
            return ERROR_INVALID_DATA;
        t.GuidPath = q->GuidPath;
        t.Offset = q->Offset;
        HRESULT hr = h->Verb == VerbSetLabel ? orostor::SetLabel(t, q->Label)
                   : h->Verb == VerbAssignLetter ? orostor::AssignLetter(t, q->Letter)
                   : h->Verb == VerbChangeLetter ? orostor::ChangeLetter(t, q->Letter, q->Label[0])
                   : orostor::RemoveLetter(t, q->Letter);
        /* a failure HRESULT travels as is; HRESULT_FROM_WIN32 leaves it unchanged on the client */
        return SUCCEEDED(hr) ? ERROR_SUCCESS : (DWORD)hr;
    }
    if (h->Verb == VerbVerify)
    {
        if (size != sizeof(VolumeRequest))
            return ERROR_INVALID_DATA;
        const VolumeRequest *q = (const VolumeRequest *)msg;
        VolumeTarget t;
        size_t glen = wcsnlen(q->GuidPath, ARRAYSIZE(q->GuidPath));
        if (!FromWire(q->Key, t.Disk) || glen == ARRAYSIZE(q->GuidPath) || glen < 12 ||
            wcsncmp(q->GuidPath, L"\\\\?\\Volume{", 11) != 0 || q->GuidPath[glen - 1] != L'\\')
            return ERROR_INVALID_DATA;
        t.GuidPath = q->GuidPath;
        t.Offset = q->Offset;
        VerifyResult v;
        HRESULT hr = VerifyVolume(t, v);
        if (FAILED(hr))
            return (DWORD)hr;
        reply.assign(sizeof(VerifyReply), 0);
        VerifyReply *r = (VerifyReply *)reply.data();
        r->Completed = v.Completed;
        r->Clean = v.Clean;
        r->Status = v.Status;
        r->DirtyState = (ULONG)v.Dirty.State;
        r->Dirty = v.Dirty.Value;
        r->TempLetter = v.TempLetter;
        r->InUse = v.InUse;
        r->SystemVolume = v.SystemVolume;
        StringCchCopyW(r->FileSystem, ARRAYSIZE(r->FileSystem), v.FileSystem.c_str());
        std::wstring text;
        for (const std::wstring &l : v.Lines)
            text += l + L"\n";
        StringCchCopyNW(r->Text, ARRAYSIZE(r->Text), text.c_str(), text.size());
        r->TextChars = (ULONG)wcslen(r->Text);
        return ERROR_SUCCESS;
    }
    if (h->Verb == VerbChange)
    {
        if (size != sizeof(ChangeWire))
            return ERROR_INVALID_DATA;
        const ChangeWire *q = (const ChangeWire *)msg;
        ChangeRequest r;
        if (!FromWire(q->Key, r.Disk) || q->Kind < 1 || q->Kind > ChangeKindLast || (q->Style != PARTITION_STYLE_GPT && q->Style != PARTITION_STYLE_MBR) ||
            wcsnlen(q->FileSystem, ARRAYSIZE(q->FileSystem)) == ARRAYSIZE(q->FileSystem) ||
            wcsnlen(q->Label, ARRAYSIZE(q->Label)) == ARRAYSIZE(q->Label) ||
            wcsnlen(q->Path, ARRAYSIZE(q->Path)) == ARRAYSIZE(q->Path))
            return ERROR_INVALID_DATA;
        r.Kind = (ChangeKind)q->Kind;
        r.Path = q->Path;
        r.Revision = q->Revision;
        r.Offset = q->Offset;
        r.Length = q->Length;
        r.FileSystem = q->FileSystem;
        r.Label = q->Label;
        r.Letter = q->Letter;
        r.Quick = q->Quick != FALSE;
        r.Style = (PARTITION_STYLE)q->Style;

        /* no confirmation callback, no destructive verb (no skip, ARCH 3.5) */
        if (!confirm)
            return ERROR_ACCESS_DENIED;
        Proposal p;
        HRESULT hr = ProposeChange(r, p);
        if (SUCCEEDED(hr) && !confirm(r, p, ctx))
            hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        DiskIdentity rekeyed;
        bool hasKey = false;
        if (SUCCEEDED(hr))
        {
            hasKey = true;
            rekeyed.Number = (ULONG)-1;
            hr = ExecuteChange(r, &rekeyed);
            hasKey = rekeyed.Number != (ULONG)-1;
        }
        if (FAILED(hr))
            return (DWORD)hr;
        reply.assign(sizeof(ChangeReply), 0);
        ChangeReply *cr = (ChangeReply *)reply.data();
        cr->Rekeyed = hasKey;
        if (hasKey)
            ToWire(rekeyed, cr->NewKey);
        return ERROR_SUCCESS;
    }
    return ERROR_INVALID_FUNCTION;
}

/* Waits for overlapped I/O, the caller's exit or the timeout. Returns ERROR_SUCCESS with the
   byte count, or the reason it stopped. */
static DWORD WaitIo(HANDLE pipe, OVERLAPPED &ov, HANDLE caller, DWORD timeout, DWORD &bytes)
{
    HANDLE wait[2] = { ov.hEvent, caller };
    DWORD w = WaitForMultipleObjects(2, wait, FALSE, timeout);
    if (w != WAIT_OBJECT_0)
    {
        CancelIo(pipe);
        GetOverlappedResult(pipe, &ov, &bytes, TRUE);
        return w == WAIT_OBJECT_0 + 1 ? ERROR_PROCESS_ABORTED : ERROR_TIMEOUT;
    }
    if (!GetOverlappedResult(pipe, &ov, &bytes, FALSE))
        return GetLastError();
    return ERROR_SUCCESS;
}

static bool SelfElevated()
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

int RunServer(const wchar_t *pipeName, DWORD callerPid, DWORD idleMs, bool requireElevated,
              ConfirmFn confirm, void *confirmContext)
{
    if (!ValidPipeName(pipeName) || !callerPid)
        return 2;
    if (requireElevated && !SelfElevated())
        return 11;      /* a broker that is not elevated has nothing to offer: refuse to serve */
    if (requireElevated)
        SweepTempLetters();

    Handle caller(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, callerPid));
    if (!caller.Valid())
        return 3;

    /* the caller must be this very program */
    WCHAR self[MAX_PATH * 2];
    DWORD selfLen = GetModuleFileNameW(NULL, self, ARRAYSIZE(self));
    std::wstring callerImage = ImagePath(caller.Get());
    if (!selfLen || callerImage.empty() || _wcsicmp(callerImage.c_str(), self) != 0)
        return 4;

    PSECURITY_DESCRIPTOR sd = CallerOnlySd(caller.Get());
    if (!sd)
        return 5;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), sd, FALSE };
    std::wstring path = std::wstring(L"\\\\.\\pipe\\") + pipeName;
    Handle pipe(CreateNamedPipeW(path.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
                                 PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                 1, MaxMessage, MaxMessage, 0, &sa));
    LocalFree(sd);
    if (!pipe.Valid())
        return 6;

    Handle event(CreateEventW(NULL, TRUE, FALSE, NULL));
    OVERLAPPED ov = {};
    ov.hEvent = event.Get();
    DWORD bytes = 0;

    if (!ConnectNamedPipe(pipe.Get(), &ov))
    {
        DWORD err = GetLastError();
        if (err == ERROR_IO_PENDING)
            err = WaitIo(pipe.Get(), ov, caller.Get(), 60000, bytes);
        else if (err == ERROR_PIPE_CONNECTED)
            err = ERROR_SUCCESS;
        if (err != ERROR_SUCCESS)
            return 7;
    }

    ULONG clientPid = 0;
    if (!GetNamedPipeClientProcessId(pipe.Get(), &clientPid) || clientPid != callerPid)
    {
        DisconnectNamedPipe(pipe.Get());
        return 8;
    }

    std::vector<BYTE> msg(MaxMessage), reply;
    for (;;)
    {
        ResetEvent(ov.hEvent);
        bytes = 0;
        DWORD err = ERROR_SUCCESS;
        if (!ReadFile(pipe.Get(), msg.data(), MaxMessage, &bytes, &ov))
        {
            err = GetLastError();
            if (err == ERROR_IO_PENDING)
                err = WaitIo(pipe.Get(), ov, caller.Get(), idleMs, bytes);
        }
        else if (!GetOverlappedResult(pipe.Get(), &ov, &bytes, TRUE))
        {
            err = GetLastError();
        }
        if (err == ERROR_BROKEN_PIPE || err == ERROR_PROCESS_ABORTED || err == ERROR_TIMEOUT)
            break;                  /* client gone, caller gone, or idle: normal end */
        if (err != ERROR_SUCCESS)
            return 9;               /* includes ERROR_MORE_DATA: oversized message */

        reply.clear();
        DWORD status = Handle1(msg.data(), bytes, reply, confirm, confirmContext);
        if (status == ERROR_INVALID_DATA)
            return 10;              /* malformed: drop the connection, end */
        if (reply.empty())
            reply.assign(sizeof(Header), 0);
        Header *rh = (Header *)reply.data();
        rh->Magic = Magic;
        rh->Version = Version;
        rh->Verb = ((const Header *)msg.data())->Verb;
        rh->Size = (ULONG)reply.size();
        rh->Status = status;

        ResetEvent(ov.hEvent);
        if (!WriteFile(pipe.Get(), reply.data(), (DWORD)reply.size(), &bytes, &ov))
        {
            err = GetLastError();
            if (err == ERROR_IO_PENDING)
                err = WaitIo(pipe.Get(), ov, caller.Get(), 30000, bytes);
            if (err != ERROR_SUCCESS)
                break;
        }
    }
    DisconnectNamedPipe(pipe.Get());
    return 0;
}

/* ---------------- client ---------------- */

Client::Client() : Pipe(INVALID_HANDLE_VALUE)
{
    InitializeCriticalSection(&Lock);
}

Client::~Client()
{
    Close();
    DeleteCriticalSection(&Lock);
}

void Client::Close()
{
    EnterCriticalSection(&Lock);
    if (Pipe != INVALID_HANDLE_VALUE)
        CloseHandle(Pipe);
    Pipe = INVALID_HANDLE_VALUE;
    LeaveCriticalSection(&Lock);
}

HRESULT Client::Connect(const wchar_t *pipeName, HANDLE serverProcess, DWORD timeoutMs)
{
    if (!ValidPipeName(pipeName) || !serverProcess)
        return E_INVALIDARG;
    Close();

    std::wstring path = std::wstring(L"\\\\.\\pipe\\") + pipeName;
    DWORD start = GetTickCount();
    HANDLE h = INVALID_HANDLE_VALUE;

    for (;;)
    {
        /* identification by default; impersonation only on the separate fallback connection
           for ImpersonateNamedPipeClient file opens, when that lands (ARCH 3.3) */
        h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                        SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (h != INVALID_HANDLE_VALUE)
            break;
        DWORD err = GetLastError();
        if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PIPE_BUSY)
            return HRESULT_FROM_WIN32(err);
        if (WaitForSingleObject(serverProcess, 0) == WAIT_OBJECT_0)
            return HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED);
        if (GetTickCount() - start > timeoutMs)
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        if (err == ERROR_PIPE_BUSY)
            WaitNamedPipeW(path.c_str(), 250);
        else
            Sleep(100);
    }

    /* the pipe must be served by the process we started, not by a squatter */
    ULONG serverPid = 0;
    if (!GetNamedPipeServerProcessId(h, &serverPid) || serverPid != GetProcessId(serverProcess))
    {
        CloseHandle(h);
        return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    }
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(h, &mode, NULL, NULL))
    {
        DWORD err = GetLastError();
        CloseHandle(h);
        return HRESULT_FROM_WIN32(err);
    }
    EnterCriticalSection(&Lock);
    Pipe = h;
    LeaveCriticalSection(&Lock);
    return S_OK;
}

HRESULT Client::Call(const void *request, DWORD requestSize, void *reply, DWORD replySize)
{
    HRESULT hr = S_OK;
    DWORD got = 0;

    EnterCriticalSection(&Lock);
    if (Pipe == INVALID_HANDLE_VALUE)
        hr = HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED);
    else if (!TransactNamedPipe(Pipe, (LPVOID)request, requestSize, reply, replySize, &got, NULL))
        hr = HRESULT_FROM_WIN32(GetLastError());
    LeaveCriticalSection(&Lock);
    if (FAILED(hr))
        return hr;

    const Header *h = (const Header *)reply;
    const Header *q = (const Header *)request;
    if (got < sizeof(Header) || h->Magic != Magic || h->Version != Version || h->Size != got || h->Verb != q->Verb)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    if (h->Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(h->Status);
    if (got != replySize)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    return S_OK;
}

static void Fill(Header &h, ULONG verb, ULONG size)
{
    h.Magic = Magic;
    h.Version = Version;
    h.Verb = verb;
    h.Size = size;
    h.Status = 0;
}

HRESULT Client::Hello(DWORD &brokerPid)
{
    Header q;
    HelloReply r = {};
    Fill(q, VerbHello, sizeof(q));
    HRESULT hr = Call(&q, sizeof(q), &r, sizeof(r));
    brokerPid = SUCCEEDED(hr) ? r.BrokerPid : 0;
    return hr;
}

/* Contract names come back as text; keep the ones we know as static strings */
static const wchar_t *KnownContract(const WCHAR *c)
{
    static const wchar_t *known[] = { L"SMART_RCV_DRIVE_DATA", L"SMART_GET_VERSION",
                                      L"SMART_SEND_DRIVE_COMMAND (RETURN SMART STATUS)" };
    for (const wchar_t *k : known)
        if (wcscmp(c, k) == 0)
            return k;
    return L"SMART (broker)";
}

HRESULT Client::QuerySmart(const Disk &disk, Field<AtaSmart> &out)
{
    KeyRequest q = {};
    SmartReply r = {};
    Fill(q.H, VerbQuerySmart, sizeof(q));
    ToWire(disk.Id, q.Key);
    HRESULT hr = Call(&q, sizeof(q), &r, sizeof(r));
    if (FAILED(hr))
        return hr;
    r.Contract[ARRAYSIZE(r.Contract) - 1] = 0;
    if (r.State == (ULONG)Avail::Ok)
        out.Set(r.Smart);
    else
    {
        out.Fail(r.Error ? r.Error : ERROR_NOT_SUPPORTED, KnownContract(r.Contract));
    }
    return S_OK;
}

HRESULT Client::ReadBench(const Disk &disk, ULONG block, ULONGLONG total, ULONGLONG offset, BenchResult &out)
{
    BenchRequest q = {};
    BenchReply r = {};
    Fill(q.H, VerbReadBench, sizeof(q));
    ToWire(disk.Id, q.Key);
    q.Block = block;
    q.Total = total;
    q.Offset = offset;
    HRESULT hr = Call(&q, sizeof(q), &r, sizeof(r));
    if (FAILED(hr))
        return hr;
    out.Bytes = r.Bytes;
    out.Microseconds = r.Microseconds;
    out.Ios = r.Ios;
    return S_OK;
}

static HRESULT VolumeCall(Client &c, ULONG verb, const VolumeTarget &t, const std::wstring &label, wchar_t letter)
{
    VolumeRequest q = {};
    Header r = {};
    if (t.GuidPath.size() >= ARRAYSIZE(q.GuidPath) || label.size() >= ARRAYSIZE(q.Label))
        return E_INVALIDARG;
    Fill(q.H, verb, sizeof(q));
    ToWire(t.Disk, q.Key);
    StringCchCopyW(q.GuidPath, ARRAYSIZE(q.GuidPath), t.GuidPath.c_str());
    q.Offset = t.Offset;
    StringCchCopyW(q.Label, ARRAYSIZE(q.Label), label.c_str());
    q.Letter = letter;
    return c.Call(&q, sizeof(q), &r, sizeof(r));
}

HRESULT Client::SetLabel(const VolumeTarget &target, const std::wstring &label)
{
    if (label.size() > 32)
        return HRESULT_FROM_WIN32(ERROR_LABEL_TOO_LONG);     /* the contract, not the wire size */
    return VolumeCall(*this, VerbSetLabel, target, label, 0);
}

HRESULT Client::AssignLetter(const VolumeTarget &target, wchar_t letter)
{
    return VolumeCall(*this, VerbAssignLetter, target, std::wstring(), letter);
}

HRESULT Client::RemoveLetter(const VolumeTarget &target, wchar_t letter)
{
    return VolumeCall(*this, VerbRemoveLetter, target, std::wstring(), letter);
}

HRESULT Client::ChangeLetter(const VolumeTarget &target, wchar_t oldLetter, wchar_t newLetter)
{
    return VolumeCall(*this, VerbChangeLetter, target, std::wstring(1, newLetter), oldLetter);
}

HRESULT Client::Verify(const VolumeTarget &t, VerifyResult &out)
{
    VolumeRequest q = {};
    std::vector<BYTE> buf(sizeof(VerifyReply), 0);
    if (t.GuidPath.size() >= ARRAYSIZE(q.GuidPath))
        return E_INVALIDARG;
    Fill(q.H, VerbVerify, sizeof(q));
    ToWire(t.Disk, q.Key);
    StringCchCopyW(q.GuidPath, ARRAYSIZE(q.GuidPath), t.GuidPath.c_str());
    q.Offset = t.Offset;
    HRESULT hr = Call(&q, sizeof(q), buf.data(), (DWORD)buf.size());
    if (FAILED(hr))
        return hr;
    const VerifyReply *r = (const VerifyReply *)buf.data();
    out = VerifyResult();
    out.Completed = r->Completed != 0;
    out.Clean = r->Clean != 0;
    out.Status = r->Status;
    if ((Avail)r->DirtyState == Avail::Ok)
        out.Dirty.Set(r->Dirty != 0);
    else
        out.Dirty.Fail(r->DirtyState == (ULONG)Avail::AccessDenied ? ERROR_ACCESS_DENIED : ERROR_NOT_SUPPORTED,
                       L"FSCTL_IS_VOLUME_DIRTY");
    out.TempLetter = r->TempLetter != 0;
    out.InUse = r->InUse != 0;
    out.SystemVolume = r->SystemVolume != 0;
    out.FileSystem.assign(r->FileSystem, wcsnlen(r->FileSystem, ARRAYSIZE(r->FileSystem)));
    std::wstring text(r->Text, wcsnlen(r->Text, ARRAYSIZE(r->Text)));
    for (size_t pos = 0; pos < text.size();)
    {
        size_t end = text.find(L'\n', pos);
        if (end == std::wstring::npos)
            end = text.size();
        if (end > pos)
            out.Lines.push_back(text.substr(pos, end - pos));
        pos = end + 1;
    }
    return S_OK;
}

HRESULT Client::Change(const ChangeRequest &r, DiskIdentity *rekeyed)
{
    ChangeWire q = {};
    ChangeReply reply = {};
    if (r.FileSystem.size() >= ARRAYSIZE(q.FileSystem) || r.Label.size() >= ARRAYSIZE(q.Label) ||
        r.Path.size() >= ARRAYSIZE(q.Path))
        return E_INVALIDARG;
    Fill(q.H, VerbChange, sizeof(q));
    ToWire(r.Disk, q.Key);
    q.Revision = r.Revision;
    q.Kind = (ULONG)r.Kind;
    q.Offset = r.Offset;
    q.Length = r.Length;
    StringCchCopyW(q.FileSystem, ARRAYSIZE(q.FileSystem), r.FileSystem.c_str());
    StringCchCopyW(q.Label, ARRAYSIZE(q.Label), r.Label.c_str());
    q.Letter = r.Letter;
    q.Quick = r.Quick ? TRUE : FALSE;
    q.Style = (ULONG)r.Style;
    StringCchCopyW(q.Path, ARRAYSIZE(q.Path), r.Path.c_str());
    HRESULT hr = Call(&q, sizeof(q), &reply, sizeof(reply));
    if (SUCCEEDED(hr) && reply.Rekeyed && rekeyed)
        FromWire(reply.NewKey, *rekeyed);
    return hr;
}

} /* namespace broker */
} /* namespace orostor */
