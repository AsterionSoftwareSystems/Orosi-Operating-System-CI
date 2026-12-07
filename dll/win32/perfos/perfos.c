/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright 2026 Leeway Open Software */
/*
 * PerfOS provider: System (2), Memory (4), PhysicalDisk (234), LogicalDisk (236), Processor (238) and
 * Network Interface (510)
 * perflib objects with the Win11 26100 counter indices, read from kernel data.
 */

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "windef.h"
#include "winbase.h"
#include "winioctl.h"
#include <winperf.h>
#include "winternl.h"

#define NDEBUG

#ifndef PERF_COUNTER_100NS_QUEUELEN_TYPE
#define PERF_COUNTER_100NS_QUEUELEN_TYPE (PERF_SIZE_LARGE | PERF_TYPE_COUNTER | PERF_COUNTER_QUEUELEN | PERF_TIMER_100NS | PERF_DELTA_COUNTER | PERF_DISPLAY_NO_SUFFIX)
#endif
#ifndef PERF_LARGE_RAW_FRACTION
#define PERF_LARGE_RAW_FRACTION (PERF_SIZE_LARGE | PERF_TYPE_COUNTER | PERF_COUNTER_FRACTION | PERF_DISPLAY_PERCENT)
#endif
#include <debug.h>

BOOL perf_query_wants(const WCHAR *query, const DWORD *ids, unsigned count);
void perf_trace(const char *what, DWORD a, DWORD b);
NTSTATUS perf_get_process_count(ULONG *count);
NTSTATUS perf_get_thread_count(ULONG *count);

/* NT layouts the public winternl.h keeps opaque */
#define PERF_SYSTEM_PERFORMANCE_INFORMATION 2
#define PERF_SYSTEM_INTERRUPT_INFORMATION   23

struct perf_system_performance
{
    LARGE_INTEGER IdleProcessTime;
    LARGE_INTEGER IoTransferCount[3];
    ULONG IoOperationCount[3];
    ULONG AvailablePages;
    ULONG CommittedPages;
    ULONG CommitLimit;
    ULONG PeakCommitment;
    ULONG PageFaultCount;
    ULONG CopyOnWriteCount;
    ULONG TransitionCount;
    ULONG CacheTransitionCount;
    ULONG DemandZeroCount;
    ULONG PageReadCount;
    ULONG PageReadIoCount;
    ULONG CacheReadCount;
    ULONG CacheIoCount;
    ULONG DirtyPagesWriteCount;
    ULONG DirtyWriteIoCount;
    ULONG MappedPagesWriteCount;
    ULONG MappedWriteIoCount;
    ULONG PagedPoolPages;
    ULONG NonPagedPoolPages;
};

struct perf_interrupt
{
    ULONG ContextSwitches;
    ULONG DpcCount;
    ULONG DpcRate;
    ULONG TimeIncrement;
    ULONG DpcBypassCount;
    ULONG ApcBypassCount;
};


#define PERF_MAX_CPUS 64
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

struct counter_spec
{
    DWORD index;
    DWORD type;
};

/* A base counter follows the fraction it divides, with the same name index */
static const struct counter_spec system_counters[] =
{
    { 674, PERF_ELAPSED_TIME },
    { 248, PERF_COUNTER_RAWCOUNT },
    { 250, PERF_COUNTER_RAWCOUNT },
    { 146, PERF_COUNTER_COUNTER },
};
enum { SYS_UPTIME, SYS_PROCESSES, SYS_THREADS, SYS_SWITCHES };

static const struct counter_spec memory_counters[] =
{
    { 24,   PERF_COUNTER_LARGE_RAWCOUNT },
    { 1380, PERF_COUNTER_LARGE_RAWCOUNT },
    { 1382, PERF_COUNTER_LARGE_RAWCOUNT },
    { 26,   PERF_COUNTER_LARGE_RAWCOUNT },
    { 30,   PERF_COUNTER_LARGE_RAWCOUNT },
    { 1406, PERF_RAW_FRACTION },
    { 1406, PERF_RAW_BASE },
    { 28,   PERF_COUNTER_COUNTER },
    { 40,   PERF_COUNTER_COUNTER },
};
enum { MEM_AVAIL, MEM_AVAIL_KB, MEM_AVAIL_MB, MEM_COMMITTED, MEM_LIMIT, MEM_PCT, MEM_PCT_BASE,
       MEM_FAULTS, MEM_PAGES };

static const struct counter_spec processor_counters[] =
{
    { 6,    PERF_100NSEC_TIMER_INV },
    { 142,  PERF_100NSEC_TIMER },
    { 144,  PERF_100NSEC_TIMER },
    { 1746, PERF_100NSEC_TIMER },
    { 698,  PERF_100NSEC_TIMER },
    { 696,  PERF_100NSEC_TIMER },
    { 148,  PERF_COUNTER_COUNTER },
};
enum { CPU_PROCESSOR, CPU_USER, CPU_PRIVILEGED, CPU_IDLE, CPU_INTERRUPT, CPU_DPC, CPU_INTERRUPTS };

static const struct counter_spec disk_counters[] =
{
    { 408,  PERF_RAW_FRACTION },
    { 408,  PERF_RAW_BASE },
    { 410,  PERF_COUNTER_RAWCOUNT },
    { 200,  PERF_100NSEC_TIMER },
    { 218,  PERF_COUNTER_BULK_COUNT },
    { 220,  PERF_COUNTER_BULK_COUNT },
    { 222,  PERF_COUNTER_BULK_COUNT },
    { 212,  PERF_COUNTER_COUNTER },
    { 198,  PERF_COUNTER_RAWCOUNT },
    { 1400, PERF_COUNTER_100NS_QUEUELEN_TYPE },
};
enum { DSK_FREE_PCT, DSK_FREE_PCT_BASE, DSK_FREE_MB, DSK_TIME, DSK_BYTES, DSK_READ_BYTES, DSK_WRITE_BYTES,
       DSK_TRANSFERS, DSK_QUEUE, DSK_AVG_QUEUE };

static const struct counter_spec physdisk_counters[] =
{
    { 200,  PERF_100NSEC_TIMER },
    { 202,  PERF_100NSEC_TIMER },
    { 204,  PERF_100NSEC_TIMER },
    { 218,  PERF_COUNTER_BULK_COUNT },
    { 220,  PERF_COUNTER_BULK_COUNT },
    { 222,  PERF_COUNTER_BULK_COUNT },
    { 212,  PERF_COUNTER_COUNTER },
    { 214,  PERF_COUNTER_COUNTER },
    { 216,  PERF_COUNTER_COUNTER },
    { 198,  PERF_COUNTER_RAWCOUNT },
    { 1400, PERF_COUNTER_100NS_QUEUELEN_TYPE },
};
enum { PD_TIME, PD_READ_TIME, PD_WRITE_TIME, PD_BYTES, PD_READ_BYTES, PD_WRITE_BYTES, PD_TRANSFERS, PD_READS,
       PD_WRITES, PD_QUEUE, PD_AVG_QUEUE };

static const struct counter_spec netif_counters[] =
{
    { 388, PERF_COUNTER_BULK_COUNT },
    { 264, PERF_COUNTER_BULK_COUNT },
    { 506, PERF_COUNTER_BULK_COUNT },
    { 400, PERF_COUNTER_BULK_COUNT },
    { 266, PERF_COUNTER_BULK_COUNT },
    { 452, PERF_COUNTER_BULK_COUNT },
    { 520, PERF_COUNTER_LARGE_RAWCOUNT },
};
enum { NET_BYTES, NET_RECV_BYTES, NET_SENT_BYTES, NET_PACKETS, NET_RECV_PACKETS, NET_SENT_PACKETS, NET_BANDWIDTH };

static DWORD counter_size(DWORD type)
{
    return (type & PERF_SIZE_LARGE) ? sizeof(ULONGLONG) : sizeof(DWORD);
}

/* Counter data offsets inside a counter block, each counter naturally aligned */
static DWORD layout_counters(const struct counter_spec *spec, unsigned count, DWORD *offsets)
{
    DWORD offset = sizeof(PERF_COUNTER_BLOCK);
    unsigned i;

    for (i = 0; i < count; i++)
    {
        DWORD size = counter_size(spec[i].type);
        offset = (offset + size - 1) & ~(size - 1);
        offsets[i] = offset;
        offset += size;
    }
    return (offset + 7) & ~7u;
}

static void put_value(BYTE *block, const struct counter_spec *spec, const DWORD *offsets, unsigned i,
                      ULONGLONG value)
{
    if (counter_size(spec[i].type) == sizeof(ULONGLONG))
        *(ULONGLONG *)(block + offsets[i]) = value;
    else
        *(DWORD *)(block + offsets[i]) = (DWORD)value;
}

struct writer
{
    BYTE *base;
    DWORD size;
    DWORD used;
    BOOL overflow;
};

static void *reserve(struct writer *w, DWORD len)
{
    void *ret;

    len = (len + 7) & ~7u;
    if (w->overflow || w->used + len > w->size)
    {
        w->overflow = TRUE;
        w->used += len;
        return NULL;
    }
    ret = w->base + w->used;
    memset(ret, 0, len);
    w->used += len;
    return ret;
}

struct object
{
    struct writer *w;
    DWORD start;
    PERF_OBJECT_TYPE *header;
    const struct counter_spec *spec;
    unsigned count;
    DWORD offsets[16];
    DWORD block_size;
    LONG instances;
};

static void begin_object(struct object *obj, struct writer *w, DWORD index, const struct counter_spec *spec,
                         unsigned count, LONG instances, const LARGE_INTEGER *time, const LARGE_INTEGER *freq)
{
    PERF_COUNTER_DEFINITION *def;
    unsigned i;

    obj->w = w;
    obj->start = w->used;
    obj->spec = spec;
    obj->count = count;
    obj->instances = 0;
    obj->block_size = layout_counters(spec, count, obj->offsets);
    obj->header = reserve(w, sizeof(PERF_OBJECT_TYPE));
    if (obj->header)
    {
        obj->header->HeaderLength = sizeof(PERF_OBJECT_TYPE);
        obj->header->ObjectNameTitleIndex = index;
        obj->header->ObjectHelpTitleIndex = index + 1;
        obj->header->DetailLevel = PERF_DETAIL_NOVICE;
        obj->header->NumCounters = count;
        obj->header->DefaultCounter = 0;
        obj->header->NumInstances = instances;
        obj->header->PerfTime = *time;
        obj->header->PerfFreq = *freq;
    }
    for (i = 0; i < count; i++)
    {
        if (!(def = reserve(w, sizeof(PERF_COUNTER_DEFINITION)))) continue;
        def->ByteLength = sizeof(PERF_COUNTER_DEFINITION);
        def->CounterNameTitleIndex = spec[i].index;
        def->CounterHelpTitleIndex = spec[i].index + 1;
        def->DetailLevel = PERF_DETAIL_NOVICE;
        def->CounterType = spec[i].type;
        def->CounterSize = counter_size(spec[i].type);
        def->CounterOffset = obj->offsets[i];
    }
    if (obj->header) obj->header->DefinitionLength = w->used - obj->start;
}

/* Returns the counter block of a new instance (name != NULL) or of the object itself */
static BYTE *add_block(struct object *obj, const WCHAR *name)
{
    PERF_COUNTER_BLOCK *block;

    if (name)
    {
        DWORD name_len = (DWORD)(wcslen(name) + 1) * sizeof(WCHAR);
        DWORD def_len = (sizeof(PERF_INSTANCE_DEFINITION) + name_len + 7) & ~7u;
        PERF_INSTANCE_DEFINITION *inst = reserve(obj->w, def_len);

        if (inst)
        {
            inst->ByteLength = def_len;
            inst->UniqueID = PERF_NO_UNIQUE_ID;
            inst->NameOffset = sizeof(PERF_INSTANCE_DEFINITION);
            inst->NameLength = name_len;
            memcpy(inst + 1, name, name_len);
        }
        obj->instances++;
    }
    block = reserve(obj->w, obj->block_size);
    if (!block) return NULL;
    block->ByteLength = obj->block_size;
    return (BYTE *)block;
}

static void end_object(struct object *obj)
{
    if (!obj->header) return;
    obj->header->TotalByteLength = obj->w->used - obj->start;
    if (obj->header->NumInstances != PERF_NO_INSTANCES) obj->header->NumInstances = obj->instances;
}

static void write_system(struct writer *w, const LARGE_INTEGER *time, const LARGE_INTEGER *freq,
                         const struct perf_interrupt *irq, ULONG cpus)
{
    struct object obj;
    ULONG processes = 0, threads = 0, i;
    ULONGLONG switches = 0;
    BYTE *block;

    begin_object(&obj, w, 2, system_counters, ARRAY_SIZE(system_counters), PERF_NO_INSTANCES, time, freq);
    if ((block = add_block(&obj, NULL)))
    {
        perf_get_process_count(&processes);
        perf_get_thread_count(&threads);
        for (i = 0; i < cpus; i++) switches += irq[i].ContextSwitches;
        /* PERF_ELAPSED_TIME holds the start time; a consumer computes (PerfTime - value) / PerfFreq */
        put_value(block, obj.spec, obj.offsets, SYS_UPTIME,
                  time->QuadPart - (ULONGLONG)((double)GetTickCount64() * (double)freq->QuadPart / 1000.0));
        put_value(block, obj.spec, obj.offsets, SYS_PROCESSES, processes);
        put_value(block, obj.spec, obj.offsets, SYS_THREADS, threads);
        put_value(block, obj.spec, obj.offsets, SYS_SWITCHES, switches);
    }
    end_object(&obj);
}

static BOOL write_memory(struct writer *w, const LARGE_INTEGER *time, const LARGE_INTEGER *freq)
{
    union { struct perf_system_performance info; BYTE raw[344]; } sys;
    struct object obj;
    SYSTEM_INFO si;
    ULONGLONG page, avail;
    ULONG len = 0;
    NTSTATUS status;
    BYTE *block, *buf;

    memset(&sys, 0, sizeof(sys));
    status = NtQuerySystemInformation(PERF_SYSTEM_PERFORMANCE_INFORMATION, &sys, sizeof(sys), &len);
    /* kernels with another structure size ask for exactly theirs; only the leading fields are used */
    if (status && len >= sizeof(sys.info) && len <= 65536)
    {
        status = STATUS_NO_MEMORY;
        if ((buf = malloc(len)))
        {
            status = NtQuerySystemInformation(PERF_SYSTEM_PERFORMANCE_INFORMATION, buf, len, NULL);
            if (!status) memcpy(&sys, buf, min(len, sizeof(sys)));
            free(buf);
        }
    }
    if (status)
        return FALSE;

    GetSystemInfo(&si);
    page = si.dwPageSize;
    avail = sys.info.AvailablePages * page;

    begin_object(&obj, w, 4, memory_counters, ARRAY_SIZE(memory_counters), PERF_NO_INSTANCES, time, freq);
    if ((block = add_block(&obj, NULL)))
    {
        put_value(block, obj.spec, obj.offsets, MEM_AVAIL, avail);
        put_value(block, obj.spec, obj.offsets, MEM_AVAIL_KB, avail / 1024);
        put_value(block, obj.spec, obj.offsets, MEM_AVAIL_MB, avail / (1024 * 1024));
        put_value(block, obj.spec, obj.offsets, MEM_COMMITTED, sys.info.CommittedPages * page);
        put_value(block, obj.spec, obj.offsets, MEM_LIMIT, sys.info.CommitLimit * page);
        put_value(block, obj.spec, obj.offsets, MEM_PCT, sys.info.CommittedPages);
        put_value(block, obj.spec, obj.offsets, MEM_PCT_BASE, sys.info.CommitLimit);
        put_value(block, obj.spec, obj.offsets, MEM_FAULTS, sys.info.PageFaultCount);
        put_value(block, obj.spec, obj.offsets, MEM_PAGES,
                  (ULONGLONG)sys.info.PageReadCount + sys.info.DirtyPagesWriteCount + sys.info.MappedPagesWriteCount);
    }
    end_object(&obj);
    return TRUE;
}

static void put_processor(BYTE *block, const struct object *obj, ULONGLONG idle, ULONGLONG kernel, ULONGLONG user,
                          ULONGLONG dpc, ULONGLONG interrupt, ULONGLONG interrupts)
{
    put_value(block, obj->spec, obj->offsets, CPU_PROCESSOR, idle);
    put_value(block, obj->spec, obj->offsets, CPU_USER, user);
    put_value(block, obj->spec, obj->offsets, CPU_PRIVILEGED, kernel > idle ? kernel - idle : 0);
    put_value(block, obj->spec, obj->offsets, CPU_IDLE, idle);
    put_value(block, obj->spec, obj->offsets, CPU_INTERRUPT, interrupt);
    put_value(block, obj->spec, obj->offsets, CPU_DPC, dpc);
    put_value(block, obj->spec, obj->offsets, CPU_INTERRUPTS, interrupts);
}

/* Instances "0".."N-1" in string order, then _Total, which holds the per-processor average for times */
static void write_processor(struct writer *w, const LARGE_INTEGER *time, const LARGE_INTEGER *freq,
                            const SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION *cpu, ULONG cpus)
{
    ULONGLONG idle = 0, kernel = 0, user = 0, dpc = 0, interrupt = 0, interrupts = 0;
    WCHAR names[PERF_MAX_CPUS][11];
    ULONG order[PERF_MAX_CPUS], i, j;
    struct object obj;
    BYTE *block;

    for (i = 0; i < cpus; i++)
    {
        _snwprintf(names[i], ARRAY_SIZE(names[i]), L"%lu", i);
        for (j = i; j > 0 && wcscmp(names[order[j - 1]], names[i]) > 0; j--) order[j] = order[j - 1];
        order[j] = i;
    }

    begin_object(&obj, w, 238, processor_counters, ARRAY_SIZE(processor_counters), 0, time, freq);
    for (i = 0; i < cpus; i++)
    {
        const SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION *p = &cpu[order[i]];

        /* DpcTime, InterruptTime and InterruptCount are Reserved1[0], Reserved1[1] and Reserved2 */
        if ((block = add_block(&obj, names[order[i]])))
            put_processor(block, &obj, p->IdleTime.QuadPart, p->KernelTime.QuadPart, p->UserTime.QuadPart,
                          p->Reserved1[0].QuadPart, p->Reserved1[1].QuadPart, p->Reserved2);
        idle += p->IdleTime.QuadPart;
        kernel += p->KernelTime.QuadPart;
        user += p->UserTime.QuadPart;
        dpc += p->Reserved1[0].QuadPart;
        interrupt += p->Reserved1[1].QuadPart;
        interrupts += p->Reserved2;
    }
    if ((block = add_block(&obj, L"_Total")))
        put_processor(block, &obj, idle / cpus, kernel / cpus, user / cpus, dpc / cpus, interrupt / cpus, interrupts);
    end_object(&obj);
}

struct disk_values
{
    ULONGLONG free, total, read_bytes, write_bytes, busy_time;
    ULONG transfers, queue;
};

static void put_disk(BYTE *block, const struct object *obj, const struct disk_values *v)
{
    put_value(block, obj->spec, obj->offsets, DSK_FREE_PCT, v->free / (1024 * 1024));
    put_value(block, obj->spec, obj->offsets, DSK_FREE_PCT_BASE, v->total / (1024 * 1024));
    put_value(block, obj->spec, obj->offsets, DSK_FREE_MB, v->free / (1024 * 1024));
    put_value(block, obj->spec, obj->offsets, DSK_TIME, v->busy_time);
    put_value(block, obj->spec, obj->offsets, DSK_BYTES, v->read_bytes + v->write_bytes);
    put_value(block, obj->spec, obj->offsets, DSK_READ_BYTES, v->read_bytes);
    put_value(block, obj->spec, obj->offsets, DSK_WRITE_BYTES, v->write_bytes);
    put_value(block, obj->spec, obj->offsets, DSK_TRANSFERS, v->transfers);
    put_value(block, obj->spec, obj->offsets, DSK_QUEUE, v->queue);
    put_value(block, obj->spec, obj->offsets, DSK_AVG_QUEUE, v->busy_time);
}

static void write_logicaldisk(struct writer *w, const LARGE_INTEGER *time, const LARGE_INTEGER *freq)
{
    WCHAR root[] = L"A:\\", device[] = L"\\\\.\\A:", name[] = L"A:";
    struct disk_values total = {0};
    DWORD drives = GetLogicalDrives(), returned;
    struct object obj;
    UINT i;

    begin_object(&obj, w, 236, disk_counters, ARRAY_SIZE(disk_counters), 0, time, freq);
    for (i = 0; i < 26; i++)
    {
        DISK_PERFORMANCE perf;
        ULARGE_INTEGER free, size;
        struct disk_values v = {0};
        HANDLE handle;
        BYTE *block;

        if (!(drives & (1 << i))) continue;
        root[0] = device[4] = name[0] = 'A' + i;
        if (GetDriveTypeW(root) != DRIVE_FIXED || !GetDiskFreeSpaceExW(root, NULL, &size, &free)) continue;

        v.free = free.QuadPart;
        v.total = size.QuadPart;
        handle = CreateFileW(device, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (handle != INVALID_HANDLE_VALUE)
        {
            if (DeviceIoControl(handle, IOCTL_DISK_PERFORMANCE, NULL, 0, &perf, sizeof(perf), &returned, NULL))
            {
                v.read_bytes = perf.BytesRead.QuadPart;
                v.write_bytes = perf.BytesWritten.QuadPart;
                v.busy_time = perf.ReadTime.QuadPart + perf.WriteTime.QuadPart;
                v.transfers = perf.ReadCount + perf.WriteCount;
                v.queue = perf.QueueDepth;
            }
            CloseHandle(handle);
        }
        if ((block = add_block(&obj, name))) put_disk(block, &obj, &v);
        total.free += v.free;
        total.total += v.total;
        total.read_bytes += v.read_bytes;
        total.write_bytes += v.write_bytes;
        total.busy_time += v.busy_time;
        total.transfers += v.transfers;
        total.queue += v.queue;
    }
    {
        BYTE *block = add_block(&obj, L"_Total");
        if (block) put_disk(block, &obj, &total);
    }
    end_object(&obj);
}

/* STORAGE_DEVICE_NUMBER (ntddstor.h), which the user-mode winioctl.h here does not declare */
struct perf_device_number
{
    DEVICE_TYPE DeviceType;
    ULONG DeviceNumber;
    ULONG PartitionNumber;
};

struct physdisk_values
{
    ULONGLONG read_bytes, write_bytes, read_time, write_time;
    ULONG reads, writes, queue;
};

static void put_physdisk(BYTE *block, const struct object *obj, const struct physdisk_values *v)
{
    put_value(block, obj->spec, obj->offsets, PD_TIME, v->read_time + v->write_time);
    put_value(block, obj->spec, obj->offsets, PD_READ_TIME, v->read_time);
    put_value(block, obj->spec, obj->offsets, PD_WRITE_TIME, v->write_time);
    put_value(block, obj->spec, obj->offsets, PD_BYTES, v->read_bytes + v->write_bytes);
    put_value(block, obj->spec, obj->offsets, PD_READ_BYTES, v->read_bytes);
    put_value(block, obj->spec, obj->offsets, PD_WRITE_BYTES, v->write_bytes);
    put_value(block, obj->spec, obj->offsets, PD_TRANSFERS, v->reads + v->writes);
    put_value(block, obj->spec, obj->offsets, PD_READS, v->reads);
    put_value(block, obj->spec, obj->offsets, PD_WRITES, v->writes);
    put_value(block, obj->spec, obj->offsets, PD_QUEUE, v->queue);
    put_value(block, obj->spec, obj->offsets, PD_AVG_QUEUE, v->read_time + v->write_time);
}

/* PhysicalDisk: one instance per \\.\PhysicalDriveN, named "N C: D:" after the fixed volumes on it */
static void write_physicaldisk(struct writer *w, const LARGE_INTEGER *time, const LARGE_INTEGER *freq)
{
    WCHAR letters[32][80] = {{0}}, device[32], name[96], root[] = L"A:\\", volume[] = L"\\\\.\\A:";
    DWORD drives = GetLogicalDrives(), returned;
    struct physdisk_values total = {0};
    struct object obj;
    UINT i;

    for (i = 0; i < 26; i++)
    {
        struct perf_device_number number;
        HANDLE handle;

        if (!(drives & (1 << i))) continue;
        root[0] = volume[4] = 'A' + i;
        if (GetDriveTypeW(root) != DRIVE_FIXED) continue;
        handle = CreateFileW(volume, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (handle == INVALID_HANDLE_VALUE) continue;
        if (DeviceIoControl(handle, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &number, sizeof(number), &returned, NULL) &&
            number.DeviceType == FILE_DEVICE_DISK && number.DeviceNumber < 32 && wcslen(letters[number.DeviceNumber]) < 75)
        {
            WCHAR letter[] = L" A:";
            letter[1] = 'A' + i;
            wcscat(letters[number.DeviceNumber], letter);
        }
        CloseHandle(handle);
    }

    begin_object(&obj, w, 234, physdisk_counters, ARRAY_SIZE(physdisk_counters), 0, time, freq);
    for (i = 0; i < 32; i++)
    {
        struct physdisk_values v = {0};
        DISK_PERFORMANCE perf;
        HANDLE handle;
        BYTE *block;

        _snwprintf(device, ARRAY_SIZE(device), L"\\\\.\\PhysicalDrive%u", i);
        handle = CreateFileW(device, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (handle == INVALID_HANDLE_VALUE) continue;
        if (DeviceIoControl(handle, IOCTL_DISK_PERFORMANCE, NULL, 0, &perf, sizeof(perf), &returned, NULL))
        {
            v.read_bytes = perf.BytesRead.QuadPart;
            v.write_bytes = perf.BytesWritten.QuadPart;
            v.read_time = perf.ReadTime.QuadPart;
            v.write_time = perf.WriteTime.QuadPart;
            v.reads = perf.ReadCount;
            v.writes = perf.WriteCount;
            v.queue = perf.QueueDepth;
        }
        CloseHandle(handle);
        _snwprintf(name, ARRAY_SIZE(name), L"%u%s", i, letters[i]);
        if ((block = add_block(&obj, name))) put_physdisk(block, &obj, &v);
        total.read_bytes += v.read_bytes;
        total.write_bytes += v.write_bytes;
        total.read_time += v.read_time;
        total.write_time += v.write_time;
        total.reads += v.reads;
        total.writes += v.writes;
        total.queue += v.queue;
    }
    {
        BYTE *block = add_block(&obj, L"_Total");
        if (block) put_physdisk(block, &obj, &total);
    }
    end_object(&obj);
}

/* MIB_IFROW as GetIfTable returns it (iphlpapi is loaded only when Network Interface is asked for) */
struct perf_ifrow
{
    WCHAR wszName[256];
    DWORD dwIndex, dwType, dwMtu, dwSpeed, dwPhysAddrLen;
    BYTE bPhysAddr[8];
    DWORD dwAdminStatus, dwOperStatus, dwLastChange, dwInOctets, dwInUcastPkts, dwInNUcastPkts, dwInDiscards,
          dwInErrors, dwInUnknownProtos, dwOutOctets, dwOutUcastPkts, dwOutNUcastPkts, dwOutDiscards, dwOutErrors,
          dwOutQLen, dwDescrLen;
    BYTE bDescr[256];
};
struct perf_iftable { DWORD dwNumEntries; struct perf_ifrow table[1]; };
#define PERF_IF_TYPE_SOFTWARE_LOOPBACK 24

/* Network Interface: one instance per non-loopback interface, named after its description with the
 * characters Windows replaces in instance names; there is no _Total instance, as on Windows */
static void write_netif(struct writer *w, const LARGE_INTEGER *time, const LARGE_INTEGER *freq)
{
    DWORD (WINAPI *get_if_table)(struct perf_iftable *, ULONG *, BOOL) = NULL;
    struct perf_iftable *table = NULL;
    HMODULE iphlpapi = LoadLibraryW(L"iphlpapi.dll");
    ULONG size = 0;
    struct object obj;
    DWORD i;

    if (iphlpapi) get_if_table = (void *)GetProcAddress(iphlpapi, "GetIfTable");
    if (get_if_table && get_if_table(NULL, &size, FALSE) == ERROR_INSUFFICIENT_BUFFER && size &&
        (table = HeapAlloc(GetProcessHeap(), 0, size)) && get_if_table(table, &size, TRUE) != ERROR_SUCCESS)
    {
        HeapFree(GetProcessHeap(), 0, table);
        table = NULL;
    }

    begin_object(&obj, w, 510, netif_counters, ARRAY_SIZE(netif_counters), 0, time, freq);
    for (i = 0; table && i < table->dwNumEntries; i++)
    {
        const struct perf_ifrow *row = &table->table[i];
        WCHAR name[257];
        DWORD n, len = min(row->dwDescrLen, 256);
        BYTE *block;

        if (row->dwType == PERF_IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (n = 0; n < len && row->bDescr[n]; n++)
        {
            WCHAR c = row->bDescr[n];
            name[n] = c == '(' ? '[' : c == ')' ? ']' : (c == '#' || c == '/' || c == '\\') ? '_' : c;
        }
        name[n] = 0;
        if (!n) _snwprintf(name, ARRAY_SIZE(name), L"Interface %u", row->dwIndex);
        if (!(block = add_block(&obj, name))) continue;
        put_value(block, obj.spec, obj.offsets, NET_BYTES, (ULONGLONG)row->dwInOctets + row->dwOutOctets);
        put_value(block, obj.spec, obj.offsets, NET_RECV_BYTES, row->dwInOctets);
        put_value(block, obj.spec, obj.offsets, NET_SENT_BYTES, row->dwOutOctets);
        put_value(block, obj.spec, obj.offsets, NET_PACKETS, (ULONGLONG)row->dwInUcastPkts + row->dwInNUcastPkts +
                  row->dwOutUcastPkts + row->dwOutNUcastPkts);
        put_value(block, obj.spec, obj.offsets, NET_RECV_PACKETS, (ULONGLONG)row->dwInUcastPkts + row->dwInNUcastPkts);
        put_value(block, obj.spec, obj.offsets, NET_SENT_PACKETS, (ULONGLONG)row->dwOutUcastPkts + row->dwOutNUcastPkts);
        put_value(block, obj.spec, obj.offsets, NET_BANDWIDTH, row->dwSpeed);
    }
    end_object(&obj);
    if (table) HeapFree(GetProcessHeap(), 0, table);
    if (iphlpapi) FreeLibrary(iphlpapi);
}

static DWORD g_dwOpenCount = 0;

DWORD APIENTRY OpenPerfOS(LPWSTR lpDeviceNames)
{
    g_dwOpenCount++;
    perf_trace("Open", g_dwOpenCount, 0);
    return ERROR_SUCCESS;
}

DWORD APIENTRY ClosePerfOS(void)
{
    if (g_dwOpenCount > 0)
        g_dwOpenCount--;
    return ERROR_SUCCESS;
}

DWORD APIENTRY CollectPerfOSData(LPWSTR lpValueName, LPVOID *lppData, LPDWORD lpcbData, LPDWORD lpNumObjectTypes)
{
    static const DWORD system_id[] = { 2 }, memory_id[] = { 4 }, disk_id[] = { 236 }, processor_id[] = { 238 },
                       physdisk_id[] = { 234 }, netif_id[] = { 510 };
    SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION cpu[PERF_MAX_CPUS];
    struct perf_interrupt irq[PERF_MAX_CPUS];
    LARGE_INTEGER time, freq;
    struct writer w;
    SYSTEM_INFO si;
    ULONG cpus;
    DWORD objects = 0;

    if (!lppData || !lpcbData || !lpNumObjectTypes)
        return ERROR_INVALID_PARAMETER;
    perf_trace("Collect called buffer", *lpcbData, lpValueName ? lpValueName[0] : 0);

    GetSystemInfo(&si);
    cpus = min(si.dwNumberOfProcessors, PERF_MAX_CPUS);
    if (!cpus || NtQuerySystemInformation(SystemProcessorPerformanceInformation, cpu, cpus * sizeof(*cpu), NULL))
        return ERROR_NOT_READY;
    if (NtQuerySystemInformation(PERF_SYSTEM_INTERRUPT_INFORMATION, irq, cpus * sizeof(*irq), NULL))
        memset(irq, 0, sizeof(irq));

    /* perflib contract: write PERF_OBJECT_TYPE blocks at *lppData; the PERF_DATA_BLOCK header belongs to the caller */
    w.base = *lppData;
    w.size = *lppData ? *lpcbData : 0;
    w.used = 0;
    w.overflow = FALSE;
    NtQueryPerformanceCounter(&time, &freq);

    if (perf_query_wants(lpValueName, system_id, 1)) { write_system(&w, &time, &freq, irq, cpus); objects++; }
    if (perf_query_wants(lpValueName, memory_id, 1) && write_memory(&w, &time, &freq)) objects++;
    if (perf_query_wants(lpValueName, disk_id, 1)) { write_logicaldisk(&w, &time, &freq); objects++; }
    if (perf_query_wants(lpValueName, processor_id, 1)) { write_processor(&w, &time, &freq, cpu, cpus); objects++; }
    if (perf_query_wants(lpValueName, physdisk_id, 1)) { write_physicaldisk(&w, &time, &freq); objects++; }
    if (perf_query_wants(lpValueName, netif_id, 1)) { write_netif(&w, &time, &freq); objects++; }

    if (!objects)
    {
        *lpcbData = 0;
        *lpNumObjectTypes = 0;
        return ERROR_SUCCESS;
    }
    if (w.overflow)
        return ERROR_MORE_DATA;

    /* Report the data written and advance the caller's pointer past it */
    *lppData = w.base + w.used;
    *lpNumObjectTypes = objects;
    *lpcbData = w.used;
    perf_trace("Collect done objects", objects, w.used);
    return ERROR_SUCCESS;
}

BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpReserved)
{
    (void)hInstance;
    (void)dwReason;
    (void)lpReserved;
    return TRUE;
}
