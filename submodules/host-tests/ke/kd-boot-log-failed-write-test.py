# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     The kernel log on disk says when some of its own writes failed
# COPYRIGHT:   Copyright 2026 Leeway Open Software
import argparse
import pathlib
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
parser.add_argument('--cc', required=True)
args = parser.parse_args()
source = (pathlib.Path(args.root) / 'ntoskrnl/kd64/kdlog.c').read_text()
writer = source[source.index('#define KDP_BOOT_LOG_CHUNK_SIZE'):source.index('static NTSTATUS KdpBootLogQueryDevice')]
# The shutdown writer that rewrites the tail through the partition device
# needs a device this fixture does not have: leave it out, and fail if the
# thread ever starts it here.
raw = writer.index('static NTSTATUS KdpBootLogTranslate(')
thread = writer.index('static VOID NTAPI KdpBootLogThread')
writer = (writer[:raw] +
          'static VOID KdpBootLogRawLoop(PKDP_BOOT_LOG_STATE State) { (void)State; CHECK(!"raw loop without a device"); }\n\n' +
          writer[thread:])

fixture = r'''
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define VOID void
#define NTAPI
#define TRUE 1
#define FALSE 0
#define PAGE_SIZE 4096
#define _In_
#define _In_reads_bytes_(x)
#define min(a, b) ((a) < (b) ? (a) : (b))
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define PAGED_CODE() ((void)0)
#define OBJ_CASE_INSENSITIVE 0
#define OBJ_KERNEL_HANDLE 0
#define InitializeObjectAttributes(o, n, a, r, s) ((o)->ObjectName = (n))
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_INVALID_HANDLE ((NTSTATUS)0xC0000008)
#define STATUS_DISK_FULL ((NTSTATUS)0xC000007F)
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009A)
#define STATUS_BUFFER_OVERFLOW ((NTSTATUS)0x80000005)
#define FSCTL_GET_RETRIEVAL_POINTERS 0
#define FileEndOfFileInformation 0
#define IO_NO_INCREMENT 0
#define Executive 0
#define KernelMode 0
#define RtlCopyMemory memcpy
#define RtlStringCbPrintfA snprintf
#define DPRINT1(...) ((void)0)
#define InterlockedExchangePointer(p, v) (*(p) = (v))
#define CHECK(x) do { if (!(x)) { printf("%d: %s failed, the log is:\n%s\n", __LINE__, #x, File); exit(1); } } while (0)
typedef void *PVOID, *HANDLE, *PDEVICE_OBJECT;
typedef char CHAR, *PCHAR;
typedef unsigned char UCHAR, BOOLEAN, *PUCHAR;
typedef unsigned int ULONG;
typedef int NTSTATUS, KEVENT;
typedef unsigned long long ULONG64;
typedef union { long long QuadPart; } LARGE_INTEGER;
typedef struct { size_t Information; } IO_STATUS_BLOCK;
typedef struct { ULONG ExtentCount; LARGE_INTEGER StartingVcn; } RETRIEVAL_POINTERS_BUFFER, *PRETRIEVAL_POINTERS_BUFFER;
typedef struct { LARGE_INTEGER StartingVcn; } STARTING_VCN_INPUT_BUFFER;
typedef struct { LARGE_INTEGER EndOfFile; } FILE_END_OF_FILE_INFORMATION;
typedef int ROS_STORAGE_DUMP_INTERFACE;
typedef struct { const char *Buffer; } ANSI_STRING, UNICODE_STRING;
typedef struct { UNICODE_STRING *ObjectName; } OBJECT_ATTRIBUTES;

struct step { const char *Text; ULONG64 Lost; NTSTATUS Write; };
static const struct step *Steps;
static unsigned Step, StepCount, Flushes, Deletes;
static BOOLEAN SpaceFreed;
static NTSTATUS DeleteStatus;
static char File[8192];
static jmp_buf Stopped;

static ULONG KdpCopyPrintBufferFrom(ULONG64 *Position, PCHAR Buffer, ULONG Size, ULONG64 *Lost)
{
    ULONG Length = (ULONG)strlen(Steps[Step].Text);

    CHECK(Length < Size);
    memcpy(Buffer, Steps[Step].Text, Length);
    *Lost = Steps[Step].Lost;
    *Position += Length + *Lost;
    return Length;
}

static NTSTATUS ZwWriteFile(HANDLE Handle, PVOID Event, PVOID Apc, PVOID Context, IO_STATUS_BLOCK *IoStatus, const void *Data, ULONG Length, LARGE_INTEGER *Offset, PVOID Key)
{
    (void)Handle; (void)Event; (void)Apc; (void)Context; (void)IoStatus; (void)Key;
    if (!NT_SUCCESS(Steps[Step].Write) && !(Steps[Step].Write == STATUS_DISK_FULL && SpaceFreed))
        return Steps[Step].Write;
    CHECK(Offset->QuadPart == (long long)strlen(File) && strlen(File) + Length < sizeof(File));
    memcpy(File + Offset->QuadPart, Data, Length);
    return STATUS_SUCCESS;
}

static void RtlInitAnsiString(ANSI_STRING *String, const char *Text) { String->Buffer = Text; }
static void RtlFreeUnicodeString(UNICODE_STRING *String) { (void)String; }

static NTSTATUS RtlAnsiStringToUnicodeString(UNICODE_STRING *To, ANSI_STRING *From, BOOLEAN Allocate)
{
    (void)Allocate;
    CHECK(!strcmp(From->Buffer, "previous"));
    To->Buffer = From->Buffer;
    return STATUS_SUCCESS;
}

static NTSTATUS ZwDeleteFile(OBJECT_ATTRIBUTES *Attributes)
{
    (void)Attributes;
    Deletes++;
    SpaceFreed = NT_SUCCESS(DeleteStatus);
    return DeleteStatus;
}

static NTSTATUS ZwFsControlFile(HANDLE H, PVOID E, PVOID A, PVOID C, IO_STATUS_BLOCK *S, ULONG Code, PVOID In, ULONG InSize, PVOID Out, ULONG OutSize)
{
    (void)H; (void)E; (void)A; (void)C; (void)S; (void)Code; (void)In; (void)InSize; (void)Out; (void)OutSize;
    return STATUS_INVALID_HANDLE;
}

static NTSTATUS ZwSetInformationFile(HANDLE H, IO_STATUS_BLOCK *S, PVOID Info, ULONG Size, int Class)
{
    (void)H; (void)S; (void)Info; (void)Size; (void)Class;
    return STATUS_SUCCESS;
}

static NTSTATUS ZwFlushBuffersFile(HANDLE H, IO_STATUS_BLOCK *S) { (void)H; (void)S; Flushes++; return STATUS_SUCCESS; }
static void KeSetEvent(KEVENT *Event, int Increment, BOOLEAN Wait) { (void)Event; (void)Increment; (void)Wait; }
static void PsTerminateSystemThread(NTSTATUS Status) { (void)Status; longjmp(Stopped, 1); }
static void KeWaitForSingleObject(KEVENT *Event, int Reason, int Mode, BOOLEAN Alertable, LARGE_INTEGER *Timeout);

@WRITER@

/* The last step runs as the shutdown pass. */
static void KeWaitForSingleObject(KEVENT *Event, int Reason, int Mode, BOOLEAN Alertable, LARGE_INTEGER *Timeout)
{
    (void)Event; (void)Reason; (void)Mode; (void)Alertable; (void)Timeout;
    CHECK(Step + 1 < StepCount);
    if (++Step + 1 == StepCount)
        KdpBootLogStopping = TRUE;
}

static void Run(const struct step *List, unsigned Count)
{
    Steps = List;
    StepCount = Count;
    Step = Flushes = 0;
    memset(File, 0, sizeof(File));
    KdpBootLogWritten = KdpBootLogPosition = 0;
    KdpBootLogStopping = FALSE;
    KdpBootLogHandle = File;
    if (!setjmp(Stopped))
        KdpBootLogThread(NULL);
}

static unsigned Notes(void)
{
    unsigned Count = 0;
    const char *Next = File;

    while ((Next = strstr(Next, "writes to this log failed")) != NULL)
        Count++, Next++;
    return Count;
}

#define RUN(s) Run(s, sizeof(s) / sizeof((s)[0]))

int main(void)
{
    static const struct step Good[] = { { "one\n", 0, 0 }, { "", 0, 0 }, { "two\n", 7, 0 }, { "three\n", 0, 0 } };
    static const struct step Failed[] = { { "one\n", 0, 0 }, { "lost\n", 0, STATUS_DISK_FULL }, { "two\n", 0, 0 }, { "three\n", 0, 0 } };
    static const struct step Quiet[] = { { "lost\n", 0, STATUS_DISK_FULL }, { "", 0, STATUS_DISK_FULL }, { "", 0, 0 }, { "", 0, 0 } };
    static const struct step Ring[] = { { "lost\n", 1000, STATUS_DISK_FULL }, { "two\n", 0, 0 }, { "", 0, 0 } };
    static const struct step Shutdown[] = { { "lost\n", 0, STATUS_DISK_FULL }, { "", 0, 0 } };
    struct step Flood[502];
    unsigned i;

    /* Nothing changes while every write works. */
    RUN(Good);
    CHECK(!strcmp(File, "one\n\n[7 bytes of log output were lost before they could be written]\ntwo\nthree\n"));

    /* The note stands where the text is missing, once. */
    RUN(Failed);
    CHECK(!strcmp(File, "one\n\n[1 writes to this log failed, last status 0xc000007f, 5 bytes of log output were lost]\ntwo\nthree\n"));

    /* The previous log is given up for the text, and no failure is left to report. */
    strcpy(KdpPreviousBootLogName, "previous");
    RUN(Failed);
    CHECK(!strcmp(File, "one\nlost\ntwo\nthree\n") && Deletes == 1);
    SpaceFreed = FALSE;

    /* When it cannot be deleted, the note is written as before, and it is tried only once. */
    strcpy(KdpPreviousBootLogName, "previous");
    DeleteStatus = STATUS_INVALID_HANDLE;
    RUN(Failed);
    CHECK(Notes() == 1 && Deletes == 2);
    RUN(Failed);
    CHECK(Notes() == 1 && Deletes == 2);

    /* It does not wait for new output, and retries of the note are not counted. */
    RUN(Quiet);
    CHECK(!strcmp(File, "\n[1 writes to this log failed, last status 0xc000007f, 5 bytes of log output were lost]\n"));

    /* The first step, the note and the shutdown pass flush; the step where only the note failed does not. */
    CHECK(Flushes == 3);

    /* Bytes the print buffer dropped are not forgotten when that notice fails too. */
    RUN(Ring);
    CHECK(strstr(File, "[2 writes to this log failed, last status 0xc000007f, 1005 bytes of log output were lost]\ntwo\n"));

    RUN(Shutdown);
    CHECK(Notes() == 1);

    /* Many failures give one line, with the last status. */
    for (i = 0; i < 502; i++)
        Flood[i] = (struct step){ "0123456789", 0, i < 500 ? (i == 499 ? STATUS_INSUFFICIENT_RESOURCES : STATUS_DISK_FULL) : 0 };
    RUN(Flood);
    CHECK(!strcmp(File, "\n[500 writes to this log failed, last status 0xc000009a, 5000 bytes of log output were lost]\n01234567890123456789"));
    return 0;
}
'''
# The host's printf has no I64 length
fixture = fixture.replace('@WRITER@', writer.replace('%I64u', '%llu').replace('%08lx', '%08x').replace('%lu', '%u'))
with tempfile.TemporaryDirectory(prefix='kd-boot-log-') as tmp:
    path = pathlib.Path(tmp)
    (path / 'test.c').write_text(fixture)
    subprocess.run([args.cc, '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-variable', '-Wno-unused-function',
                    '-Wno-format-truncation', str(path / 'test.c'), '-o', str(path / 'test')], check=True)
    subprocess.run([str(path / 'test')], check=True, timeout=10)
