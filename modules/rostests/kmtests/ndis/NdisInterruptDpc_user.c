/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Checks that NDIS runs the DPCs a miniport ISR and DPC request
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <winuser.h>
#include <setupapi.h>
#include <newdev.h>
#include "NdisInterruptDpc.h"

static BOOL NdisIntDevicePresent(VOID)
{
    static const DWORD Properties[] = { SPDRP_HARDWAREID, SPDRP_COMPATIBLEIDS };
    SP_DEVINFO_DATA Device = { sizeof(Device) };
    WCHAR Ids[512];
    HDEVINFO Devices;
    BOOL Found = FALSE;
    DWORD Index, Property;
    PWSTR Id;

    Devices = SetupDiGetClassDevsW(NULL, L"PCI", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (Devices == INVALID_HANDLE_VALUE)
        return FALSE;
    for (Index = 0; !Found && SetupDiEnumDeviceInfo(Devices, Index, &Device); ++Index)
    {
        for (Property = 0; !Found && Property < RTL_NUMBER_OF(Properties); ++Property)
        {
            ZeroMemory(Ids, sizeof(Ids));
            if (!SetupDiGetDeviceRegistryPropertyW(Devices, &Device, Properties[Property], NULL, (PBYTE)Ids,
                                                   sizeof(Ids) - sizeof(WCHAR), NULL))
                continue;
            for (Id = Ids; *Id && !Found; Id += wcslen(Id) + 1)
                Found = !_wcsicmp(Id, NDISINT_HARDWARE_ID);
        }
    }
    SetupDiDestroyDeviceInfoList(Devices);
    return Found;
}

static ULONG NdisIntRead(HKEY Key, PCWSTR Name)
{
    DWORD Size = sizeof(ULONG), Type = 0;
    ULONG Value = NDISINT_UNSET;

    if (RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)&Value, &Size) != ERROR_SUCCESS || Type != REG_DWORD)
        return NDISINT_UNSET;
    return Value;
}

START_TEST(NdisInterruptDpc)
{
    WCHAR InfPath[MAX_PATH];
    ULONG TargetCpu;
    BOOL Reboot = FALSE;
    PWSTR Filename;
    HKEY Key = NULL;
    DWORD Length, Start;

    if (skip(NdisIntDevicePresent(), "No %ls device to bind the test miniport to\n", NDISINT_HARDWARE_ID))
        return;
    Length = GetModuleFileNameW(NULL, InfPath, RTL_NUMBER_OF(InfPath));
    Filename = Length && Length < RTL_NUMBER_OF(InfPath) ? wcsrchr(InfPath, L'\\') : NULL;
    if (!Filename || Filename - InfPath + RTL_NUMBER_OF(L"\\kmtest_ndisint.inf") > RTL_NUMBER_OF(InfPath))
    {
        ok(FALSE, "Cannot build the INF path\n");
        return;
    }
    wcscpy(Filename + 1, L"kmtest_ndisint.inf");
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, NDISINT_PARAMETERS_KEY);

    ok(UpdateDriverForPlugAndPlayDevicesW(NULL, NDISINT_HARDWARE_ID, InfPath, INSTALLFLAG_FORCE | INSTALLFLAG_NONINTERACTIVE, &Reboot),
       "Installing the test miniport failed: %lu\n", GetLastError());

    Start = GetTickCount();
    do
    {
        if (!Key)
            RegOpenKeyExW(HKEY_LOCAL_MACHINE, NDISINT_PARAMETERS_KEY, 0, KEY_QUERY_VALUE, &Key);
        if (Key && NdisIntRead(Key, L"Done") == 1)
            break;
        Sleep(100);
    } while (GetTickCount() - Start < 20000);
    ok(Key && NdisIntRead(Key, L"Done") == 1, "The test miniport did not report its results\n");
    if (!Key)
        return;

    ok_eq_hex(NdisIntRead(Key, L"Registration"), STATUS_SUCCESS);
    ok_eq_hex(NdisIntRead(Key, L"MapRegisters"), STATUS_SUCCESS);
    ok_eq_hex(NdisIntRead(Key, L"RegisterInterrupt"), STATUS_SUCCESS);

    /* An ISR that returns QueueDefaultInterruptDpc FALSE with a processor
     * mask gets one DPC on each processor in the mask. */
    TargetCpu = NdisIntRead(Key, L"TargetCpu");
    ok_eq_ulong(NdisIntRead(Key, L"TargetIsr"), 1UL);
    ok_eq_ulong(NdisIntRead(Key, L"TargetDpc"), 1UL);
    ok_eq_ulong(NdisIntRead(Key, L"TargetDpcCpu"), TargetCpu);

    /* A DPC that sets MoreNblsPending is called again. */
    ok_eq_ulong(NdisIntRead(Key, L"PendingIsr"), 1UL);
    ok_eq_ulong(NdisIntRead(Key, L"PendingDpc"), 2UL);
    RegCloseKey(Key);
}
