/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Tests for IpReleaseAddress and IpRenewAddress error handling
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <iphlpapi.h>

/* Only the error paths run here: a real lease is never released by this test. */
START_TEST(IpReleaseRenew)
{
    IP_ADAPTER_INDEX_MAP Map;
    PIP_ADAPTER_INFO Adapters, Adapter;
    ULONG Size = 0;
    DWORD Ret;

    Ret = IpReleaseAddress(NULL);
    ok_dec(Ret, ERROR_INVALID_PARAMETER);
    Ret = IpRenewAddress(NULL);
    ok_dec(Ret, ERROR_INVALID_PARAMETER);

    ZeroMemory(&Map, sizeof(Map));
    Map.Index = 0xFFFF;
    Ret = IpReleaseAddress(&Map);
    ok_dec(Ret, ERROR_INVALID_PARAMETER);
    Ret = IpRenewAddress(&Map);
    ok_dec(Ret, ERROR_INVALID_PARAMETER);

    Ret = GetAdaptersInfo(NULL, &Size);
    if (Ret != ERROR_BUFFER_OVERFLOW)
        return;
    Adapters = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Adapters || GetAdaptersInfo(Adapters, &Size) != NO_ERROR)
    {
        HeapFree(GetProcessHeap(), 0, Adapters);
        return;
    }
    for (Adapter = Adapters; Adapter; Adapter = Adapter->Next)
    {
        if (Adapter->DhcpEnabled)
            continue;
        ZeroMemory(&Map, sizeof(Map));
        Map.Index = Adapter->Index;
        Ret = IpReleaseAddress(&Map);
        ok_dec(Ret, ERROR_NOT_SUPPORTED);
        Ret = IpRenewAddress(&Map);
        ok_dec(Ret, ERROR_NOT_SUPPORTED);
    }
    HeapFree(GetProcessHeap(), 0, Adapters);
}
