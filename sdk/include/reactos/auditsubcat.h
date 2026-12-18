/*
 * PROJECT:     Orosi Security
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The advanced audit policy categories and subcategories, shared by LSA and advapi32
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

/*
 * Windows identifies audit categories as {6997984x-797A-11D9-BED3-505054503030}
 * (x = 8 for System through 0x50 for Account Logon, the POLICY_AUDIT_EVENT_TYPE order) and
 * subcategories as {0CCE92yy-69AE-11D9-BED3-505054503030}. The table is in subcategory GUID
 * order, which is also the order of the per-subcategory flags in LSA's PolAdtEv store.
 */

#define AUDIT_CATEGORY_GUID_DATA1(Index)    (0x69979848UL + (Index))
#define AUDIT_SUBCATEGORY_GUID_DATA1(Low)   (0x0CCE9200UL + (Low))

typedef struct _AUDIT_SUBCATEGORY_ENTRY
{
    UCHAR GuidLow;          /* the yy of {0CCE92yy-...} */
    UCHAR Category;         /* POLICY_AUDIT_EVENT_TYPE */
    PCWSTR Name;            /* as auditpol shows it */
} AUDIT_SUBCATEGORY_ENTRY;

static const PCWSTR AuditCategoryNames[] =
{
    L"System",
    L"Logon/Logoff",
    L"Object Access",
    L"Privilege Use",
    L"Detailed Tracking",
    L"Policy Change",
    L"Account Management",
    L"DS Access",
    L"Account Logon",
};

static const AUDIT_SUBCATEGORY_ENTRY AuditSubCategories[] =
{
    { 0x10, 0, L"Security State Change" },
    { 0x11, 0, L"Security System Extension" },
    { 0x12, 0, L"System Integrity" },
    { 0x13, 0, L"IPsec Driver" },
    { 0x14, 0, L"Other System Events" },
    { 0x15, 1, L"Logon" },
    { 0x16, 1, L"Logoff" },
    { 0x17, 1, L"Account Lockout" },
    { 0x18, 1, L"IPsec Main Mode" },
    { 0x19, 1, L"IPsec Quick Mode" },
    { 0x1A, 1, L"IPsec Extended Mode" },
    { 0x1B, 1, L"Special Logon" },
    { 0x1C, 1, L"Other Logon/Logoff Events" },
    { 0x1D, 2, L"File System" },
    { 0x1E, 2, L"Registry" },
    { 0x1F, 2, L"Kernel Object" },
    { 0x20, 2, L"SAM" },
    { 0x21, 2, L"Certification Services" },
    { 0x22, 2, L"Application Generated" },
    { 0x23, 2, L"Handle Manipulation" },
    { 0x24, 2, L"File Share" },
    { 0x25, 2, L"Filtering Platform Packet Drop" },
    { 0x26, 2, L"Filtering Platform Connection" },
    { 0x27, 2, L"Other Object Access Events" },
    { 0x28, 3, L"Sensitive Privilege Use" },
    { 0x29, 3, L"Non Sensitive Privilege Use" },
    { 0x2A, 3, L"Other Privilege Use Events" },
    { 0x2B, 4, L"Process Creation" },
    { 0x2C, 4, L"Process Termination" },
    { 0x2D, 4, L"DPAPI Activity" },
    { 0x2E, 4, L"RPC Events" },
    { 0x2F, 5, L"Audit Policy Change" },
    { 0x30, 5, L"Authentication Policy Change" },
    { 0x31, 5, L"Authorization Policy Change" },
    { 0x32, 5, L"MPSSVC Rule-Level Policy Change" },
    { 0x33, 5, L"Filtering Platform Policy Change" },
    { 0x34, 5, L"Other Policy Change Events" },
    { 0x35, 6, L"User Account Management" },
    { 0x36, 6, L"Computer Account Management" },
    { 0x37, 6, L"Security Group Management" },
    { 0x38, 6, L"Distribution Group Management" },
    { 0x39, 6, L"Application Group Management" },
    { 0x3A, 6, L"Other Account Management Events" },
    { 0x3B, 7, L"Directory Service Access" },
    { 0x3C, 7, L"Directory Service Changes" },
    { 0x3D, 7, L"Directory Service Replication" },
    { 0x3E, 7, L"Detailed Directory Service Replication" },
    { 0x3F, 8, L"Credential Validation" },
    { 0x40, 8, L"Kerberos Service Ticket Operations" },
    { 0x41, 8, L"Other Account Logon Events" },
    { 0x42, 8, L"Kerberos Authentication Service" },
    { 0x43, 1, L"Network Policy Server" },
    { 0x44, 2, L"Detailed File Share" },
    { 0x45, 2, L"Removable Storage" },
    { 0x46, 2, L"Central Policy Staging" },
    { 0x47, 1, L"User / Device Claims" },
    { 0x48, 4, L"Plug and Play Events" },
    { 0x49, 1, L"Group Membership" },
    { 0x4A, 4, L"Token Right Adjusted Events" },
};

#define AUDIT_SUBCATEGORY_COUNT (sizeof(AuditSubCategories) / sizeof(AuditSubCategories[0]))
#define AUDIT_CATEGORY_COUNT    (sizeof(AuditCategoryNames) / sizeof(AuditCategoryNames[0]))

static inline VOID
AuditMakeCategoryGuid(UCHAR Category, GUID *Guid)
{
    static const BYTE Tail[8] = { 0xBE, 0xD3, 0x50, 0x50, 0x54, 0x50, 0x30, 0x30 };
    ULONG i;

    Guid->Data1 = AUDIT_CATEGORY_GUID_DATA1(Category);
    Guid->Data2 = 0x797A;
    Guid->Data3 = 0x11D9;
    for (i = 0; i < 8; i++)
        Guid->Data4[i] = Tail[i];
}

static inline VOID
AuditMakeSubCategoryGuid(UCHAR GuidLow, GUID *Guid)
{
    static const BYTE Tail[8] = { 0xBE, 0xD3, 0x50, 0x50, 0x54, 0x50, 0x30, 0x30 };
    ULONG i;

    Guid->Data1 = AUDIT_SUBCATEGORY_GUID_DATA1(GuidLow);
    Guid->Data2 = 0x69AE;
    Guid->Data3 = 0x11D9;
    for (i = 0; i < 8; i++)
        Guid->Data4[i] = Tail[i];
}

/* Index into AuditSubCategories, or -1 */
static inline LONG
AuditFindSubCategory(const GUID *Guid)
{
    GUID Probe;
    ULONG i;

    for (i = 0; i < AUDIT_SUBCATEGORY_COUNT; i++)
    {
        AuditMakeSubCategoryGuid(AuditSubCategories[i].GuidLow, &Probe);
        if (!memcmp(&Probe, Guid, sizeof(GUID)))
            return (LONG)i;
    }
    return -1;
}

/* POLICY_AUDIT_EVENT_TYPE of a category GUID, or -1 */
static inline LONG
AuditFindCategory(const GUID *Guid)
{
    GUID Probe;
    ULONG i;

    for (i = 0; i < AUDIT_CATEGORY_COUNT; i++)
    {
        AuditMakeCategoryGuid((UCHAR)i, &Probe);
        if (!memcmp(&Probe, Guid, sizeof(GUID)))
            return (LONG)i;
    }
    return -1;
}
