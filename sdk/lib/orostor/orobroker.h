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

/* Rules: a destructive or forced verb is confirmed afresh in the broker's
   own window every time, never cached; no message field may skip that confirmation; the broker
   window never takes focus or input from the client. */
enum Verb : ULONG
{
    VerbHello = 1,
    VerbQuerySmart = 2,     /* read-only, no confirmation */
    VerbReadBench = 3,      /* read-only, no confirmation; returns timings only */
    VerbVerify = 4,         /* read-only file system check, no confirmation */
    VerbSetLabel = 10,      /* non-destructive changes: no confirmation window */
    VerbAssignLetter = 11,
    VerbRemoveLetter = 12,
    VerbChangeLetter = 13,  /* Letter = old, Label[0] = new */
    VerbChange = 20,        /* destructive: propose -> broker window -> execute, in one request */
    /* Image operations (IMAGES.md 4): start, then poll; one per broker at a time. The image file is
       the client's own handle, duplicated here. Status and Cancel can start nothing. */
    VerbImageCreate = 30,   /* read-only: locks the source volumes, no window */
    VerbImageRestore = 31,  /* destructive: propose -> broker window -> the worker starts */
    VerbImageVerifyDevice = 32,
    VerbImageStatus = 33,
    VerbImageCancel = 34,
};
/* While an image operation runs, VerbChange, the volume verbs and VerbVerify answer ERROR_BUSY: one
   write at a time per broker, so a change confirmed in a second window cannot interleave with a restore */

enum ImageOpState : ULONG { ImageOpRunning = 1, ImageOpDone = 2, ImageOpFailed = 3, ImageOpCancelled = 4 };

struct ImageOperationStatus
{
    ULONG State = 0;            /* ImageOpState */
    HRESULT Status = S_OK;      /* when failed */
    ImageProgress Progress;
    ImageResult Result;         /* when done, failed or cancelled */
    bool Rekeyed = false;       /* a restore onto a disk: the disk's new identity */
    DiskIdentity NewKey;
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

/* What the client saw; the broker re-enumerates and refuses any difference */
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
    WCHAR Path[MAX_PATH];   /* AddPath / RemovePath / ChangePath. No handle crosses this wire: VerbChange refuses
                               RestoreImage, a restore travels on VerbImageRestore (progress, cancel) */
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

struct ImageWire
{
    Header H;
    WireKey Key;
    ULONGLONG Revision;
    ULONGLONG Offset;       /* Length 0 = the whole disk */
    ULONGLONG Length;
    ULONG Format;           /* orostor::ImageFormat (create) */
    ULONG Flags;            /* 1 skip unused, 2 verify after */
    ULONG BlockSize;
    ULONGLONG ImageHandle;  /* the client's HANDLE value, duplicated from the caller process */
};

struct OperationReply
{
    Header H;
    ULONG OperationId;
};

struct OperationRequest
{
    Header H;
    ULONG OperationId;
};

struct ImageStatusReply
{
    Header H;
    ULONG OperationId;
    ULONG State;            /* ImageOpState */
    DWORD Status;           /* HRESULT */
    ULONG Phase;
    ULONGLONG Total;
    ULONGLONG Done;
    ULONGLONG ProgressWritten;
    ULONGLONG Bytes;
    ULONGLONG Written;
    BYTE Sha256[32];
    ULONG Verified;
    ULONG Consistent;
    ULONGLONG ErrorOffset;
    DWORD Underlying;
    ULONG IdsRegenerated;
    ULONG BackupGptMoved;
    ULONG Rekeyed;
    WireKey NewKey;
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
    /* image operations: the call returns once the broker has started the worker (Restore: once the
       user answered the window); then poll ImageStatus until State != ImageOpRunning */
    HRESULT ImageCreate(const ImageSource &source, HANDLE image, const ImageOptions &options, ULONG &operation);
    HRESULT ImageRestore(const ChangeRequest &request, ULONG &operation);   /* Kind = RestoreImage, Image set */
    HRESULT ImageVerify(const ImageSource &source, HANDLE image, ULONG &operation);
    HRESULT ImageStatus(ULONG operation, ImageOperationStatus &out);
    HRESULT ImageCancel(ULONG operation);

    /* Raw message exchange; exposed for protocol tests */
    HRESULT Call(const void *request, DWORD requestSize, void *reply, DWORD replySize);

private:
    HANDLE Pipe;
    CRITICAL_SECTION Lock;
};

} /* namespace broker */
} /* namespace orostor */
