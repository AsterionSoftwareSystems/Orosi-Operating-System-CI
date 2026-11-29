/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Elevated broker: pipe protocol, server loop and client (read-only verbs)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#include "orostor.h"

namespace orostor
{

/* Raw-device read benchmark. Only timings leave the broker, never the data read. */
struct BenchResult
{
    ULONGLONG Bytes = 0;
    ULONGLONG Microseconds = 0;
    ULONG Ios = 0;
};

/* Needs GENERIC_READ on the device (administrator). block: power of two, 4 KiB..8 MiB, a
   multiple of the sector size; total: block..1 GiB; offset: block-aligned, inside the disk. */
HRESULT ReadBenchmark(const Disk &disk, ULONG block, ULONGLONG total, ULONGLONG offset, BenchResult &out);

/* ATA SMART on a read/write handle (administrator) */
Field<AtaSmart> QueryAtaSmart(const Disk &disk);

namespace broker
{

const ULONG Magic = 0x3155444F;     /* "ODU1" */
const ULONG Version = 1;
const DWORD MaxMessage = 64 * 1024;     /* a verify report carries the checker's text */
const DWORD IdleTimeoutMs = 5 * 60 * 1000;

/* Rulings (Dwight, ARCH 3.4): a destructive or forced verb is confirmed afresh in the broker's
   own window every time, never cached; no message field may skip that confirmation; the broker
   window never takes focus or input from the client. */
enum Verb : ULONG
{
    VerbHello = 1,
    VerbQuerySmart = 2,     /* read-only, no confirmation (ARCH 3.1) */
    VerbReadBench = 3,      /* read-only, no confirmation; returns timings only */
    VerbVerify = 4,         /* read-only file system check, no confirmation */
    VerbSetLabel = 10,      /* non-destructive changes: no confirmation window (ARCH 3.4) */
    VerbAssignLetter = 11,
    VerbRemoveLetter = 12,
    VerbChangeLetter = 13,  /* Letter = old, Label[0] = new */
    VerbChange = 20,        /* destructive: propose -> broker window -> execute, in one request */
};

/* Shows the broker's own confirmation window for p and returns true only when the user
   typed the confirmation and pressed the destructive button. Called for every destructive
   request, fresh each time. */
typedef bool (*ConfirmFn)(const ChangeRequest &request, const Proposal &p, void *context);

#pragma pack(push, 8)
struct Header
{
    ULONG Magic;
    ULONG Version;
    ULONG Verb;
    ULONG Size;         /* whole message */
    DWORD Status;       /* reply: Win32 error, ERROR_SUCCESS when the verb ran */
};

/* What the client saw; the broker re-enumerates and refuses any difference (ARCH 4.6) */
struct WireKey
{
    WCHAR InstanceId[200];
    WCHAR Serial[64];
    ULONG Number;
    ULONG Style;
    GUID GptId;
    ULONG MbrSignature;
    ULONGLONG Size;
};

struct HelloReply
{
    Header H;
    ULONG BrokerPid;
};

struct KeyRequest
{
    Header H;
    WireKey Key;
};

struct SmartReply
{
    Header H;
    ULONG State;        /* orostor::Avail */
    DWORD Error;
    AtaSmart Smart;
    WCHAR Contract[64];
};

struct BenchRequest
{
    Header H;
    WireKey Key;
    ULONG Block;
    ULONGLONG Total;
    ULONGLONG Offset;
};

struct VolumeRequest
{
    Header H;
    WireKey Key;
    WCHAR GuidPath[64];
    ULONGLONG Offset;
    WCHAR Label[34];
    WCHAR Letter;
};

struct ChangeWire
{
    Header H;
    WireKey Key;
    ULONGLONG Revision;
    ULONG Kind;
    ULONGLONG Offset;
    ULONGLONG Length;
    WCHAR FileSystem[8];
    WCHAR Label[34];
    WCHAR Letter;
    BOOLEAN Quick;
    ULONG Style;        /* EraseDisk / InitializeDisk */
    WCHAR Path[MAX_PATH];   /* AddPath / RemovePath / ChangePath */
};

struct ChangeReply
{
    Header H;
    ULONG Rekeyed;      /* erase / initialize: the disk's new identity */
    WireKey NewKey;
};

struct VerifyReply
{
    Header H;
    ULONG Completed;
    ULONG Clean;
    DWORD Status;
    ULONG DirtyState;   /* orostor::Avail */
    ULONG Dirty;
    ULONG TempLetter;
    ULONG InUse;
    ULONG SystemVolume;
    WCHAR FileSystem[16];
    ULONG TextChars;
    WCHAR Text[30000];  /* lines joined with newlines, cut at the end if longer */
};

struct BenchReply
{
    Header H;
    ULONGLONG Bytes;
    ULONGLONG Microseconds;
    ULONG Ios;
};
#pragma pack(pop)

/* Pipe names the broker accepts: "Orosi.DiskUtility." plus 32 hex digits */
bool ValidPipeName(const wchar_t *name);
std::wstring NewPipeName();

void ToWire(const DiskIdentity &id, WireKey &out);
bool FromWire(const WireKey &in, DiskIdentity &out);

/* The elevated side. Creates the pipe as server (first instance, local, SD = the caller's
   user SID with a medium integrity label), accepts exactly one client whose PID is callerPid
   and whose image is this process's image, serves until the client or the caller exits or
   the idle timeout. Returns a process exit code (0 = normal end, 11 = not elevated).
   diskutil.exe /broker always passes requireElevated; only the in-process protocol tests
   pass false. */
int RunServer(const wchar_t *pipeName, DWORD callerPid, DWORD idleMs, bool requireElevated,
              ConfirmFn confirm, void *confirmContext);   /* confirm NULL: destructive verbs refused */

class Client
{
public:
    Client();
    ~Client();
    Client(const Client &) = delete;
    Client &operator=(const Client &) = delete;

    /* Connects to the broker started as serverProcess (from ShellExecuteEx with
       SEE_MASK_NOCLOSEPROCESS) and checks the pipe server is that process. Takes no
       ownership of serverProcess. */
    HRESULT Connect(const wchar_t *pipeName, HANDLE serverProcess, DWORD timeoutMs);
    void Close();
    bool Connected() const { return Pipe != INVALID_HANDLE_VALUE; }

    HRESULT Hello(DWORD &brokerPid);
    HRESULT QuerySmart(const Disk &disk, Field<AtaSmart> &out);
    HRESULT ReadBench(const Disk &disk, ULONG block, ULONGLONG total, ULONGLONG offset, BenchResult &out);
    HRESULT SetLabel(const VolumeTarget &target, const std::wstring &label);
    HRESULT AssignLetter(const VolumeTarget &target, wchar_t letter);
    HRESULT RemoveLetter(const VolumeTarget &target, wchar_t letter);
    HRESULT ChangeLetter(const VolumeTarget &target, wchar_t oldLetter, wchar_t newLetter);
    /* blocks until the user answered the broker's window and the change ran */
    HRESULT Change(const ChangeRequest &request, DiskIdentity *rekeyed = nullptr);
    HRESULT Verify(const VolumeTarget &target, VerifyResult &out);

    /* Raw message exchange; exposed for protocol tests */
    HRESULT Call(const void *request, DWORD requestSize, void *reply, DWORD replySize);

private:
    HANDLE Pipe;
    CRITICAL_SECTION Lock;
};

} /* namespace broker */
} /* namespace orostor */
