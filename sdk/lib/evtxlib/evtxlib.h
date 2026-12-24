/*
 * PROJECT:     LiberNT event log
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     .evtx (Windows XML Event Log) codec shared by wevtapi and wevtsvc
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#ifndef __EVTXLIB_H
#define __EVTXLIB_H

#define EVTX_FILE_HEADER_SIZE   4096
#define EVTX_CHUNK_SIZE         0x10000
#define EVTX_CHUNK_DATA_START   512

/* File header flags */
#define EVTX_FILE_DIRTY         0x0001
#define EVTX_FILE_FULL          0x0002

/* Writer state of one chunk being filled (the chunk buffer is the caller's) */
typedef struct evtx_writer
{
    HANDLE file;                 /* unused by the chunk API */
    BYTE *chunk;
    DWORD pos;                   /* encode cursor inside the chunk */
    DWORD used;                  /* end of the last complete record */
    DWORD last_record;           /* offset of the last complete record */
    DWORD records;               /* records in this chunk */
    ULONGLONG first_id, last_id;
    ULONGLONG chunks;            /* unused by the chunk API */
    ULONGLONG next_id;           /* unused by the chunk API */
    BOOL overflow;
    DWORD ntemplates;            /* templates defined in this chunk */
    DWORD template_strings[64];  /* their shape: number of insertion strings */
    DWORD template_offsets[64];
} EVTX_CHUNK_WRITER;

typedef enum
{
    EVTX_ADD_OK,
    EVTX_ADD_FULL,               /* does not fit in what is left: finish this chunk, start another */
    EVTX_ADD_TOO_BIG             /* does not fit even an empty chunk */
} EVTX_ADD_RESULT;

/* Writer */
VOID EvtxChunkInit(EVTX_CHUNK_WRITER *Writer, BYTE *Chunk);
BOOL EvtxChunkResume(EVTX_CHUNK_WRITER *Writer, BYTE *Chunk, DWORD End);
EVTX_ADD_RESULT EvtxChunkAddRecord(EVTX_CHUNK_WRITER *Writer, const EVENTLOGRECORD *Record, PCWSTR Channel,
                                   ULONGLONG RecordId, ULONGLONG WrittenTime);
VOID EvtxChunkFinish(EVTX_CHUNK_WRITER *Writer);
VOID EvtxBuildFileHeader(BYTE *Header, ULONGLONG FirstChunk, ULONGLONG LastChunk, ULONGLONG NextRecordId,
                         DWORD ChunkCount, DWORD Flags);

/* Reader */
BOOL EvtxIsFileHeader(const BYTE *Data, SIZE_T Size);
BOOL EvtxIsChunk(const BYTE *Chunk);
DWORD EvtxChunkValidEnd(const BYTE *Chunk, BOOL *Intact);
BOOL EvtxChunkNextRecord(const BYTE *Chunk, DWORD End, DWORD *Offset, DWORD *Size, ULONGLONG *RecordId,
                         ULONGLONG *WrittenTime);
EVENTLOGRECORD *EvtxDecodeRecord(const BYTE *Chunk, DWORD End, DWORD Offset, PWSTR *Channel);
/* As EvtxDecodeRecord, and the Event element as stored (free with EvtxFree; NULL if it cannot be rendered) */
EVENTLOGRECORD *EvtxDecodeRecordXml(const BYTE *Chunk, DWORD End, DWORD Offset, PWSTR *Channel, PWSTR *Xml);
EVENTLOGRECORD *EvtxDecodeRecordXmlTime(const BYTE *Chunk, DWORD End, DWORD Offset, PWSTR *Channel,
                                      PWSTR *Xml, ULONGLONG *TimeCreated);
VOID EvtxFree(PVOID Ptr);

/* Time helpers: classic seconds since 1970 <-> FILETIME */
#define EVTX_FILETIME_1970 ((ULONGLONG)116444736000000000)

#endif /* __EVTXLIB_H */
