/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     A DLL with one thread-local value
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <windows.h>

#if defined(_MSC_VER)
#define _CRTALLOC(x) __declspec(allocate(x))
#pragma section(".rdata$T",long,read)
#pragma section(".tls",long,read,write)
#pragma section(".tls$M",long,read,write)
#pragma section(".tls$ZZZ",long,read,write)
#else
#define _CRTALLOC(x) __attribute__((section(x)))
#endif

_CRTALLOC(".tls") ULONG _tls_start = 0;
_CRTALLOC(".tls$M") ULONG TlsValue = 0x1234;
_CRTALLOC(".tls$ZZZ") ULONG _tls_end = 0;

ULONG _tls_index = 0;

_CRTALLOC(".rdata$T") const IMAGE_TLS_DIRECTORY _tls_used = {
  (ULONG_PTR) &_tls_start, (ULONG_PTR) &_tls_end,
  (ULONG_PTR) &_tls_index, 0,
  (ULONG) 0, (ULONG) 0
};

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
    return TRUE;
}

ULONG WINAPI ExchangeTlsValue(PVOID *TlsVector, ULONG Value)
{
    PULONG Slot = (PULONG)((PUCHAR)TlsVector[_tls_index] + ((ULONG_PTR)&TlsValue - (ULONG_PTR)&_tls_start));
    ULONG OldValue = *Slot;

    *Slot = Value;
    return OldValue;
}
