/*
 * COPYRIGHT:         See COPYING in the top level directory
 * PROJECT:           ReactOS system libraries
 * PURPOSE:           Timezone functions
 * FILE:              lib/rtl/timezone.c
 * PROGRAMER:         Eric Kohl
 */

/* INCLUDES *****************************************************************/

#include <rtl.h>

#define NDEBUG
#include <debug.h>

/* FUNCTIONS ***************************************************************/

/*
 * @implemented
 */
NTSTATUS
NTAPI
RtlQueryTimeZoneInformation(PRTL_TIME_ZONE_INFORMATION TimeZoneInformation)
{
    RTL_QUERY_REGISTRY_TABLE QueryTable[8];
    UNICODE_STRING StandardName;
    UNICODE_STRING DaylightName;
    TIME_FIELDS StandardDate, DaylightDate;
    NTSTATUS Status;

    DPRINT("RtlQueryTimeZoneInformation()\n");

    PAGED_CODE_RTL();

    if (RtlpGetMode() == UserMode)
    {
        return ZwQuerySystemInformation(SystemCurrentTimeZoneInformation,
                                        TimeZoneInformation,
                                        sizeof(*TimeZoneInformation),
                                        NULL);
    }

    RtlZeroMemory(QueryTable,
                  sizeof(QueryTable));

    StandardName.Length = 0;
    StandardName.MaximumLength = 32 * sizeof(WCHAR);
    StandardName.Buffer = TimeZoneInformation->StandardName;

    DaylightName.Length = 0;
    DaylightName.MaximumLength = 32 * sizeof(WCHAR);
    DaylightName.Buffer = TimeZoneInformation->DaylightName;

    /*
     * StandardStart and DaylightStart are 16-byte REG_BINARY values. A direct query of a value
     * larger than a ULONG needs the buffer to start with its negated size (the Windows contract
     * that RtlQueryRegistryValues follows); without it the first LONG is read as a size header,
     * the dates come back zeroed or shifted, Month reads 0 and daylight time never applies.
     */
    *(PLONG)&StandardDate = -(LONG)sizeof(StandardDate);
    *(PLONG)&DaylightDate = -(LONG)sizeof(DaylightDate);

    QueryTable[0].Name = L"Bias";
    QueryTable[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    QueryTable[0].EntryContext = &TimeZoneInformation->Bias;

    QueryTable[1].Name = L"StandardName";
    QueryTable[1].Flags = RTL_QUERY_REGISTRY_DIRECT;
    QueryTable[1].EntryContext = &StandardName;

    QueryTable[2].Name = L"StandardBias";
    QueryTable[2].Flags = RTL_QUERY_REGISTRY_DIRECT;
    QueryTable[2].EntryContext = &TimeZoneInformation->StandardBias;

    QueryTable[3].Name = L"StandardStart";
    QueryTable[3].Flags = RTL_QUERY_REGISTRY_DIRECT;
    QueryTable[3].EntryContext = &StandardDate;

    QueryTable[4].Name = L"DaylightName";
    QueryTable[4].Flags = RTL_QUERY_REGISTRY_DIRECT;
    QueryTable[4].EntryContext = &DaylightName;

    QueryTable[5].Name = L"DaylightBias";
    QueryTable[5].Flags = RTL_QUERY_REGISTRY_DIRECT;
    QueryTable[5].EntryContext = &TimeZoneInformation->DaylightBias;

    QueryTable[6].Name = L"DaylightStart";
    QueryTable[6].Flags = RTL_QUERY_REGISTRY_DIRECT;
    QueryTable[6].EntryContext = &DaylightDate;

    Status = RtlQueryRegistryValues(RTL_REGISTRY_CONTROL,
                                    L"TimeZoneInformation",
                                    QueryTable,
                                    NULL,
                                    NULL);

    /* A value that is absent leaves the size marker: no transition date */
    if (*(PLONG)&StandardDate == -(LONG)sizeof(StandardDate))
        RtlZeroMemory(&StandardDate, sizeof(StandardDate));
    if (*(PLONG)&DaylightDate == -(LONG)sizeof(DaylightDate))
        RtlZeroMemory(&DaylightDate, sizeof(DaylightDate));
    TimeZoneInformation->StandardDate = StandardDate;
    TimeZoneInformation->DaylightDate = DaylightDate;

    return Status;
}


NTSTATUS
NTAPI
RtlQueryDynamicTimeZoneInformation(PRTL_DYNAMIC_TIME_ZONE_INFORMATION TimeZoneInformation)
{
    PAGED_CODE_RTL();

    return ZwQuerySystemInformation(SystemDynamicTimeZoneInformation,
                                    TimeZoneInformation,
                                    sizeof(*TimeZoneInformation),
                                    NULL);
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
RtlSetTimeZoneInformation(PRTL_TIME_ZONE_INFORMATION TimeZoneInformation)
{
    SIZE_T Length;
    NTSTATUS Status;

    DPRINT("RtlSetTimeZoneInformation()\n");

    PAGED_CODE_RTL();

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"Bias",
                                   REG_DWORD,
                                   &TimeZoneInformation->Bias,
                                   sizeof(LONG));
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Length = (wcslen(TimeZoneInformation->StandardName) + 1) * sizeof(WCHAR);
    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"StandardName",
                                   REG_SZ,
                                   TimeZoneInformation->StandardName,
                                   (ULONG)Length);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"StandardBias",
                                   REG_DWORD,
                                   &TimeZoneInformation->StandardBias,
                                   sizeof(LONG));
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"StandardStart",
                                   REG_BINARY,
                                   &TimeZoneInformation->StandardDate,
                                   sizeof(SYSTEMTIME));
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Length = (wcslen(TimeZoneInformation->DaylightName) + 1) * sizeof(WCHAR);
    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"DaylightName",
                                   REG_SZ,
                                   TimeZoneInformation->DaylightName,
                                   (ULONG)Length);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"DaylightBias",
                                   REG_DWORD,
                                   &TimeZoneInformation->DaylightBias,
                                   sizeof(LONG));
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                   L"TimeZoneInformation",
                                   L"DaylightStart",
                                   REG_BINARY,
                                   &TimeZoneInformation->DaylightDate,
                                   sizeof(SYSTEMTIME));

    return Status;
}

/* EOF */
