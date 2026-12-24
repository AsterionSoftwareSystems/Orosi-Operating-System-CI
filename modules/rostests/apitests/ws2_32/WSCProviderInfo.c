/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test for WSCGetProviderInfo, WSCSetApplicationCategory and WSCGetApplicationCategory
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ws2_32.h"
#include <ws2spi.h>

typedef INT (WSPAPI *PFN_INFO)(LPGUID, INT, PBYTE, size_t *, DWORD, LPINT);
typedef INT (WSPAPI *PFN_GET)(LPCWSTR, DWORD, LPCWSTR, DWORD, DWORD *, LPINT);
typedef INT (WSPAPI *PFN_SET)(LPCWSTR, DWORD, LPCWSTR, DWORD, DWORD, DWORD *, LPINT);

static PFN_INFO pInfo, pInfo32;
static PFN_GET pGet;
static PFN_SET pSet;

static void
CheckInfo(int Line, PFN_INFO Function, LPGUID Provider, INT Type, size_t Length, INT ExpectedError, size_t ExpectedLength)
{
    DWORD Category = 0xcccccccc;
    INT Error = 0, Ret;

    Ret = Function(Provider, Type, (PBYTE)&Category, &Length, 0, &Error);
    ok_(__FILE__, Line)(Ret == SOCKET_ERROR, "returned %d\n", Ret);
    ok_(__FILE__, Line)(Error == ExpectedError, "error %d, expected %d\n", Error, ExpectedError);
    ok_(__FILE__, Line)(Length == ExpectedLength, "length %u, expected %u\n", (UINT)Length, (UINT)ExpectedLength);
    ok_(__FILE__, Line)(Category == 0xcccccccc, "the buffer was written: %lx\n", Category);
}

static void
CheckGet(int Line, PCWSTR Path, DWORD PathLength, PCWSTR Extra, INT ExpectedError, DWORD Expected)
{
    DWORD Category = 0xcccccccc;
    INT Error = 0x7777, Ret;

    Ret = pGet(Path, PathLength, Extra, Extra ? wcslen(Extra) : 0, &Category, &Error);
    ok_(__FILE__, Line)(Ret == (ExpectedError ? SOCKET_ERROR : 0), "returned %d\n", Ret);
    ok_(__FILE__, Line)(Error == (ExpectedError ? ExpectedError : 0x7777), "error %d, expected %d\n", Error, ExpectedError);
    ok_(__FILE__, Line)(Category == (ExpectedError ? 0xcccccccc : Expected), "category %lx, expected %lx\n", Category, Expected);
}

static void
CheckSet(int Line, PCWSTR Path, DWORD PathLength, PCWSTR Extra, DWORD Category, INT ExpectedError, DWORD ExpectedPrevious)
{
    DWORD Previous = 0xcccccccc;
    INT Error = 0x7777, Ret;

    Ret = pSet(Path, PathLength, Extra, Extra ? wcslen(Extra) : 0, Category, &Previous, &Error);
    ok_(__FILE__, Line)(Ret == (ExpectedError ? SOCKET_ERROR : 0), "returned %d\n", Ret);
    ok_(__FILE__, Line)(Error == (ExpectedError ? ExpectedError : 0x7777), "error %d, expected %d\n", Error, ExpectedError);
    ok_(__FILE__, Line)(Previous == (ExpectedError ? 0xcccccccc : ExpectedPrevious), "previous %lx, expected %lx\n", Previous, ExpectedPrevious);
}

#define check_info(...) CheckInfo(__LINE__, __VA_ARGS__)
#define check_get(...) CheckGet(__LINE__, __VA_ARGS__)
#define check_set(...) CheckSet(__LINE__, __VA_ARGS__)

static void
Test_ProviderInfo(void)
{
    static GUID Unknown = { 0x12345678, 1, 2, { 3 } };
    static WSAPROTOCOL_INFOW Protocols[100];
    DWORD Size = sizeof(Protocols);
    size_t Length;
    INT Count, Error = 0, i;

    Count = WSCEnumProtocols(NULL, Protocols, &Size, &Error);
    ok(Count > 0, "WSCEnumProtocols returned %d, error %d\n", Count, Error);
    if (Count <= 0)
        return;

    for (i = 0; i < Count; i++)
        check_info(pInfo, &Protocols[i].ProviderId, 0, sizeof(DWORD), WSAEINVALIDPROVIDER, sizeof(DWORD));
    check_info(pInfo, &Unknown, 0, sizeof(DWORD), WSANO_RECOVERY, sizeof(DWORD));
    check_info(pInfo, &Protocols[0].ProviderId, 0, 0, WSAEINVAL, sizeof(DWORD));
    check_info(pInfo, &Protocols[0].ProviderId, 0, 3, WSAEINVAL, sizeof(DWORD));
    check_info(pInfo, &Protocols[0].ProviderId, 0, 8, WSAEINVAL, sizeof(DWORD));
    check_info(pInfo, &Protocols[0].ProviderId, 1, 4, ERROR_CALL_NOT_IMPLEMENTED, 4);
    check_info(pInfo, &Protocols[0].ProviderId, 2, 4, WSANO_RECOVERY, 4);
    check_info(pInfo, NULL, 0, 4, WSAEFAULT, 4);

    /* The provider is checked first */
    check_info(pInfo, &Unknown, 0, 0, WSANO_RECOVERY, 0);
    check_info(pInfo, &Unknown, 1, 4, WSANO_RECOVERY, 4);
    if (pInfo32)
    {
        check_info(pInfo32, &Protocols[0].ProviderId, 0, sizeof(DWORD), WSAEINVALIDPROVIDER, sizeof(DWORD));
        check_info(pInfo32, &Unknown, 0, sizeof(DWORD), WSANO_RECOVERY, sizeof(DWORD));
    }

    ok_int(pInfo(&Protocols[0].ProviderId, 0, NULL, NULL, 0, &Error), SOCKET_ERROR);
    ok_int(Error, WSAEFAULT);
    Length = sizeof(DWORD);
    ok_int(pInfo(&Protocols[0].ProviderId, 0, NULL, &Length, 0, &Error), SOCKET_ERROR);
    ok_int(Error, WSAEINVAL);
    ok_int(pInfo(&Protocols[0].ProviderId, 0, NULL, &Length, 0, NULL), SOCKET_ERROR);
}

static void
Test_ApplicationCategory(void)
{
    static const WCHAR Path[] = L"C:\\Orosi apitest\\WSCProviderInfo.exe";
    static const WCHAR Upper[] = L"C:\\OROSI APITEST\\WSCPROVIDERINFO.EXE";
    const DWORD Length = ARRAYSIZE(Path) - 1;
    DWORD Category;
    INT Error = 0x7777;

    if (pSet(Path, Length, NULL, 0, 0, NULL, &Error) == SOCKET_ERROR)
    {
        skip("no right to change the categories, error %d\n", Error);
        return;
    }
    pSet(Path, Length, L"-x", 2, 0, NULL, &Error);

    check_get(Path, Length, NULL, WSASERVICE_NOT_FOUND, 0);
    check_set(Path, Length, NULL, 2, 0, 0);
    check_get(Path, Length, NULL, 0, 2);
    check_set(Path, Length, NULL, LSP_SYSTEM, 0, 2);
    check_get(Path, Length, NULL, 0, LSP_SYSTEM | 2);
    check_get(Path, Length + 1, NULL, 0, LSP_SYSTEM | 2);
    check_get(Upper, Length, NULL, 0, LSP_SYSTEM | 2);

    /* The path counts up to its end, and with its variables expanded */
    check_get(Path, Length - 1, NULL, 0, LSP_SYSTEM | 2);
    SetEnvironmentVariableW(L"WSCTEST", L"C:\\Orosi apitest");
    check_get(L"%WSCTEST%\\WSCProviderInfo.exe", 29, NULL, 0, LSP_SYSTEM | 2);

    /* The arguments belong to the identity of the application */
    check_get(Path, Length, L"-x", WSASERVICE_NOT_FOUND, 0);
    check_set(Path, Length, L"-x", 4, 0, 0);
    check_get(Path, Length, L"-x", 0, 4);
    check_get(Path, Length, L"-X", WSASERVICE_NOT_FOUND, 0);
    check_get(Path, Length, NULL, 0, LSP_SYSTEM | 2);
    ok_int(pGet(Path, Length, NULL, 2, &Category, &Error), SOCKET_ERROR);
    ok_int(Error, ERROR_INVALID_PARAMETER);

    check_get(NULL, 0, NULL, WSAEINVAL, 0);
    check_get(Path, 0, NULL, WSAEINVAL, 0);
    check_set(NULL, 0, NULL, 2, WSAEINVAL, 0);
    ok_int(pGet(Path, Length, NULL, 0, NULL, &Error), SOCKET_ERROR);
    ok_int(Error, WSAEINVAL);

    /* Category 0 removes the entry */
    check_set(Path, Length, NULL, 0, 0, LSP_SYSTEM | 2);
    check_get(Path, Length, NULL, WSASERVICE_NOT_FOUND, 0);
    check_get(Path, Length, L"-x", 0, 4);
    check_set(Path, Length, L"-x", 0, 0, 4);
    check_get(Path, Length, L"-x", WSASERVICE_NOT_FOUND, 0);
}

START_TEST(WSCProviderInfo)
{
    HMODULE Module = GetModuleHandleW(L"ws2_32.dll");

    pInfo = (PFN_INFO)GetProcAddress(Module, "WSCGetProviderInfo");
    pInfo32 = (PFN_INFO)GetProcAddress(Module, "WSCGetProviderInfo32");
    pGet = (PFN_GET)GetProcAddress(Module, "WSCGetApplicationCategory");
    pSet = (PFN_SET)GetProcAddress(Module, "WSCSetApplicationCategory");
    if (!pInfo || !pGet || !pSet)
    {
        skip("the functions are not exported\n");
        return;
    }

    Test_ProviderInfo();
    Test_ApplicationCategory();
}
