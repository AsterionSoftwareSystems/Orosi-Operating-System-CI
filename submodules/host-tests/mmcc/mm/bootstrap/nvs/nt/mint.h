/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bootstrap allocator host definitions
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <assert.h>
typedef int32_t LONG;
typedef uint32_t ULONG, NTSTATUS;
typedef uint64_t ULONG64;
typedef unsigned char UCHAR, BOOLEAN, *PUCHAR;
typedef size_t SIZE_T;
typedef void *PVOID;
typedef void VOID;
typedef ULONG *PULONG;
typedef struct { int Pfn; } MI_SYSTEM;
typedef struct { ULONG64 AvailableLow; } MI_PROCESS_MANAGER;
typedef struct { int unused; } KEVENT;
typedef struct { int MemoryMaker; } THREAD;
typedef struct { long long QuadPart; } LARGE_INTEGER;
extern MI_SYSTEM MiSystem;
extern MI_PROCESS_MANAGER MiProcessManager;
#define TRUE 1
#define FALSE 0
#define NTAPI
#define _In_
#define _Inout_
#define ROUND_UP(v,a) (((v)+((a)-1))&~((a)-1))
#define NonPagedPool 0
#define MI_CORE_TAG 0
#define STATUS_SUCCESS 0
#define STATUS_NO_MEMORY 1
#define APC_LEVEL 1
#define MI_FRAME_INVALID UINT32_MAX
#define MiPageStandby 0
#define NotificationEvent 0
#define WrFreePage 0
#define KernelMode 0
#define NT_SUCCESS(s) ((s)==0)
#define ASSERT(x) assert(x)
static inline LONG InterlockedCompareExchange(volatile LONG *p,LONG n,LONG o) { return __sync_val_compare_and_swap(p,o,n); }
static inline PVOID ExAllocatePoolWithTag(int t,SIZE_T n,int tag) { (void)t;(void)tag;return malloc(n); }
static inline void ExFreePoolWithTag(PVOID p,int tag) { (void)tag;free(p); }
static inline void KeInitializeEvent(KEVENT *e,int t,int s) { (void)e;(void)t;(void)s; }
static inline void KePulseEvent(KEVENT *e,int p,int w) { (void)e;(void)p;(void)w; }
static inline int KeGetCurrentIrql(void) { return 0; }
static inline THREAD *PsGetCurrentThread(void) { static THREAD t; return &t; }
static inline ULONG MiSystemPtesRefillTables(MI_SYSTEM *s) { (void)s;return 0; }
static inline ULONG64 MiPfnAvailablePages(int *p) { (void)p;return 0; }
static inline ULONG64 MiPfnListCount(int *p,int x) { (void)p;(void)x;return 0; }
static inline ULONG MiPfnAllocatePage(int *p,int x) { (void)p;(void)x;return MI_FRAME_INVALID; }
static inline void MiPfnFreePage(int *p,ULONG x) { (void)p;(void)x; }
static inline ULONG MiBalanceMemory(MI_SYSTEM *s,MI_PROCESS_MANAGER *m) { (void)s;(void)m;return 0; }
static inline void MiWakeBalanceSetManager(void) {}
static inline void KeWaitForSingleObject(KEVENT *e,int r,int m,int a,LARGE_INTEGER *t) { (void)e;(void)r;(void)m;(void)a;(void)t; }
typedef const wchar_t *PCWSTR;
typedef void *HANDLE, *PSECURITY_DESCRIPTOR;
typedef KEVENT *PKEVENT;
typedef struct { int Revision; } ACL, *PACL;
typedef struct { int Header; } ACE;
typedef struct { int Revision; } SECURITY_DESCRIPTOR;
typedef struct { int Length; } UNICODE_STRING;
typedef struct { int Attributes; } OBJECT_ATTRIBUTES;
#define _Outptr_
#define PagedPool 1
#define PAGE_SHIFT 12
#define STATUS_INSUFFICIENT_RESOURCES 2
#define SECURITY_DESCRIPTOR_REVISION 1
#define ACL_REVISION 2
#define SYNCHRONIZE 1
#define READ_CONTROL 2
#define EVENT_QUERY_STATE 4
#define EVENT_ALL_ACCESS 8
#define OBJ_CASE_INSENSITIVE 1
#define OBJ_PERMANENT 2
#define OBJ_KERNEL_HANDLE 4
#define InitializeObjectAttributes(p,n,a,r,s) ((void)(p),(void)(n),(void)(a),(void)(r),(void)(s))
static void *SeWorldSid, *SeAliasAdminsSid, *SeLocalSystemSid, *ExEventObjectType;
static ULONG MmNumberOfPhysicalPages;
static ULONG64 MmAvailablePages;
void MiUpdateMemoryNotification(ULONG64 AvailablePages);
static inline ULONG RtlLengthSid(void *s) { (void)s;return 0; }
static inline NTSTATUS RtlCreateSecurityDescriptor(void *d,int r) { (void)d;(void)r;return STATUS_SUCCESS; }
static inline NTSTATUS RtlCreateAcl(PACL a,ULONG n,int r) { (void)a;(void)n;(void)r;return STATUS_SUCCESS; }
static inline NTSTATUS RtlAddAccessAllowedAce(PACL a,int r,ULONG m,void *s) { (void)a;(void)r;(void)m;(void)s;return STATUS_SUCCESS; }
static inline NTSTATUS RtlSetDaclSecurityDescriptor(void *d,BOOLEAN p,PACL a,BOOLEAN df) { (void)d;(void)p;(void)a;(void)df;return STATUS_SUCCESS; }
static inline void RtlInitUnicodeString(UNICODE_STRING *u,PCWSTR s) { (void)u;(void)s; }
static inline NTSTATUS ZwCreateEvent(HANDLE *h,ULONG m,OBJECT_ATTRIBUTES *o,int t,BOOLEAN s) { (void)h;(void)m;(void)o;(void)t;(void)s;return 1; }
static inline NTSTATUS ObReferenceObjectByHandle(HANDLE h,ULONG m,void *t,int mode,PVOID *o,void *i) { (void)h;(void)m;(void)t;(void)mode;(void)o;(void)i;return 1; }
static inline NTSTATUS ZwClose(HANDLE h) { (void)h;return STATUS_SUCCESS; }
static inline LONG InterlockedExchange(volatile LONG *p,LONG v) { return __sync_lock_test_and_set(p,v); }
static inline void KeClearEvent(PKEVENT e) { (void)e; }
static inline LONG KeSetEvent(PKEVENT e,int b,BOOLEAN w) { (void)e;(void)b;(void)w;return 0; }
