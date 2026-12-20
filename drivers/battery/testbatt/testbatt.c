/*
 * PROJECT:     Orosi lab drivers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A simulated system battery: a battery class device on a root-enumerated node, so that the
 *              power manager, the taskbar and Settings can be exercised on a machine with no battery.
 *              HKLM\SYSTEM\CurrentControlSet\Services\testbatt\Parameters: Percent (REG_DWORD, default 63),
 *              OnLine (REG_DWORD, 1 = AC plugged in, default 0), Charging (REG_DWORD, default 0).
 *              Lab only, never in an image: it has no remove or unload path, so once started it stays until reboot.
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <ntddk.h>
#include <batclass.h>
#include <wmilib.h>

#define TESTBATT_TAG          'tBtT'
#define TESTBATT_BATTERY_TAG  1
#define TESTBATT_FULL_MWH     48000
#define TESTBATT_DESIGN_MWH   50000
#define TESTBATT_RATE_MW      12000

typedef struct _TEST_BATTERY
{
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT Pdo;
    PDEVICE_OBJECT Lower;
    PVOID ClassData;
    ULONG Percent;
    ULONG OnLine;
    ULONG Charging;
} TEST_BATTERY, *PTEST_BATTERY;

DRIVER_INITIALIZE DriverEntry;

static
ULONG
TestBattReadParameter(
    _In_ HANDLE Key,
    _In_ PCWSTR Name,
    _In_ ULONG Default)
{
    UCHAR Buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    UNICODE_STRING ValueName;
    ULONG Length;

    RtlInitUnicodeString(&ValueName, Name);
    if (NT_SUCCESS(ZwQueryValueKey(Key, &ValueName, KeyValuePartialInformation, Info, sizeof(Buffer), &Length)) &&
        Info->Type == REG_DWORD && Info->DataLength == sizeof(ULONG))
    {
        return *(PULONG)Info->Data;
    }
    return Default;
}

static
VOID
TestBattReadParameters(
    _In_ PTEST_BATTERY Battery,
    _In_ PUNICODE_STRING RegistryPath)
{
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING ParametersName;
    HANDLE ServiceKey, ParametersKey;

    Battery->Percent = 63;
    Battery->OnLine = 0;
    Battery->Charging = 0;

    InitializeObjectAttributes(&Attributes, RegistryPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&ServiceKey, KEY_READ, &Attributes)))
        return;
    RtlInitUnicodeString(&ParametersName, L"Parameters");
    InitializeObjectAttributes(&Attributes, &ParametersName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, ServiceKey, NULL);
    if (NT_SUCCESS(ZwOpenKey(&ParametersKey, KEY_READ, &Attributes)))
    {
        Battery->Percent = min(TestBattReadParameter(ParametersKey, L"Percent", 63), 100);
        Battery->OnLine = TestBattReadParameter(ParametersKey, L"OnLine", 0) != 0;
        Battery->Charging = TestBattReadParameter(ParametersKey, L"Charging", 0) != 0;
        ZwClose(ParametersKey);
    }
    ZwClose(ServiceKey);
}

static
NTSTATUS
NTAPI
TestBattQueryTag(
    _In_ PVOID Context,
    _Out_ PULONG BatteryTag)
{
    UNREFERENCED_PARAMETER(Context);
    *BatteryTag = TESTBATT_BATTERY_TAG;
    return STATUS_SUCCESS;
}

static
NTSTATUS
TestBattReturn(
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size,
    _Out_writes_bytes_to_(BufferLength, *ReturnedLength) PVOID Buffer,
    _In_ ULONG BufferLength,
    _Out_ PULONG ReturnedLength)
{
    *ReturnedLength = Size;
    if (BufferLength < Size)
        return STATUS_BUFFER_TOO_SMALL;
    RtlCopyMemory(Buffer, Data, Size);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
TestBattQueryInformation(
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _In_ BATTERY_QUERY_INFORMATION_LEVEL Level,
    _In_ LONG AtRate,
    _Out_writes_bytes_to_(BufferLength, *ReturnedLength) PVOID Buffer,
    _In_ ULONG BufferLength,
    _Out_ PULONG ReturnedLength)
{
    static const WCHAR DeviceName[] = L"Orosi Test Battery";
    static const WCHAR Manufacturer[] = L"Leeway Open Software";
    static const WCHAR UniqueId[] = L"OrosiTestBattery0";
    PTEST_BATTERY Battery = Context;
    BATTERY_INFORMATION Information;
    BATTERY_REPORTING_SCALE Scale;
    ULONG Seconds;

    UNREFERENCED_PARAMETER(AtRate);
    *ReturnedLength = 0;
    if (BatteryTag != TESTBATT_BATTERY_TAG)
        return STATUS_NO_SUCH_DEVICE;

    switch (Level)
    {
        case BatteryInformation:
            RtlZeroMemory(&Information, sizeof(Information));
            Information.Capabilities = BATTERY_SYSTEM_BATTERY;
            Information.Technology = 1;
            RtlCopyMemory(Information.Chemistry, "LION", sizeof(Information.Chemistry));
            Information.DesignedCapacity = TESTBATT_DESIGN_MWH;
            Information.FullChargedCapacity = TESTBATT_FULL_MWH;
            Information.DefaultAlert1 = TESTBATT_FULL_MWH * 5 / 100;
            Information.DefaultAlert2 = TESTBATT_FULL_MWH * 10 / 100;
            Information.CycleCount = 12;
            return TestBattReturn(&Information, sizeof(Information), Buffer, BufferLength, ReturnedLength);
        case BatteryGranularityInformation:
            Scale.Capacity = TESTBATT_FULL_MWH;
            Scale.Granularity = TESTBATT_FULL_MWH / 100;
            return TestBattReturn(&Scale, sizeof(Scale), Buffer, BufferLength, ReturnedLength);
        case BatteryEstimatedTime:
            Seconds = Battery->OnLine ? BATTERY_UNKNOWN_TIME
                                      : (ULONG)(3600ULL * TESTBATT_FULL_MWH * Battery->Percent / 100 / TESTBATT_RATE_MW);
            return TestBattReturn(&Seconds, sizeof(Seconds), Buffer, BufferLength, ReturnedLength);
        case BatteryDeviceName:
            return TestBattReturn(DeviceName, sizeof(DeviceName), Buffer, BufferLength, ReturnedLength);
        case BatteryManufactureName:
            return TestBattReturn(Manufacturer, sizeof(Manufacturer), Buffer, BufferLength, ReturnedLength);
        case BatteryUniqueID:
            return TestBattReturn(UniqueId, sizeof(UniqueId), Buffer, BufferLength, ReturnedLength);
        default:
            return STATUS_INVALID_DEVICE_REQUEST;
    }
}

static
NTSTATUS
NTAPI
TestBattQueryStatus(
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _Out_ PBATTERY_STATUS BatteryStatus)
{
    PTEST_BATTERY Battery = Context;

    RtlZeroMemory(BatteryStatus, sizeof(*BatteryStatus));
    if (BatteryTag != TESTBATT_BATTERY_TAG)
        return STATUS_NO_SUCH_DEVICE;

    BatteryStatus->Capacity = TESTBATT_FULL_MWH * Battery->Percent / 100;
    BatteryStatus->Voltage = 11400;
    if (Battery->OnLine)
    {
        BatteryStatus->PowerState = BATTERY_POWER_ON_LINE;
        if (Battery->Charging && Battery->Percent < 100)
        {
            BatteryStatus->PowerState |= BATTERY_CHARGING;
            BatteryStatus->Rate = TESTBATT_RATE_MW;
        }
    }
    else
    {
        BatteryStatus->PowerState = BATTERY_DISCHARGING;
        BatteryStatus->Rate = -TESTBATT_RATE_MW;
        if (Battery->Percent <= 5)
            BatteryStatus->PowerState |= BATTERY_CRITICAL;
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
TestBattSetStatusNotify(
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _In_ PBATTERY_NOTIFY BatteryNotify)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(BatteryNotify);
    return BatteryTag == TESTBATT_BATTERY_TAG ? STATUS_NOT_SUPPORTED : STATUS_NO_SUCH_DEVICE;
}

static
NTSTATUS
NTAPI
TestBattDisableStatusNotify(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    return STATUS_NOT_SUPPORTED;
}

static
NTSTATUS
NTAPI
TestBattCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
TestBattDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PTEST_BATTERY Battery = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    Status = BatteryClassIoctl(Battery->ClassData, Irp);
    if (Status == STATUS_NOT_SUPPORTED)
    {
        Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        Status = STATUS_INVALID_DEVICE_REQUEST;
    }
    return Status;
}

static
NTSTATUS
NTAPI
TestBattSystemControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PTEST_BATTERY Battery = DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Battery->Lower, Irp);
}

static
NTSTATUS
NTAPI
TestBattPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PTEST_BATTERY Battery = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;
        default:
            break;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Battery->Lower, Irp);
}

static
NTSTATUS
NTAPI
TestBattPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PTEST_BATTERY Battery = DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Battery->Lower, Irp);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    BATTERY_MINIPORT_INFO Miniport;
    PDEVICE_OBJECT Pdo = NULL, Fdo;
    PTEST_BATTERY Battery;
    NTSTATUS Status;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TestBattCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TestBattCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = TestBattDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = TestBattSystemControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = TestBattPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = TestBattPower;

    /* A root-enumerated node of our own: the battery class needs a PDO for its device interface */
    Status = IoReportDetectedDevice(DriverObject, InterfaceTypeUndefined, (ULONG)-1, (ULONG)-1, NULL, NULL, FALSE, &Pdo);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = IoCreateDevice(DriverObject, sizeof(TEST_BATTERY), NULL, FILE_DEVICE_BATTERY, FILE_DEVICE_SECURE_OPEN, FALSE, &Fdo);
    if (!NT_SUCCESS(Status))
        return Status;
    Battery = Fdo->DeviceExtension;
    RtlZeroMemory(Battery, sizeof(*Battery));
    Battery->Self = Fdo;
    Battery->Pdo = Pdo;
    Battery->Lower = IoAttachDeviceToDeviceStack(Fdo, Pdo);
    if (!Battery->Lower)
    {
        IoDeleteDevice(Fdo);
        return STATUS_NO_SUCH_DEVICE;
    }
    TestBattReadParameters(Battery, RegistryPath);
    Fdo->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    Fdo->Flags &= ~DO_DEVICE_INITIALIZING;

    RtlZeroMemory(&Miniport, sizeof(Miniport));
    Miniport.MajorVersion = BATTERY_CLASS_MAJOR_VERSION;
    Miniport.MinorVersion = BATTERY_CLASS_MINOR_VERSION;
    Miniport.Context = Battery;
    Miniport.QueryTag = TestBattQueryTag;
    Miniport.QueryInformation = TestBattQueryInformation;
    Miniport.QueryStatus = TestBattQueryStatus;
    Miniport.SetStatusNotify = TestBattSetStatusNotify;
    Miniport.DisableStatusNotify = TestBattDisableStatusNotify;
    Miniport.Pdo = Pdo;
    Miniport.DeviceName = NULL;
    Status = BatteryClassInitializeDevice(&Miniport, &Battery->ClassData);
    if (!NT_SUCCESS(Status))
    {
        IoDetachDevice(Battery->Lower);
        IoDeleteDevice(Fdo);
        return Status;
    }
    return STATUS_SUCCESS;
}
