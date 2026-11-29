import argparse
from pathlib import Path
import subprocess


def extract(text, name):
    start = text.index(name + "(")
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return "static NTSTATUS\n" + text[start:end]


parser = argparse.ArgumentParser()
parser.add_argument("--source", type=Path, required=True)
parser.add_argument("--work-dir", type=Path, required=True)
args = parser.parse_args()
source = args.source.read_text(encoding="utf-8")
prefix = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define _In_
#define _In_reads_bytes_(n)
#define PAGED_CODE() ((void)0)
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS ((int32_t)0)
#define STATUS_INFO_LENGTH_MISMATCH ((int32_t)0xc0000004)
#define STATUS_INVALID_PARAMETER ((int32_t)0xc000000d)
#define STATUS_ACCESS_DENIED ((int32_t)0xc0000022)
#define STATUS_NOT_SUPPORTED ((int32_t)0xc00000bb)
#define STATUS_DEVICE_REMOVED ((int32_t)0xc00002b6)
#define STATUS_DEVICE_NOT_READY ((int32_t)0xc00000a3)
#define STATUS_DISK_FULL ((int32_t)0xc000007f)
#define STATUS_OBJECT_TYPE_MISMATCH ((int32_t)0xc0000024)
#define ERR(...) ((void)0)
#define FILE_READ_ACCESS 1
#define FILE_WRITE_ACCESS 2
#define Executive 0
#define KernelMode 0
#define FALSE 0
#define IO_NO_INCREMENT 0
#define DISK_ATTRIBUTE_OFFLINE 1
typedef int32_t NTSTATUS;
typedef uint32_t ULONG;
typedef unsigned KIRQL;
typedef struct { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; } GUID;
typedef struct { uint32_t Version; uint8_t Persist, RelinquishOwnership, Reserved1[2]; uint64_t Attributes, AttributesMask; GUID Owner; } SET_DISK_ATTRIBUTES, *PSET_DISK_ATTRIBUTES;
typedef struct { struct { struct { ULONG InputBufferLength; } DeviceIoControl; } Parameters; } IO_STACK_LOCATION, *PIO_STACK_LOCATION;
typedef struct { IO_STACK_LOCATION Stack; struct { void *SystemBuffer; } AssociatedIrp; struct { uintptr_t Information; } IoStatus; unsigned Access; } IRP, *PIRP;
typedef struct { unsigned AttributesLock; uint64_t DiskAttributes; unsigned AttributesEvent; int Removed, AttributesLoaded; } FDO_EXTENSION, *PFDO_EXTENSION;
static ULONG Stored, Reads, Writes, Cases;
static NTSTATUS ReadStatus, WriteStatus;
static int IsEqualGUID(const GUID *a, const GUID *b) { return !memcmp(a,b,sizeof(*a)); }
static PIO_STACK_LOCATION IoGetCurrentIrpStackLocation(PIRP irp) { return &irp->Stack; }
static NTSTATUS IoValidateDeviceIoControlAccess(PIRP irp, unsigned access) { return (irp->Access & access) == access ? 0 : STATUS_ACCESS_DENIED; }
static void KeAcquireSpinLock(unsigned *lock, KIRQL *old) { assert(*lock == 0); *old = 1; *lock = 1; }
static void KeReleaseSpinLock(unsigned *lock, KIRQL old) { assert(*lock == 1 && old == 1); *lock = 0; }
static void KeWaitForSingleObject(unsigned *event, int a, int b, int c, void *d) { (void)a; (void)b; (void)c; (void)d; assert(*event == 1); *event = 0; }
static void KeSetEvent(unsigned *event, int a, int b) { (void)a; (void)b; assert(*event == 0); *event = 1; }
static uint64_t PartMgrGetDiskAttributes(PFDO_EXTENSION f) { return f->DiskAttributes; }
static NTSTATUS PartMgrReadDiskAttributes(PFDO_EXTENSION f, ULONG *value) { assert(f->AttributesEvent == 0); ++Reads; *value = Stored; return ReadStatus; }
static NTSTATUS PartMgrWriteDiskAttributes(PFDO_EXTENSION f, ULONG value) { assert(f->AttributesEvent == 0); ++Writes; if (!WriteStatus) Stored = value; return WriteStatus; }
'''
suffix = r'''
static void run(FDO_EXTENSION *f, IRP *irp, NTSTATUS expected, uint64_t runtime, ULONG stored)
{
    unsigned old_reads = Reads, old_writes = Writes;
    irp->IoStatus.Information = 0xdead;
    assert(PartMgrSetDiskAttributes(f, irp) == expected);
    assert(irp->IoStatus.Information == 0);
    assert(f->DiskAttributes == runtime && Stored == stored);
    assert(f->AttributesEvent == 1 && f->AttributesLock == 0);
    if (!((SET_DISK_ATTRIBUTES*)irp->AssociatedIrp.SystemBuffer)->Persist)
        assert(Reads == old_reads && Writes == old_writes);
    ++Cases;
}
int main(void)
{
    FDO_EXTENSION f = {0, 0, 1, 0, 1};
    SET_DISK_ATTRIBUTES input = {0};
    IRP irp = {0};
    _Static_assert(sizeof(input) == 40, "WDK SET layout");
    irp.Access = 3;
    irp.AssociatedIrp.SystemBuffer = &input;
    for (unsigned length = 0; length < 40; ++length)
    {
        irp.Stack.Parameters.DeviceIoControl.InputBufferLength = length;
        input.Version = 99;
        run(&f, &irp, STATUS_INFO_LENGTH_MISMATCH, 0, 0);
    }
    irp.Stack.Parameters.DeviceIoControl.InputBufferLength = 40;
    for (unsigned version = 0; version <= 64; ++version)
    {
        input.Version = version;
        run(&f, &irp, version == 40 ? 0 : STATUS_INVALID_PARAMETER, 0, 0);
    }
    input.Version = 40;
    input.Persist = 2;
    input.Reserved1[1] = 1;
    run(&f, &irp, STATUS_INVALID_PARAMETER, 0, 0);
    input.Reserved1[1] = 0;
    run(&f, &irp, 0, 0, 0);
    input.Persist = 0xff;
    run(&f, &irp, 0, 0, 0);
    input.Persist = 0;
    input.Owner.Data4[7] = 1;
    run(&f, &irp, STATUS_ACCESS_DENIED, 0, 0);
    memset(&input.Owner, 0, sizeof(input.Owner));
    input.Owner.Data1 = 1;
    run(&f, &irp, 0, 0, 0);
    input.Owner.Data1 = 0;
    run(&f, &irp, 0, 0, 0);
    input.RelinquishOwnership = 1;
    run(&f, &irp, 0, 0, 0);
    for (unsigned access = 0; access < 3; ++access)
    {
        irp.Access = access;
        run(&f, &irp, STATUS_ACCESS_DENIED, 0, 0);
    }
    irp.Access = 3;
    f.Removed = 1;
    run(&f, &irp, STATUS_DEVICE_REMOVED, 0, 0);
    f.Removed = 0;
    f.AttributesLoaded = 0;
    run(&f, &irp, STATUS_DEVICE_NOT_READY, 0, 0);
    f.AttributesLoaded = 1;
    input.AttributesMask = UINT64_MAX;
    input.Attributes = UINT64_C(0x8000000000000002);
    run(&f, &irp, 0, 2, 0);
    input.AttributesMask = 0;
    input.Attributes = UINT64_MAX;
    run(&f, &irp, 0, 2, 0);
    input.AttributesMask = 2;
    input.Attributes = 4;
    run(&f, &irp, 0, 0, 0);
    input.AttributesMask = UINT64_MAX;
    input.Attributes = 0xfffffffe;
    run(&f, &irp, 0, 0xfffffffe, 0);
    input.Attributes = 0;
    run(&f, &irp, 0, 0, 0);
    input.Persist = 1;
    input.Attributes = 1;
    run(&f, &irp, STATUS_NOT_SUPPORTED, 0, 0);
    assert(Reads == 0 && Writes == 0);
    input.Attributes = 2;
    ReadStatus = STATUS_ACCESS_DENIED;
    run(&f, &irp, STATUS_ACCESS_DENIED, 0, 0);
    assert(Writes == 0);
    ReadStatus = 0;
    WriteStatus = STATUS_DISK_FULL;
    run(&f, &irp, STATUS_DISK_FULL, 0, 0);
    WriteStatus = 0;
    run(&f, &irp, 0, 2, 2);
    input.Persist = 0;
    input.Attributes = 0;
    run(&f, &irp, 0, 0, 2);
    input.Persist = 1;
    input.AttributesMask = 4;
    input.Attributes = 4;
    run(&f, &irp, 0, 4, 6);
    input.AttributesMask = 0;
    input.Attributes = UINT64_MAX;
    ReadStatus = STATUS_ACCESS_DENIED;
    run(&f, &irp, 0, 4, 6);
    ReadStatus = 0;
    input.AttributesMask = UINT64_MAX;
    input.Attributes = 0;
    run(&f, &irp, 0, 0, 0);
    Stored = 0x5a5a5a5a;
    ReadStatus = STATUS_OBJECT_TYPE_MISMATCH;
    input.AttributesMask = 2;
    input.Attributes = 2;
    run(&f, &irp, 0, 2, 2);
    ReadStatus = 0;
    printf("PASS: %u SET cases; precedence, access, masks, deferred offline, malformed stored value repair, persistence failures and mock lock release\n", Cases);
    return 0;
}
'''
functions = "\n".join(extract(source, name) for name in
                      ("PartMgrValidateDiskAttributes", "PartMgrSetDiskAttributes"))
work = args.work_dir.resolve()
work.mkdir(parents=True, exist_ok=True)
cfile, binary = work / "set.c", work / "set.exe"
cfile.write_text(prefix + functions + suffix, encoding="utf-8", newline="\n")
subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", str(cfile), "-o", str(binary)], check=True)
subprocess.run([str(binary)], check=True)
