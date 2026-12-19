/*
 * PROJECT:     Orosi Event Log
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Channel name rules shared by the EventLog service (wevtsvc) and wevtapi:
 *              which WINEVT channels get a log file, and where that file is.
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#ifndef _EVTCHANNEL_H_
#define _EVTCHANNEL_H_

#define EVT_WINEVT_KEY          L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WINEVT"
#define EVT_CHANNEL_TYPE_ADMIN          0
#define EVT_CHANNEL_TYPE_OPERATIONAL    1

/*
 * The fields of a modern event that a classic record has no slot for. The EventLog
 * service appends this block at the very end of a channel record's data, after the
 * PID/TID pair; a reader that does not know it sees a few more bytes of data.
 * A classic record whose own data happens to end in the same 64 bytes (length 64 and
 * magic "EVX1") would be read as having the block; the store accepts that.
 */
#define EVT_CHANNEL_EXTRA_MAGIC         0x31585645  /* "EVX1" */
#define EVT_CHANNEL_EXTRA_ACTIVITY      0x0001
#define EVT_CHANNEL_EXTRA_RELATED       0x0002

typedef struct _EVT_CHANNEL_EXTRA
{
    UCHAR Version;
    UCHAR Opcode;
    USHORT Flags;               /* EVT_CHANNEL_EXTRA_ACTIVITY, EVT_CHANNEL_EXTRA_RELATED */
    ULONG ProcessId;
    ULONGLONG Keywords;
    GUID ActivityId;
    GUID RelatedActivityId;
    ULONG ThreadId;
    ULONG Reserved;
    ULONG Length;               /* sizeof(EVT_CHANNEL_EXTRA) */
    ULONG Magic;                /* EVT_CHANNEL_EXTRA_MAGIC */
} EVT_CHANNEL_EXTRA, *PEVT_CHANNEL_EXTRA;

/* The block of a record's data, if it ends with one. */
static __inline BOOL
EvtChannelRecordExtra(const BYTE *Data, ULONG Length, PEVT_CHANNEL_EXTRA Extra)
{
    if (!Data || Length < sizeof(*Extra))
        return FALSE;
    memcpy(Extra, Data + Length - sizeof(*Extra), sizeof(*Extra));
    return Extra->Magic == EVT_CHANNEL_EXTRA_MAGIC && Extra->Length == sizeof(*Extra);
}

/*
 * A channel name becomes a file name: allow letters, digits, '-', '_', '.', ' ' and
 * '/' (written as %4), reject '..', a leading or trailing dot or space, reserved
 * device names and paths that do not fit.
 */
static __inline BOOL
EvtChannelNameIsHostable(PCWSTR Name)
{
    static const PCWSTR Devices[] = { L"CON", L"PRN", L"AUX", L"NUL" };
    WCHAR Head[5];
    SIZE_T Length, i;
    PCWSTR p;

    Length = wcslen(Name);
    if (!Length || Length > 200)
        return FALSE;
    if (Name[0] == L'.' || Name[0] == L' ' || Name[0] == L'/' ||
        Name[Length - 1] == L'.' || Name[Length - 1] == L' ' || Name[Length - 1] == L'/')
        return FALSE;
    if (wcsstr(Name, L".."))
        return FALSE;
    for (p = Name; *p; p++)
    {
        if (!((*p >= L'a' && *p <= L'z') || (*p >= L'A' && *p <= L'Z') || (*p >= L'0' && *p <= L'9') ||
              *p == L'-' || *p == L'_' || *p == L'.' || *p == L' ' || *p == L'/'))
            return FALSE;
    }

    /* the device check applies to the part before the first '.' */
    for (i = 0; i < 4 && Name[i] && Name[i] != L'.'; i++)
        Head[i] = (Name[i] >= L'a' && Name[i] <= L'z') ? Name[i] - (L'a' - L'A') : Name[i];
    Head[i] = 0;
    if (Name[i] == 0 || Name[i] == L'.')
    {
        for (i = 0; i < ARRAYSIZE(Devices); i++)
        {
            if (!wcscmp(Head, Devices[i]))
                return FALSE;
        }
        if (wcslen(Head) == 4 && (!wcsncmp(Head, L"COM", 3) || !wcsncmp(Head, L"LPT", 3)) &&
            Head[3] >= L'1' && Head[3] <= L'9')
            return FALSE;
    }
    return TRUE;
}

/* %SystemRoot%\System32\winevt\Logs\<name with '/' as %4>.evtx (the EVT-2 interim store was .evt) */
static __inline BOOL
EvtChannelFilePath(PCWSTR Name, PWSTR Path, DWORD Count)
{
    static const WCHAR Tail[] = L"\\System32\\winevt\\Logs\\";
    static const WCHAR Ext[] = L".evtx";
    DWORD Used, i;
    PCWSTR p;

    /* only the %SystemRoot% prefix is expanded: "%4" in the name is literal */
    Used = ExpandEnvironmentStringsW(L"%SystemRoot%", Path, Count);
    if (!Used || Used > Count)
        return FALSE;
    Used--; /* drop the terminator */
    for (i = 0; Tail[i]; i++)
    {
        if (Used + 1 >= Count)
            return FALSE;
        Path[Used++] = Tail[i];
    }
    for (p = Name; *p; p++)
    {
        if (Used + 3 >= Count)
            return FALSE;
        if (*p == L'/')
        {
            Path[Used++] = L'%';
            Path[Used++] = L'4';
        }
        else
        {
            Path[Used++] = *p;
        }
    }
    for (i = 0; Ext[i]; i++)
    {
        if (Used + 1 >= Count)
            return FALSE;
        Path[Used++] = Ext[i];
    }
    Path[Used] = 0;
    return TRUE;
}

/* The channel's log file: the File value of its WINEVT key (wevtutil sl /lfn), else the default path */
static __inline BOOL
EvtChannelConfiguredFilePath(HKEY Key, PCWSTR Name, PWSTR Path, DWORD Count)
{
    WCHAR Raw[MAX_PATH];
    DWORD Size = sizeof(Raw), Used;

    if (Key && RegGetValueW(Key, NULL, L"File", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                            NULL, Raw, &Size) == ERROR_SUCCESS && Raw[0])
    {
        Used = ExpandEnvironmentStringsW(Raw, Path, Count);
        return Used && Used <= Count;
    }
    return EvtChannelFilePath(Name, Path, Count);
}

#endif /* _EVTCHANNEL_H_ */
