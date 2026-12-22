/*
 *  ReactOS Win32 Applications
 *  Copyright (C) 2005 ReactOS Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS arp utility
 * FILE:        base/applications/network/arp/arp.c
 * PURPOSE:     view and manipulate the ARP cache
 * PROGRAMMERS: Ged Murphy (gedmurphy@gmail.com)
 * REVISIONS:
 *   GM 27/06/05 Created
 *
 */

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <tchar.h>
#define _INC_WINDOWS
#include <winsock2.h>
#include <iphlpapi.h>
#include <ip2string.h>

#include <arp_msg.h>

/*
 * Globals
 */
const char SEPARATOR = '-';
int _CRT_glob = 0; // stop * from listing dir files in arp -d *

/*
 * function declarations
 */
DWORD DoFormatMessage(DWORD ErrorCode);
DWORD PrintEntries(PMIB_IPNETROW pIpAddRow);
DWORD DisplayArpEntries(PTCHAR pszInetAddr, PTCHAR pszIfAddr);
DWORD Addhost(PTCHAR pszInetAddr, PTCHAR pszEthAddr, PTCHAR pszIfAddr);
DWORD Deletehost(PTCHAR pszInetAddr, PTCHAR pszIfAddr);
VOID Usage(VOID);

/*
 * convert error code into meaningful message
 */
DWORD DoFormatMessage(DWORD ErrorCode)
{
    LPTSTR lpMsgBuf;
    DWORD RetVal;

    if (ErrorCode != ERROR_SUCCESS)
    {
        RetVal = FormatMessage(FORMAT_MESSAGE_ALLOCATE_BUFFER |
                               FORMAT_MESSAGE_FROM_SYSTEM |
                               FORMAT_MESSAGE_IGNORE_INSERTS,
                               NULL,
                               ErrorCode,
                               MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), /* Default language */
                               (LPTSTR) &lpMsgBuf,
                               0,
                               NULL );

        if (RetVal != 0)
        {
            _tprintf(_T("%s"), lpMsgBuf);
            LocalFree(lpMsgBuf);
            /* return number of TCHAR's stored in output buffer
             * excluding '\0' - as FormatMessage does*/
            return RetVal;
        }
    }
    return 0;
}

VOID
PrintMessage(
    DWORD dwMessage)
{
    LPTSTR lpMsgBuf;
    DWORD RetVal;

    RetVal = FormatMessage(FORMAT_MESSAGE_ALLOCATE_BUFFER |
                           FORMAT_MESSAGE_FROM_HMODULE |
                           FORMAT_MESSAGE_IGNORE_INSERTS,
                           GetModuleHandleW(NULL),
                           dwMessage,
                           LANG_USER_DEFAULT,
                           (LPTSTR)&lpMsgBuf,
                           0,
                           NULL);
    if (RetVal != 0)
    {
        _tprintf(_T("%s"), lpMsgBuf);
        LocalFree(lpMsgBuf);
    }
}

VOID
PrintMessageV(
    DWORD dwMessage,
    ...)
{
    LPTSTR lpMsgBuf;
    va_list args;
    DWORD RetVal;

    va_start(args, dwMessage);

    RetVal = FormatMessage(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE,
                           GetModuleHandleW(NULL),
                           dwMessage,
                           LANG_USER_DEFAULT,
                           (LPTSTR)&lpMsgBuf,
                           0,
                           &args);
    va_end(args);

    if (RetVal != 0)
    {
        _tprintf(_T("%s"), lpMsgBuf);
        LocalFree(lpMsgBuf);
    }
}

/*
 *
 * Takes an ARP entry and prints the IP address,
 * the MAC address and the entry type to screen
 *
 */
DWORD PrintEntries(PMIB_IPNETROW pIpAddRow)
{
    IN_ADDR inaddr;
    TCHAR cMacAddr[20];

    /* print IP addresses */
    inaddr.S_un.S_addr = pIpAddRow->dwAddr;
    _tprintf(_T("  %-22s"), inet_ntoa(inaddr));

    /* print MAC address */
    _stprintf(cMacAddr, _T("%02x-%02x-%02x-%02x-%02x-%02x"),
        pIpAddRow->bPhysAddr[0],
        pIpAddRow->bPhysAddr[1],
        pIpAddRow->bPhysAddr[2],
        pIpAddRow->bPhysAddr[3],
        pIpAddRow->bPhysAddr[4],
        pIpAddRow->bPhysAddr[5]);
    _tprintf(_T("%-22s"), cMacAddr);

    /* print cache type */
    switch (pIpAddRow->dwType)
    {
        case MIB_IPNET_TYPE_DYNAMIC:
            PrintMessage(MSG_ARP_DYNAMIC);
            break;

        case MIB_IPNET_TYPE_STATIC:
            PrintMessage(MSG_ARP_STATIC);
            break;

        case MIB_IPNET_TYPE_INVALID:
            PrintMessage(MSG_ARP_INVALID);
            break;

        case MIB_IPNET_TYPE_OTHER:
            PrintMessage(MSG_ARP_OTHER);
            break;
    }
    _putts(_T(""));
    return NO_ERROR;
}

/*
 * Read the ARP cache. ERROR_NO_DATA comes back as NO_ERROR with an empty table.
 */
static DWORD GetArpTable(PMIB_IPNETTABLE *ppTable)
{
    PMIB_IPNETTABLE pTable = NULL;
    ULONG Size = 0;
    DWORD dwError;

    *ppTable = NULL;
    for (;;)
    {
        dwError = GetIpNetTable(pTable, &Size, TRUE);
        if (dwError != ERROR_INSUFFICIENT_BUFFER)
            break;
        if (pTable)
            HeapFree(GetProcessHeap(), 0, pTable);
        pTable = (PMIB_IPNETTABLE)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, max(Size, sizeof(MIB_IPNETTABLE)));
        if (pTable == NULL)
        {
            PrintMessage(MSG_ARP_NO_MEMORY);
            return ERROR_NOT_ENOUGH_MEMORY;
        }
    }

    if (dwError == ERROR_NO_DATA)
    {
        if (pTable == NULL)
            pTable = (PMIB_IPNETTABLE)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(MIB_IPNETTABLE));
        if (pTable == NULL)
        {
            PrintMessage(MSG_ARP_NO_MEMORY);
            return ERROR_NOT_ENOUGH_MEMORY;
        }
        pTable->dwNumEntries = 0;
        dwError = NO_ERROR;
    }

    if (dwError != NO_ERROR || pTable == NULL)
    {
        if (pTable)
            HeapFree(GetProcessHeap(), 0, pTable);
        if (dwError == NO_ERROR)
            dwError = ERROR_NO_DATA;
        DoFormatMessage(dwError);
        return dwError;
    }

    *ppTable = pTable;
    return NO_ERROR;
}

/*
 * Read the interface-to-IPv4-address table.
 */
static DWORD GetAddrTable(PMIB_IPADDRTABLE *ppTable)
{
    PMIB_IPADDRTABLE pTable = NULL;
    ULONG Size = 0;
    DWORD dwError;

    *ppTable = NULL;
    for (;;)
    {
        dwError = GetIpAddrTable(pTable, &Size, TRUE);
        if (dwError != ERROR_INSUFFICIENT_BUFFER)
            break;
        if (pTable)
            HeapFree(GetProcessHeap(), 0, pTable);
        pTable = (PMIB_IPADDRTABLE)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, max(Size, sizeof(MIB_IPADDRTABLE)));
        if (pTable == NULL)
        {
            PrintMessage(MSG_ARP_NO_MEMORY);
            return ERROR_NOT_ENOUGH_MEMORY;
        }
    }

    if (dwError != NO_ERROR || pTable == NULL)
    {
        if (pTable)
            HeapFree(GetProcessHeap(), 0, pTable);
        if (dwError == NO_ERROR)
            dwError = ERROR_NO_DATA;
        DoFormatMessage(dwError);
        return dwError;
    }

    *ppTable = pTable;
    return NO_ERROR;
}

/*
 * Parse a dotted IPv4 address argument; prints the bad-address message on failure.
 */
static BOOL ParseIpArgument(PCSTR pszAddr, PDWORD pdwAddr)
{
    IN_ADDR Addr;
    PCSTR Terminator;
    NTSTATUS Status;

    Status = RtlIpv4StringToAddressA(pszAddr, TRUE, &Terminator, &Addr);
    if (Status < 0 || *Terminator != '\0')
    {
        PrintMessageV(MSG_ARP_BAD_IP_ADDRESS, pszAddr);
        return FALSE;
    }
    *pdwAddr = Addr.S_un.S_addr;
    return TRUE;
}

/*
 * Map an interface address (the if_addr argument) to its interface index.
 */
static DWORD GetIfIndexFromAddr(PCSTR pszIfAddr, PDWORD pdwIndex)
{
    PMIB_IPADDRTABLE pAddrTable;
    DWORD dwIfAddr, k, dwError;

    if (!ParseIpArgument(pszIfAddr, &dwIfAddr))
        return ERROR_INVALID_PARAMETER;

    dwError = GetAddrTable(&pAddrTable);
    if (dwError != NO_ERROR)
        return dwError;

    dwError = ERROR_NOT_FOUND;
    for (k = 0; k < pAddrTable->dwNumEntries; k++)
    {
        if (pAddrTable->table[k].dwAddr == dwIfAddr)
        {
            *pdwIndex = pAddrTable->table[k].dwIndex;
            dwError = NO_ERROR;
            break;
        }
    }
    HeapFree(GetProcessHeap(), 0, pAddrTable);

    if (dwError != NO_ERROR)
        PrintMessageV(MSG_ARP_BAD_IP_ADDRESS, pszIfAddr);
    return dwError;
}

/*
 *
 * Takes optional parameters of an internet address and interface address.
 * Prints the ARP cache grouped by interface, as Windows does: one header per
 * interface (its first IPv4 address and index), then the entries on that
 * interface. An internet address limits the output to that entry, an
 * interface address to that interface.
 *
 */
DWORD DisplayArpEntries(PTCHAR pszInetAddr, PTCHAR pszIfAddr)
{
    PMIB_IPNETTABLE pIpNetTable = NULL;
    PMIB_IPADDRTABLE pIpAddrTable = NULL;
    DWORD i, k, j, dwInetAddr = 0, dwIfAddr = 0;
    DWORD dwError;
    BOOL bAnyPrinted = FALSE;
    CHAR szIfAddr[16];
    IN_ADDR inaddr;

    if (pszInetAddr && !ParseIpArgument(pszInetAddr, &dwInetAddr))
        return ERROR_INVALID_PARAMETER;
    if (pszIfAddr && !ParseIpArgument(pszIfAddr, &dwIfAddr))
        return ERROR_INVALID_PARAMETER;

    dwError = GetArpTable(&pIpNetTable);
    if (dwError != NO_ERROR)
        goto cleanup;

    dwError = GetAddrTable(&pIpAddrTable);
    if (dwError != NO_ERROR)
        goto cleanup;

    for (k = 0; k < pIpAddrTable->dwNumEntries; k++)
    {
        PMIB_IPADDRROW pIf = &pIpAddrTable->table[k];
        BOOL bHeader = FALSE;

        if (pszIfAddr)
        {
            if (pIf->dwAddr != dwIfAddr)
                continue;
        }
        else
        {
            for (j = 0; j < k; j++)
                if (pIpAddrTable->table[j].dwIndex == pIf->dwIndex)
                    break;
            if (j < k)
                continue;
        }

        for (i = 0; i < pIpNetTable->dwNumEntries; i++)
        {
            PMIB_IPNETROW pRow = &pIpNetTable->table[i];

            if (pRow->dwIndex != pIf->dwIndex)
                continue;
            if (pszInetAddr && pRow->dwAddr != dwInetAddr)
                continue;

            if (!bHeader)
            {
                inaddr.S_un.S_addr = pIf->dwAddr;
                lstrcpynA(szIfAddr, inet_ntoa(inaddr), sizeof(szIfAddr));
                PrintMessageV(MSG_ARP_INTERFACE, szIfAddr, pIf->dwIndex);
                bHeader = TRUE;
            }
            PrintEntries(pRow);
            bAnyPrinted = TRUE;
        }
    }

    if (!bAnyPrinted)
        PrintMessage(MSG_ARP_NO_ENTRIES);

cleanup:
    if (pIpNetTable != NULL)
        HeapFree(GetProcessHeap(), 0, pIpNetTable);
    if (pIpAddrTable != NULL)
        HeapFree(GetProcessHeap(), 0, pIpAddrTable);

    return dwError;
}

/*
 * Report an operation that failed after its arguments were accepted. As on
 * Windows the command still exits with 0, so the error is reported here and
 * NO_ERROR returned.
 */
static DWORD OperationFailed(DWORD dwMessage, DWORD ErrorCode)
{
    LPTSTR lpMsgBuf = NULL;

    if (FormatMessage(FORMAT_MESSAGE_ALLOCATE_BUFFER |
                      FORMAT_MESSAGE_FROM_SYSTEM |
                      FORMAT_MESSAGE_IGNORE_INSERTS,
                      NULL,
                      ErrorCode,
                      MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                      (LPTSTR)&lpMsgBuf,
                      0,
                      NULL) == 0)
    {
        lpMsgBuf = NULL;
    }
    PrintMessageV(dwMessage, lpMsgBuf ? lpMsgBuf : _T("\n"));
    if (lpMsgBuf)
        LocalFree(lpMsgBuf);
    return NO_ERROR;
}

/*
 * Parse a MAC address of six dash-separated groups of one or two hex
 * digits (xx-xx-xx-xx-xx-xx; Windows also takes 00-11-22-33-44-5).
 */
static BOOL ParseMacAddress(PCSTR pszEthAddr, BYTE Mac[6])
{
    PCSTR p = pszEthAddr;
    INT i, n;

    for (i = 0; i < 6; i++)
    {
        BYTE Value = 0;

        for (n = 0; n < 2 && isxdigit((UCHAR)*p); n++, p++)
            Value = (BYTE)((Value << 4) | (isdigit((UCHAR)*p) ? *p - '0' : (tolower((UCHAR)*p) - 'a' + 10)));
        if (n == 0)
            return FALSE;
        Mac[i] = Value;
        if (i < 5)
        {
            if (*p != SEPARATOR)
                return FALSE;
            p++;
        }
    }
    return *p == '\0';
}

/*
 *
 * Takes an internet address, a MAC address and an optional interface
 * address as arguments and checks their validity.
 * Adds the address to the ARP cache as a static entry, on the given
 * interface or, without one, on the interface that reaches the address.
 *
 */
DWORD Addhost(PTCHAR pszInetAddr, PTCHAR pszEthAddr, PTCHAR pszIfAddr)
{
    MIB_IPNETROW AddHost;
    DWORD dwIpAddr = 0;
    DWORD dwError;

    if (pszInetAddr == NULL)
    {
        Usage();
        return ERROR_INVALID_PARAMETER;
    }

    if (!ParseIpArgument(pszInetAddr, &dwIpAddr))
        return ERROR_INVALID_PARAMETER;

    ZeroMemory(&AddHost, sizeof(AddHost));

    if (!ParseMacAddress(pszEthAddr, AddHost.bPhysAddr))
    {
        PrintMessageV(MSG_ARP_BAD_ARGUMENT, pszEthAddr);
        return ERROR_INVALID_PARAMETER;
    }

    if (pszIfAddr)
    {
        dwError = GetIfIndexFromAddr(pszIfAddr, &AddHost.dwIndex);
        if (dwError != NO_ERROR)
            return dwError;
    }
    else
    {
        dwError = GetBestInterface(dwIpAddr, &AddHost.dwIndex);
        if (dwError != NO_ERROR)
            return OperationFailed(MSG_ARP_ADD_FAILED, dwError);
    }

    AddHost.dwPhysAddrLen = 6;
    AddHost.dwAddr = dwIpAddr;
    AddHost.dwType = MIB_IPNET_TYPE_STATIC;

    dwError = SetIpNetEntry(&AddHost);
    if (dwError != NO_ERROR)
        return OperationFailed(MSG_ARP_ADD_FAILED, dwError);

    return NO_ERROR;
}

/*
 *
 * Takes an internet address (or * for all) and an optional interface
 * address. Without an interface the entry is removed from, or the cache
 * flushed on, every interface, as Windows does.
 *
 */
DWORD Deletehost(PTCHAR pszInetAddr, PTCHAR pszIfAddr)
{
    PMIB_IPNETTABLE pIpNetTable = NULL;
    DWORD dwIpAddr = 0, dwIfIndex = 0;
    BOOL bFlushTable = FALSE, bFound = FALSE;
    DWORD dwError, i, j;

    if (pszInetAddr == NULL)
    {
        Usage();
        return ERROR_INVALID_PARAMETER;
    }

    if (strcmp(pszInetAddr, "*") == 0)
        bFlushTable = TRUE;
    else if (!ParseIpArgument(pszInetAddr, &dwIpAddr))
        return ERROR_INVALID_PARAMETER;

    if (pszIfAddr)
    {
        dwError = GetIfIndexFromAddr(pszIfAddr, &dwIfIndex);
        if (dwError != NO_ERROR)
            return dwError;
        if (bFlushTable)
        {
            dwError = FlushIpNetTable(dwIfIndex);
            if (dwError != NO_ERROR)
                return OperationFailed(MSG_ARP_DELETE_FAILED, dwError);
            return NO_ERROR;
        }
    }

    dwError = GetArpTable(&pIpNetTable);
    if (dwError != NO_ERROR)
        return dwError;

    for (i = 0; i < pIpNetTable->dwNumEntries; i++)
    {
        PMIB_IPNETROW pRow = &pIpNetTable->table[i];

        if (pszIfAddr && pRow->dwIndex != dwIfIndex)
            continue;

        if (bFlushTable)
        {
            for (j = 0; j < i; j++)
                if (pIpNetTable->table[j].dwIndex == pRow->dwIndex)
                    break;
            if (j < i)
                continue;
            dwError = FlushIpNetTable(pRow->dwIndex);
        }
        else
        {
            if (pRow->dwAddr != dwIpAddr)
                continue;
            dwError = DeleteIpNetEntry(pRow);
            bFound = TRUE;
        }

        if (dwError != NO_ERROR)
            break;
    }

    HeapFree(GetProcessHeap(), 0, pIpNetTable);

    if (dwError == NO_ERROR && !bFlushTable && !bFound)
    {
        PrintMessage(MSG_ARP_ENTRY_NOT_FOUND);
        return NO_ERROR;
    }
    if (dwError != NO_ERROR)
        return OperationFailed(MSG_ARP_DELETE_FAILED, dwError);
    return NO_ERROR;
}

/*
 *
 * print program usage to screen
 *
 */
VOID Usage(VOID)
{
    PrintMessage(MSG_ARP_SYNTAX);
}

/*
 *
 * Program entry.
 * Parse command line and call the required function
 *
 */
INT main(int argc, char* argv[])
{
    DWORD dwError = NO_ERROR;

    if ((argc < 2) || (argc > 5))
    {
       Usage();
       return EXIT_FAILURE;
    }

    if (argv[1][0] != '-')
    {
        Usage();
        return EXIT_SUCCESS;
    }

    switch (argv[1][1])
    {
        case 'a': /* fall through */
        case 'g':
            if (argc == 2)
                dwError = DisplayArpEntries(NULL, NULL);
            else if (argc == 3 && _stricmp(argv[2], "-N") == 0)
            {
                Usage();
                dwError = ERROR_INVALID_PARAMETER;
            }
            else if (argc == 3)
                dwError = DisplayArpEntries(argv[2], NULL);
            else if ((argc == 4) && ((_stricmp(argv[2], "-N")) == 0))
                dwError = DisplayArpEntries(NULL, argv[3]);
            else if ((argc == 5) && ((_stricmp(argv[3], "-N")) == 0))
                dwError = DisplayArpEntries(argv[2], argv[4]);
            else
            {
                Usage();
                dwError = ERROR_INVALID_PARAMETER;
            }
            break;

        case 'd':
            if (argc == 3)
                dwError = Deletehost(argv[2], NULL);
            else if (argc == 4)
                dwError = Deletehost(argv[2], argv[3]);
            else
            {
                Usage();
                dwError = ERROR_INVALID_PARAMETER;
            }
            break;

        case 's':
            if (argc == 4)
                dwError = Addhost(argv[2], argv[3], NULL);
            else if (argc == 5)
                dwError = Addhost(argv[2], argv[3], argv[4]);
            else
            {
                Usage();
                dwError = ERROR_INVALID_PARAMETER;
            }
            break;

        default:
            Usage();
            dwError = ERROR_INVALID_PARAMETER;
            break;
    }

    return (dwError == NO_ERROR) ? EXIT_SUCCESS : EXIT_FAILURE;
}
