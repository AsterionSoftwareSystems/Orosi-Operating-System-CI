/*
 * PROJECT:     LiberNT event log
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     .evtx log store behind evtlib (wevtsvc); NDK and Win32 compatible types only
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#ifndef __EVTXSTORE_H
#define __EVTXSTORE_H

/* File access of the caller (evtlib passes its log file callbacks through these) */
typedef struct _EVTX_STORE_IO
{
    PVOID Context;
    NTSTATUS (NTAPI *Read)(PVOID Context, ULONGLONG Offset, PVOID Buffer, ULONG Length, PULONG Done);
    NTSTATUS (NTAPI *Write)(PVOID Context, ULONGLONG Offset, const VOID *Buffer, ULONG Length);
    NTSTATUS (NTAPI *SetSize)(PVOID Context, ULONGLONG Size);
    NTSTATUS (NTAPI *Flush)(PVOID Context);
} EVTX_STORE_IO;

/* Flags reported like the classic header flags */
#define EVTX_STORE_LOGFULL_WRITTEN  4

/* TRUE when the file is (or, for a new one, is to be) a .evtx log */
BOOLEAN NTAPI EvtxStoreProbe(const EVTX_STORE_IO *Io, PCWSTR FileName, ULONG FileNameLength, BOOLEAN CreateNew);

NTSTATUS NTAPI EvtxStoreOpen(const EVTX_STORE_IO *Io, PCWSTR FileName, ULONG FileNameLength, BOOLEAN CreateNew,
                             BOOLEAN ReadOnly, ULONG MaxSize, ULONG Retention, PVOID *Store);
NTSTATUS NTAPI EvtxStoreRead(PVOID Store, ULONG RecordNumber, PVOID Record, SIZE_T BufSize, PSIZE_T BytesRead,
                             PSIZE_T BytesNeeded);
NTSTATUS NTAPI EvtxStoreWrite(PVOID Store, PVOID Record, SIZE_T Size);
NTSTATUS NTAPI EvtxStoreClear(PVOID Store);
NTSTATUS NTAPI EvtxStoreFlush(PVOID Store);
NTSTATUS NTAPI EvtxStoreBackup(PVOID Store, const EVTX_STORE_IO *Target);
VOID NTAPI EvtxStoreClose(PVOID Store);
ULONG NTAPI EvtxStoreOldest(PVOID Store);
ULONG NTAPI EvtxStoreCurrent(PVOID Store);
ULONG NTAPI EvtxStoreFlags(PVOID Store);
NTSTATUS NTAPI EvtxStoreSetNextRecord(PVOID Store, ULONG NextRecord);
/* The nearest existing record number after (Forward) or before Number, 0 when none */
ULONG NTAPI EvtxStoreNextRecord(PVOID Store, ULONG Number, BOOLEAN Forward);

#endif /* __EVTXSTORE_H */
