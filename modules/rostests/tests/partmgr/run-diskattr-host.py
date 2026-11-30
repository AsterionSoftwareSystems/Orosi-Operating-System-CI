import argparse
from pathlib import Path
import subprocess


def extract(text, name):
    start = text.index(name + "(")
    body = text.index("{", start)
    depth = 1
    end = body + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return "static NTSTATUS\n" + text[start:end]


parser = argparse.ArgumentParser()
parser.add_argument("--source", type=Path, required=True)
parser.add_argument("--work-dir", type=Path, required=True)
args = parser.parse_args()
source = args.source.read_text(encoding="utf-8")
function = extract(source, "FdoIoctlDiskGetAttributes")
prefix = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define _In_
#define STATUS_SUCCESS ((int32_t)0)
#define STATUS_BUFFER_TOO_SMALL ((int32_t)0xc0000023)
typedef int32_t NTSTATUS;
typedef unsigned KIRQL;
typedef struct { uint32_t Version, Reserved1; uint64_t Attributes; } GET_DISK_ATTRIBUTES, *PGET_DISK_ATTRIBUTES;
typedef struct { struct { struct { uint32_t OutputBufferLength; } DeviceIoControl; } Parameters; } IO_STACK_LOCATION, *PIO_STACK_LOCATION;
typedef struct { IO_STACK_LOCATION Stack; struct { void *SystemBuffer; } AssociatedIrp; struct { uintptr_t Information; } IoStatus; } IRP, *PIRP;
typedef struct { unsigned AttributesLock; uint64_t DiskAttributes; } FDO_EXTENSION, *PFDO_EXTENSION;
static unsigned Acquires, Releases;
static PIO_STACK_LOCATION IoGetCurrentIrpStackLocation(PIRP irp) { return &irp->Stack; }
static void KeAcquireSpinLock(unsigned *lock, KIRQL *old) { assert(*lock == 0); *old = 1; *lock = 1; ++Acquires; }
static void KeReleaseSpinLock(unsigned *lock, KIRQL old) { assert(*lock == 1 && old == 1); *lock = 0; ++Releases; }
'''
suffix = r'''
int main(void)
{
    static const uint64_t Values[] = {0, 1, 2, 3, UINT64_C(0x8000000000000003)};
    unsigned Cases = 0;
    _Static_assert(sizeof(GET_DISK_ATTRIBUTES) == 16, "WDK26100 GET layout");
    for (unsigned value = 0; value < sizeof(Values) / sizeof(Values[0]); ++value)
    {
        for (unsigned size = 0; size <= 32; ++size)
        {
            union { GET_DISK_ATTRIBUTES Info; unsigned char Bytes[48]; } buffer;
            FDO_EXTENSION extension = {0, Values[value]};
            IRP irp = {0};
            memset(&buffer, 0xa5, sizeof(buffer));
            irp.Stack.Parameters.DeviceIoControl.OutputBufferLength = size;
            irp.AssociatedIrp.SystemBuffer = &buffer;
            irp.IoStatus.Information = 0xdead;
            Acquires = Releases = 0;
            NTSTATUS status = FdoIoctlDiskGetAttributes(&extension, &irp);
            unsigned untouched;
            if (size < 16)
            {
                assert(status == STATUS_BUFFER_TOO_SMALL);
                assert(irp.IoStatus.Information == 0);
                assert(Acquires == 0 && Releases == 0);
                untouched = 0;
            }
            else
            {
                assert(status == STATUS_SUCCESS);
                assert(irp.IoStatus.Information == 16);
                assert(buffer.Info.Version == 16 && buffer.Info.Reserved1 == 0);
                assert(buffer.Info.Attributes == Values[value]);
                assert(Acquires == 1 && Releases == 1);
                untouched = 16;
            }
            for (unsigned i = untouched; i < sizeof(buffer); ++i) assert(buffer.Bytes[i] == 0xa5);
            assert(extension.AttributesLock == 0 && extension.DiskAttributes == Values[value]);
            ++Cases;
        }
    }
    puts("PASS: 165 query cases; buffer bounds, full-width state, balanced mock locks");
    assert(Cases == 165);
    return 0;
}
'''
work = args.work_dir.resolve()
work.mkdir(parents=True, exist_ok=True)
cfile = work / "query.c"
binary = work / "query.exe"
cfile.write_text(prefix + function + suffix, encoding="utf-8", newline="\n")
subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", str(cfile), "-o", str(binary)], check=True)
subprocess.run([str(binary)], check=True)
