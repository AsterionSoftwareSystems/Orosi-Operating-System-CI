/*
 * PROJECT:         ReactOS DiskPart
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            base/system/diskpart/misc.c
 * PURPOSE:         Manages all the partitions of the OS in an interactive way.
 * PROGRAMMERS:     Eric Kohl
 */

#include "diskpart.h"

/* FUNCTIONS ******************************************************************/

BOOL
IsDecString(
    _In_ PWSTR pszDecString)
{
    PWSTR ptr;

    if ((pszDecString == NULL) || (*pszDecString == UNICODE_NULL))
        return FALSE;

    ptr = pszDecString;
    while (*ptr != UNICODE_NULL)
    {
        if (!iswdigit(*ptr))
            return FALSE;

        ptr++;
    }

    return TRUE;
}


BOOL
IsHexString(
    _In_ PWSTR pszHexString)
{
    PWSTR ptr;

    if ((pszHexString == NULL) || (*pszHexString == UNICODE_NULL))
        return FALSE;

    ptr = pszHexString;
    while (*ptr != UNICODE_NULL)
    {
        if (!iswxdigit(*ptr))
            return FALSE;

        ptr++;
    }

    return TRUE;
}

WCHAR
IsDriveLetter(
    _In_ PWSTR pszString)
{
    INT nLength;

    nLength = wcslen(pszString);
    if ((nLength == 0) || (nLength > 2))
        return UNICODE_NULL;

    if (!iswalpha(pszString[0]))
        return UNICODE_NULL;

    if ((nLength > 1) && (pszString[1] != L':'))
        return UNICODE_NULL;

    return pszString[0];
}

BOOL
HasPrefix(
    _In_ PWSTR pszString,
    _In_ PWSTR pszPrefix,
    _Out_opt_ PWSTR *ppszSuffix)
{
    INT nPrefixLength, ret;

    nPrefixLength = wcslen(pszPrefix);
    ret = _wcsnicmp(pszString, pszPrefix, nPrefixLength);
    if ((ret == 0) && (ppszSuffix != NULL))
        *ppszSuffix = &pszString[nPrefixLength];

    return (ret == 0);
}


ULONGLONG
RoundingDivide(
    _In_ ULONGLONG Dividend,
    _In_ ULONGLONG Divisor)
{
    return (Dividend + Divisor / 2) / Divisor;
}


PWSTR
DuplicateQuotedString(
    _In_ PWSTR pszInString)
{
    PWSTR pszOutString = NULL;
    PWSTR pStart, pEnd;
    INT nLength;

    if ((pszInString == NULL) || (pszInString[0] == UNICODE_NULL))
        return NULL;

    if (pszInString[0] == L'"')
    {
        if (pszInString[1] == UNICODE_NULL)
            return NULL;

        pStart = &pszInString[1];
        pEnd = wcschr(pStart, '"');
        if (pEnd == NULL)
        {
            nLength = wcslen(pStart);
        }
        else
        {
            nLength = (pEnd - pStart);
        }
    }
    else
    {
        pStart = pszInString;
        nLength = wcslen(pStart);
    }

    pszOutString = RtlAllocateHeap(RtlGetProcessHeap(),
                                   HEAP_ZERO_MEMORY,
                                   (nLength + 1) * sizeof(WCHAR));
    if (pszOutString == NULL)
        return NULL;

    wcsncpy(pszOutString, pStart, nLength);

    return pszOutString;
}


PWSTR
DuplicateString(
    _In_ PWSTR pszInString)
{
    PWSTR pszOutString = NULL;
    INT nLength;

    if ((pszInString == NULL) || (pszInString[0] == UNICODE_NULL))
        return NULL;

    nLength = wcslen(pszInString);
    pszOutString = RtlAllocateHeap(RtlGetProcessHeap(),
                                   HEAP_ZERO_MEMORY,
                                   (nLength + 1) * sizeof(WCHAR));
    if (pszOutString == NULL)
        return NULL;

    wcscpy(pszOutString, pszInString);

    return pszOutString;
}


VOID
CreateGUID(
    _Out_ GUID *pGuid)
{
    RtlGenRandom(pGuid, sizeof(*pGuid));
    /* Clear the version bits and set the version (4) */
    pGuid->Data3 &= 0x0fff;
    pGuid->Data3 |= (4 << 12);
    /* Set the topmost bits of Data4 (clock_seq_hi_and_reserved) as
     * specified in RFC 4122, section 4.4.
     */
    pGuid->Data4[0] &= 0x3f;
    pGuid->Data4[0] |= 0x80;
}


VOID
CreateSignature(
    _Out_ PDWORD pSignature)
{
    LARGE_INTEGER SystemTime;
    TIME_FIELDS TimeFields;
    PUCHAR Buffer;

    NtQuerySystemTime(&SystemTime);
    RtlTimeToTimeFields(&SystemTime, &TimeFields);

    Buffer = (PUCHAR)pSignature;
    Buffer[0] = (UCHAR)(TimeFields.Year & 0xFF) + (UCHAR)(TimeFields.Hour & 0xFF);
    Buffer[1] = (UCHAR)(TimeFields.Year >> 8) + (UCHAR)(TimeFields.Minute & 0xFF);
    Buffer[2] = (UCHAR)(TimeFields.Month & 0xFF) + (UCHAR)(TimeFields.Second & 0xFF);
    Buffer[3] = (UCHAR)(TimeFields.Day & 0xFF) + (UCHAR)(TimeFields.Milliseconds & 0xFF);
}


VOID
PrintGUID(
    _Out_ PWSTR pszBuffer,
    _In_ GUID *pGuid)
{
    _swprintf(pszBuffer,
              L"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
              pGuid->Data1,
              pGuid->Data2,
              pGuid->Data3,
              pGuid->Data4[0],
              pGuid->Data4[1],
              pGuid->Data4[2],
              pGuid->Data4[3],
              pGuid->Data4[4],
              pGuid->Data4[5],
              pGuid->Data4[6],
              pGuid->Data4[7]);
}

static
BYTE
CharToByte(
    WCHAR Char)
{
    if (iswdigit(Char))
    {
        return (BYTE)((INT)Char - (INT)'0');
    }
    else if (iswalpha(Char))
    {
        if (iswupper(Char))
            return (INT)Char - ((INT)'A' - 10);
        else
            return (INT)Char - ((INT)'a' - 10);
    }
    return 0;
}


BOOL
StringToGUID(
    _Out_ GUID *pGuid,
    _In_ PWSTR pszString)
{
    INT i;

    if (pszString == NULL)
        return FALSE;

    pGuid->Data1 = 0;
    for (i = 0; i < 8; i++)
    {
        if (!iswxdigit(pszString[i]))
            return FALSE;

        pGuid->Data1 = (pGuid->Data1 << 4) | CharToByte(pszString[i]);
    }

    if (pszString[8] != L'-')
        return FALSE;

    pGuid->Data2 = 0;
    for (i = 9; i < 13; i++)
    {
        if (!iswxdigit(pszString[i]))
            return FALSE;

        pGuid->Data2 = (pGuid->Data2 << 4) | CharToByte(pszString[i]);
    }

    if (pszString[13] != L'-')
        return FALSE;

    pGuid->Data3 = 0;
    for (i = 14; i < 18; i++)
    {
        if (!iswxdigit(pszString[i]))
            return FALSE;

        pGuid->Data3 = (pGuid->Data3 << 4) | CharToByte(pszString[i]);
    }

    if (pszString[18] != L'-')
        return FALSE;

    for (i = 19; i < 36; i += 2)
    {
        if (i == 23)
        {
            if (pszString[i] != L'-')
                return FALSE;
            i++;
        }

        if (!iswxdigit(pszString[i]) || !iswxdigit(pszString[i + 1]))
            return FALSE;

        pGuid->Data4[(i - 19) / 2] = CharToByte(pszString[i]) << 4 | CharToByte(pszString[i + 1]);
    }

    if (pszString[36] == L'\0')
        return TRUE;

    return FALSE;
}


VOID
PrintBusType(
    _Out_ PWSTR pszBuffer,
    _In_ INT cchBufferMax,
    _In_ STORAGE_BUS_TYPE BusType)
{
    if (BusType <= BusTypeMax)
        LoadStringW(GetModuleHandle(NULL),
                    IDS_BUSTYPE_UNKNOWN + BusType,
                    pszBuffer,
                    cchBufferMax);
    else
        LoadStringW(GetModuleHandle(NULL),
                    IDS_BUSTYPE_OTHER,
                    pszBuffer,
                    cchBufferMax);
}

/* Unimplemented command: the VDS "not supported" error and the service-failure exit code, so a script stops here */
EXIT_CODE
ReportNotSupported(VOID)
{
    ConResPuts(StdOut, IDS_ERROR_NOT_SUPPORTED);
    return EXIT_SERVICE;
}

/* Operation refused or failed by the system: Win11's generic error line with the Win32 text of the status, service-failure exit code */
EXIT_CODE
ReportNtError(
    _In_ NTSTATUS Status)
{
    WCHAR szMessage[256];
    DWORD dwLength;

    dwLength = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                              NULL,
                              RtlNtStatusToDosError(Status),
                              0,
                              szMessage,
                              ARRAYSIZE(szMessage),
                              NULL);
    while ((dwLength > 0) && ((szMessage[dwLength - 1] == L'\r') || (szMessage[dwLength - 1] == L'\n')))
        szMessage[--dwLength] = UNICODE_NULL;
    if (dwLength == 0)
        StringCchPrintfW(szMessage, ARRAYSIZE(szMessage), L"0x%08lx", Status);

    ConResPrintf(StdOut, IDS_ERROR_ENCOUNTERED, szMessage);
    return EXIT_SERVICE;
}

/* Disk-level IOCTLs go to \Device\HarddiskN\Partition0 */
static
NTSTATUS
OpenDiskDevice(
    _In_ ULONG DiskNumber,
    _In_ ACCESS_MASK DesiredAccess,
    _Out_ PHANDLE FileHandle)
{
    WCHAR szPath[MAX_PATH];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;

    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"\\Device\\Harddisk%lu\\Partition0", DiskNumber);
    RtlInitUnicodeString(&Name, szPath);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtOpenFile(FileHandle,
                      DesiredAccess | SYNCHRONIZE,
                      &ObjectAttributes,
                      &Iosb,
                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                      FILE_SYNCHRONOUS_IO_NONALERT);
}

NTSTATUS
QueryDiskOffline(
    _In_ ULONG DiskNumber,
    _Out_ PBOOL Offline)
{
    HANDLE FileHandle;
    IO_STATUS_BLOCK Iosb;
    GET_DISK_ATTRIBUTES Attributes;
    NTSTATUS Status;

    *Offline = FALSE;
    Status = OpenDiskDevice(DiskNumber, FILE_READ_ATTRIBUTES, &FileHandle);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = NtDeviceIoControlFile(FileHandle, NULL, NULL, NULL, &Iosb,
                                   IOCTL_DISK_GET_DISK_ATTRIBUTES,
                                   NULL, 0, &Attributes, sizeof(Attributes));
    NtClose(FileHandle);
    if (NT_SUCCESS(Status))
        *Offline = (Attributes.Attributes & DISK_ATTRIBUTE_OFFLINE) != 0;
    return Status;
}

/* Rebuilds the disk and volume lists after a disk changed state and re-selects the disk by number */
VOID
RescanKeepingDisk(
    _In_ ULONG DiskNumber)
{
    PLIST_ENTRY Entry;

    DestroyVolumeList();
    DestroyPartitionList();
    CreatePartitionList();
    CreateVolumeList();
    CurrentDisk = NULL;
    CurrentPartition = NULL;
    CurrentVolume = NULL;
    for (Entry = DiskListHead.Flink; Entry != &DiskListHead; Entry = Entry->Flink)
    {
        PDISKENTRY DiskEntry = CONTAINING_RECORD(Entry, DISKENTRY, ListEntry);
        if (DiskEntry->DiskNumber == DiskNumber)
        {
            CurrentDisk = DiskEntry;
            break;
        }
    }
}

/* Persisted like Disk Management does it; partmgr re-signs a colliding disk before it comes online */
NTSTATUS
SetDiskOffline(
    _In_ ULONG DiskNumber,
    _In_ BOOL Offline)
{
    HANDLE FileHandle;
    IO_STATUS_BLOCK Iosb;
    SET_DISK_ATTRIBUTES Attributes = {0};
    NTSTATUS Status;

    Attributes.Version = sizeof(Attributes);
    Attributes.Persist = TRUE;
    Attributes.Attributes = Offline ? DISK_ATTRIBUTE_OFFLINE : 0;
    Attributes.AttributesMask = DISK_ATTRIBUTE_OFFLINE;
    Status = OpenDiskDevice(DiskNumber, GENERIC_READ | GENERIC_WRITE, &FileHandle);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = NtDeviceIoControlFile(FileHandle, NULL, NULL, NULL, &Iosb,
                                   IOCTL_DISK_SET_DISK_ATTRIBUTES,
                                   &Attributes, sizeof(Attributes), NULL, 0);
    NtClose(FileHandle);
    return Status;
}
