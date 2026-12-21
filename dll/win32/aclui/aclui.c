/*
 * ReactOS Access Control List Editor
 * Copyright (C) 2004-2005 ReactOS Team
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */
/*
 * PROJECT:         ReactOS Access Control List Editor
 * FILE:            lib/aclui/aclui.c
 * PURPOSE:         Access Control List Editor
 * PROGRAMMER:      Thomas Weidenmueller <w3seek@reactos.com>
 *
 * UPDATE HISTORY:
 *      08/10/2004  Created
 */

#include "precomp.h"

#include <sddl.h>
#include <strsafe.h>

#define NDEBUG
#include <debug.h>

#include "resource.h"

HINSTANCE hDllInstance;

#define SIDN_LOOKUPSUCCEEDED    (0x101)

/* posted after an edit so every box shows the principal's new rights */
#define WM_ACLUI_REFRESHCHECKS  (WM_APP + 1)
#define WM_ACLUI_ORDERWARNING   (WM_APP + 2)
typedef struct _SIDLOOKUPNOTIFYINFO
{
    NMHDR nmh;
    PSID Sid;
    PSIDREQRESULT SidRequestResult;
} SIDLOOKUPNOTIFYINFO, *PSIDLOOKUPNOTIFYINFO;

static PSID
AceHeaderToSID(IN PACE_HEADER AceHeader)
{
    PSID Sid = NULL;
    switch (AceHeader->AceType)
    {
        case ACCESS_ALLOWED_ACE_TYPE:
            Sid = (PSID)&((PACCESS_ALLOWED_ACE)AceHeader)->SidStart;
            break;
#if 0
        case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
            Sid = (PSID)&((PACCESS_ALLOWED_CALLBACK_ACE)AceHeader)->SidStart;
            break;
        case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE:
            Sid = (PSID)&((PACCESS_ALLOWED_CALLBACK_OBJECT_ACE)AceHeader)->SidStart;
            break;
#endif
        case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
            Sid = (PSID)&((PACCESS_ALLOWED_OBJECT_ACE)AceHeader)->SidStart;
            break;
        case ACCESS_DENIED_ACE_TYPE:
            Sid = (PSID)&((PACCESS_DENIED_ACE)AceHeader)->SidStart;
            break;
#if 0
        case ACCESS_DENIED_CALLBACK_ACE_TYPE:
            Sid = (PSID)&((PACCESS_DENIED_CALLBACK_ACE)AceHeader)->SidStart;
            break;
        case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
            Sid = (PSID)&((PACCESS_DENIED_CALLBACK_OBJECT_ACE)AceHeader)->SidStart;
            break;
#endif
        case SYSTEM_AUDIT_OBJECT_ACE_TYPE:
            Sid = (PSID)&((PACCESS_DENIED_OBJECT_ACE)AceHeader)->SidStart;
            break;
    }

    return Sid;
}

static VOID
DestroySecurityPage(IN PSECURITY_PAGE sp)
{
    DestroySidCacheMgr(sp->SidCacheMgr);

    if (sp->OwnerSid != NULL)
        LocalFree((HLOCAL)sp->OwnerSid);

    if (sp->OwnerText != NULL)
        LocalFree((HLOCAL)sp->OwnerText);

    /* the page's own reference, taken in CreateSecurityPage */
    sp->psi->lpVtbl->Release(sp->psi);

    HeapFree(GetProcessHeap(),
             0,
             sp);

    CoUninitialize();
}

static VOID
FreePrincipalsList(IN PSECURITY_PAGE sp,
                   IN PPRINCIPAL_LISTITEM *PrincipalsListHead)
{
    PPRINCIPAL_LISTITEM CurItem, NextItem;
    PACE_ENTRY AceEntry, NextAceEntry;

    CurItem = *PrincipalsListHead;
    while (CurItem != NULL)
    {
        /* Free all ACEs */
        AceEntry = CurItem->ACEs;
        while (AceEntry != NULL)
        {
            NextAceEntry = AceEntry->Next;
            HeapFree(GetProcessHeap(),
                     0,
                     AceEntry);
            AceEntry = NextAceEntry;
        }

        /* free the SID string if present */
        if (CurItem->SidReqResult != NULL)
        {
            DereferenceSidReqResult(sp->SidCacheMgr,
                                    CurItem->SidReqResult);
        }

        if (CurItem->DisplayString != NULL)
        {
            LocalFree((HLOCAL)CurItem->DisplayString);
        }

        /* free the ACE list item */
        NextItem = CurItem->Next;
        HeapFree(GetProcessHeap(),
                 0,
                 CurItem);
        CurItem = NextItem;
    }

    *PrincipalsListHead = NULL;
}

static PACE_ENTRY
AddAceToPrincipal(IN PPRINCIPAL_LISTITEM Principal,
                  IN PACE_HEADER AceHeader)
{
    PACE_ENTRY AceEntry, *AceLink;

    AceEntry = HeapAlloc(GetProcessHeap(),
                         0,
                         sizeof(ACE_ENTRY) + AceHeader->AceSize);
    if (AceEntry != NULL)
    {
        AceEntry->Next = NULL;

        /* copy the ACE */
        CopyMemory(AceEntry + 1,
                   AceHeader,
                   AceHeader->AceSize);

        /* append it to the list */
        AceLink = &Principal->ACEs;
        while (*AceLink != NULL)
        {
            AceLink = &(*AceLink)->Next;
        }
        *AceLink = AceEntry;
    }

    return AceEntry;
}

static PPRINCIPAL_LISTITEM
FindSidInPrincipalsListAddAce(IN PPRINCIPAL_LISTITEM PrincipalsListHead,
                              IN PSID Sid,
                              IN PACE_HEADER AceHeader)
{
    PPRINCIPAL_LISTITEM CurItem;

    for (CurItem = PrincipalsListHead;
         CurItem != NULL;
         CurItem = CurItem->Next)
    {
        if (EqualSid((PSID)(CurItem + 1),
                     Sid))
        {
            if (AddAceToPrincipal(CurItem,
                                  AceHeader) != NULL)
            {
                return CurItem;
            }

            /* unable to add the ACE to the principal */
            break;
        }
    }

    return NULL;
}

static VOID
SidLookupCompletion(IN HANDLE SidCacheMgr,
                    IN PSID Sid,
                    IN PSIDREQRESULT SidRequestResult,
                    IN PVOID Context)
{
    PSECURITY_PAGE sp = (PSECURITY_PAGE)Context;

    /* NOTE: this routine may be executed in a different thread
             than the GUI! */

    if (SidRequestResult != NULL)
    {
        SIDLOOKUPNOTIFYINFO LookupInfo;

        LookupInfo.nmh.hwndFrom = sp->hWnd;
        LookupInfo.nmh.idFrom = 0;
        LookupInfo.nmh.code = SIDN_LOOKUPSUCCEEDED;
        LookupInfo.Sid = Sid;
        LookupInfo.SidRequestResult = SidRequestResult;

        /* notify the page that the sid lookup succeeded */
        SendMessage(sp->hWnd,
                    WM_NOTIFY,
                    (WPARAM)LookupInfo.nmh.idFrom,
                    (LPARAM)&LookupInfo.nmh);
    }
}

static PPRINCIPAL_LISTITEM
AddPrincipalToList(IN PSECURITY_PAGE sp,
                   IN PSID Sid,
                   IN PACE_HEADER AceHeader,
                   OUT BOOL *LookupDeferred  OPTIONAL)
{
    PPRINCIPAL_LISTITEM PrincipalListItem = NULL, *PrincipalLink;
    PACE_ENTRY AceEntry;
    BOOL Deferred = FALSE;

    if (!FindSidInPrincipalsListAddAce(sp->PrincipalsListHead,
                                       Sid,
                                       AceHeader))
    {
        DWORD SidLength;

        PrincipalLink = &sp->PrincipalsListHead;
        while (*PrincipalLink != NULL)
        {
            PrincipalLink = &(*PrincipalLink)->Next;
        }

        SidLength = GetLengthSid(Sid);

        /* allocate the principal */
        PrincipalListItem = HeapAlloc(GetProcessHeap(),
                                      0,
                                      sizeof(PRINCIPAL_LISTITEM) + SidLength);
        if (PrincipalListItem != NULL)
        {
            PrincipalListItem->DisplayString = NULL;
            PrincipalListItem->SidReqResult = NULL;

            CopySid(SidLength,
                    (PSID)(PrincipalListItem + 1),
                    Sid);

            /* allocate some memory for the ACE and copy it */
            AceEntry = HeapAlloc(GetProcessHeap(),
                                 0,
                                 sizeof(ACE_ENTRY) + AceHeader->AceSize);
            if (AceEntry != NULL)
            {
                AceEntry->Next = NULL;
                CopyMemory(AceEntry + 1,
                           AceHeader,
                           AceHeader->AceSize);

                /* add the ACE to the list */
                PrincipalListItem->ACEs = AceEntry;

                PrincipalListItem->Next = NULL;

                /* append item to the principals list */
                *PrincipalLink = PrincipalListItem;

                /* lookup the SID now */
                Deferred = !LookupSidCache(sp->SidCacheMgr,
                                           Sid,
                                           SidLookupCompletion,
                                           sp);
            }
            else
            {
                HeapFree(GetProcessHeap(),
                         0,
                         PrincipalListItem);
                PrincipalListItem = NULL;
            }
        }
    }

    if (PrincipalListItem != NULL && LookupDeferred != NULL)
    {
        *LookupDeferred = Deferred;
    }

    return PrincipalListItem;
}

static LPWSTR
GetDisplayStringFromSidRequestResult(IN PSIDREQRESULT SidReqResult)
{
    LPWSTR lpDisplayString = NULL;

    if (SidReqResult->SidNameUse == SidTypeUser ||
        SidReqResult->SidNameUse == SidTypeGroup)
    {
        LoadAndFormatString(hDllInstance,
                            IDS_USERDOMAINFORMAT,
                            &lpDisplayString,
                            SidReqResult->AccountName,
                            SidReqResult->DomainName,
                            SidReqResult->AccountName);
    }
    else
    {
        LoadAndFormatString(hDllInstance,
                            IDS_USERFORMAT,
                            &lpDisplayString,
                            SidReqResult->AccountName);
    }

    return lpDisplayString;
}

static LPWSTR
GetPrincipalDisplayString(IN PPRINCIPAL_LISTITEM PrincipalListItem)
{
    LPWSTR lpDisplayString = NULL;

    if (PrincipalListItem->SidReqResult != NULL)
    {
        lpDisplayString = GetDisplayStringFromSidRequestResult(PrincipalListItem->SidReqResult);
    }
    else
    {
        ConvertSidToStringSidW((PSID)(PrincipalListItem + 1),
                               &lpDisplayString);
    }

    return lpDisplayString;
}

static LPWSTR
GetPrincipalAccountNameString(IN PPRINCIPAL_LISTITEM PrincipalListItem)
{
    LPWSTR lpDisplayString = NULL;

    if (PrincipalListItem->SidReqResult != NULL)
    {
        LoadAndFormatString(hDllInstance,
                            IDS_USERFORMAT,
                            &lpDisplayString,
                            PrincipalListItem->SidReqResult->AccountName);
    }
    else
    {
        ConvertSidToStringSid((PSID)(PrincipalListItem + 1),
                              &lpDisplayString);
    }

    return lpDisplayString;
}

static VOID
CreatePrincipalListItem(OUT LVITEM *li,
                        IN PSECURITY_PAGE sp,
                        IN PPRINCIPAL_LISTITEM PrincipalListItem,
                        IN INT Index,
                        IN BOOL Selected)
{
    INT ImageIndex = 2;

    if (PrincipalListItem->SidReqResult != NULL)
    {
        switch (PrincipalListItem->SidReqResult->SidNameUse)
        {
            case SidTypeUser:
                ImageIndex = 0;
                break;
            case SidTypeWellKnownGroup:
            case SidTypeGroup:
                ImageIndex = 1;
                break;
            default:
                break;
        }
    }

    li->mask = LVIF_IMAGE | LVIF_PARAM | LVIF_STATE | LVIF_TEXT;
    li->iItem = Index;
    li->iSubItem = 0;
    li->state = (Selected ? LVIS_SELECTED : 0);
    li->stateMask = LVIS_SELECTED;
    li->pszText = PrincipalListItem->DisplayString;
    li->iImage = ImageIndex;
    li->lParam = (LPARAM)PrincipalListItem;
}

static INT
AddPrincipalListEntry(IN PSECURITY_PAGE sp,
                      IN PPRINCIPAL_LISTITEM PrincipalListItem,
                      IN INT Index,
                      IN BOOL Selected)
{
    LVITEM li;
    INT Ret;

    if (PrincipalListItem->DisplayString != NULL)
    {
        LocalFree((HLOCAL)PrincipalListItem->DisplayString);
    }
    PrincipalListItem->DisplayString = GetPrincipalDisplayString(PrincipalListItem);

    CreatePrincipalListItem(&li,
                            sp,
                            PrincipalListItem,
                            Index,
                            Selected);

    Ret = ListView_InsertItem(sp->hWndPrincipalsList,
                              &li);

    return Ret;
}

static int CALLBACK
PrincipalCompare(IN LPARAM lParam1,
                 IN LPARAM lParam2,
                 IN LPARAM lParamSort)
{
    PPRINCIPAL_LISTITEM Item1 = (PPRINCIPAL_LISTITEM)lParam1;
    PPRINCIPAL_LISTITEM Item2 = (PPRINCIPAL_LISTITEM)lParam2;

    if (Item1->DisplayString != NULL && Item2->DisplayString != NULL)
    {
        return wcscmp(Item1->DisplayString,
                      Item2->DisplayString);
    }

    return 0;
}

static VOID
UpdatePrincipalListItem(IN PSECURITY_PAGE sp,
                        IN INT PrincipalIndex,
                        IN PPRINCIPAL_LISTITEM PrincipalListItem,
                        IN PSIDREQRESULT SidReqResult)
{
    LVITEM li;

    /* replace the request result structure */
    if (PrincipalListItem->SidReqResult != NULL)
    {
        DereferenceSidReqResult(sp->SidCacheMgr,
                                PrincipalListItem->SidReqResult);
    }

    ReferenceSidReqResult(sp->SidCacheMgr,
                          SidReqResult);
    PrincipalListItem->SidReqResult = SidReqResult;

    /* update the display string */
    if (PrincipalListItem->DisplayString != NULL)
    {
        LocalFree((HLOCAL)PrincipalListItem->DisplayString);
    }
    PrincipalListItem->DisplayString = GetPrincipalDisplayString(PrincipalListItem);

    /* update the list item */
    CreatePrincipalListItem(&li,
                            sp,
                            PrincipalListItem,
                            PrincipalIndex,
                            FALSE);

    /* don't change the list item state */
    li.mask &= ~(LVIF_STATE | LVIF_PARAM);

    (void)ListView_SetItem(sp->hWndPrincipalsList,
                           &li);

    /* sort the principals list view again */
    (void)ListView_SortItems(sp->hWndPrincipalsList,
                             PrincipalCompare,
                             (LPARAM)sp);
}

/* The owner's name: kept for Advanced, shown on the page only where it has an Owner row */
static VOID
SetOwnerText(IN PSECURITY_PAGE sp,
             IN LPCWSTR Text  OPTIONAL)
{
    if (sp->OwnerText != NULL)
    {
        LocalFree((HLOCAL)sp->OwnerText);
        sp->OwnerText = NULL;
    }
    if (Text != NULL)
    {
        SIZE_T Size = (wcslen(Text) + 1) * sizeof(WCHAR);

        sp->OwnerText = (LPWSTR)LocalAlloc(LMEM_FIXED, Size);
        if (sp->OwnerText != NULL)
            CopyMemory(sp->OwnerText, Text, Size);
    }
}

static VOID
ReloadPrincipalsList(IN PSECURITY_PAGE sp)
{
    PSECURITY_DESCRIPTOR SecurityDescriptor;
    BOOL DaclPresent, DaclDefaulted, OwnerDefaulted;
    PACL Dacl = NULL;
    PSID OwnerSid = NULL;
    LPTSTR OwnerSidString;
    DWORD SidLen;
    HRESULT hRet;

    /* delete the cached ACL */
    FreePrincipalsList(sp,
                       &sp->PrincipalsListHead);
    sp->DaclKind = DACL_KIND_ACES;
    sp->NotCanonical = FALSE;
    /* the text an empty list shows may have changed */
    InvalidateRect(sp->hWndPrincipalsList, NULL, TRUE);

    /* query the ACL */
    hRet = sp->psi->lpVtbl->GetSecurity(sp->psi,
                                        DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION,
                                        &SecurityDescriptor,
                                        FALSE);
    if (hRet == E_ACCESSDENIED)
    {
        /* no READ_CONTROL: the page says so and Advanced still offers the owner change */
        sp->DaclKind = DACL_KIND_DENIED;
        SetOwnerText(sp, NULL);
        return;
    }
    if (SUCCEEDED(hRet) && SecurityDescriptor != NULL)
    {
        SECURITY_DESCRIPTOR_CONTROL Control = 0;
        DWORD Revision;

        /* remembered so Apply keeps the object's inheritance as it is */
        sp->DaclProtected = (GetSecurityDescriptorControl(SecurityDescriptor,
                                                          &Control,
                                                          &Revision) &&
                             (Control & SE_DACL_PROTECTED));

        if (GetSecurityDescriptorOwner(SecurityDescriptor,
                                       &OwnerSid,
                                       &OwnerDefaulted))
        {
            sp->OwnerDefaulted = OwnerDefaulted;
            if (sp->OwnerSid != NULL)
            {
                LocalFree((HLOCAL)sp->OwnerSid);
                sp->OwnerSid = NULL;
            }

            /* A descriptor may carry no owner (a share's permissions never do) */
            if (OwnerSid == NULL)
                goto ClearOwner;

            SidLen = GetLengthSid(OwnerSid);
            if (SidLen == 0)
                goto ClearOwner;

            sp->OwnerSid = (PSID)LocalAlloc(LMEM_FIXED,
                                            SidLen);
            if (sp->OwnerSid != NULL)
            {
                if (CopySid(SidLen,
                            sp->OwnerSid,
                            OwnerSid))
                {
                    /* Lookup the SID now */
                    if (!LookupSidCache(sp->SidCacheMgr,
                                        sp->OwnerSid,
                                        SidLookupCompletion,
                                        sp))
                    {
                        /* Lookup was deferred */
                        if (ConvertSidToStringSid(sp->OwnerSid,
                                                  &OwnerSidString))
                        {
                            SetOwnerText(sp,
                                         OwnerSidString);
                            LocalFree((HLOCAL)OwnerSidString);
                        }
                        else
                            goto ClearOwner;
                    }
                }
                else
                    goto ClearOwner;
            }
            else
                goto ClearOwner;
        }
        else
        {
ClearOwner:
            SetOwnerText(sp,
                         NULL);
        }

        if (GetSecurityDescriptorDacl(SecurityDescriptor,
                                      &DaclPresent,
                                      &Dacl,
                                      &DaclDefaulted))
        {
            if (!DaclPresent || Dacl == NULL)
                sp->DaclKind = DACL_KIND_NULL;
            else if (Dacl->AceCount == 0)
                sp->DaclKind = DACL_KIND_EMPTY;
            else if (AclLengthIsConsistent(Dacl) && !AclIsCanonical(Dacl, NULL))
                sp->NotCanonical = TRUE;
        }

        if (GetSecurityDescriptorDacl(SecurityDescriptor,
                                      &DaclPresent,
                                      &Dacl,
                                      &DaclDefaulted) &&
            DaclPresent && Dacl != NULL)
        {
            PSID Sid;
            PACE_HEADER AceHeader;
            ULONG AceIndex;

            for (AceIndex = 0;
                 AceIndex < Dacl->AceCount;
                 AceIndex++)
            {
                if (GetAce(Dacl,
                           AceIndex,
                           (LPVOID*)&AceHeader) &&
                    AceHeader != NULL)
                {
                    BOOL LookupDeferred;
                    PPRINCIPAL_LISTITEM PrincipalListItem;

                    Sid = AceHeaderToSID(AceHeader);

                    PrincipalListItem = AddPrincipalToList(sp,
                                                           Sid,
                                                           AceHeader,
                                                           &LookupDeferred);

                    if (PrincipalListItem != NULL && LookupDeferred)
                    {
                        AddPrincipalListEntry(sp,
                                              PrincipalListItem,
                                              -1,
                                              FALSE);
                    }
                }
            }

            /* names that came from the cache were added in ACE order */
            (void)ListView_SortItems(sp->hWndPrincipalsList,
                                     PrincipalCompare,
                                     (LPARAM)sp);
        }
        LocalFree((HLOCAL)SecurityDescriptor);
    }
}

/* Allow and Deny of each permission for the selected principal, from its ACEs
   that apply to the object itself: a permission is checked when every right
   it stands for is granted (or denied); rights that come only through
   inherited ACEs show greyed, as on Windows. */
static VOID
UpdateAceCheckBoxes(IN PSECURITY_PAGE sp,
                    IN PPRINCIPAL_LISTITEM Principal)
{
    ACCESS_MASK Allow = 0, Deny = 0, AllowOwn = 0, DenyOwn = 0, Covered = 0;
    PACE_ENTRY AceEntry;
    INT Count, Index;

    for (AceEntry = Principal->ACEs;
         AceEntry != NULL;
         AceEntry = AceEntry->Next)
    {
        PACE_HEADER AceHeader = (PACE_HEADER)(AceEntry + 1);
        ACCESS_MASK Mask;
        UCHAR AceFlags = AceHeader->AceFlags;

        if (AceFlags & INHERIT_ONLY_ACE)
            continue;

        /* allowed and denied ACEs, object ones included, keep the mask right after the header */
        Mask = ((PACCESS_ALLOWED_ACE)AceHeader)->Mask;
        sp->psi->lpVtbl->MapGeneric(sp->psi,
                                    NULL,
                                    &AceFlags,
                                    &Mask);

        switch (AceHeader->AceType)
        {
            case ACCESS_ALLOWED_ACE_TYPE:
            case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
                Allow |= Mask;
                if (!(AceHeader->AceFlags & INHERITED_ACE))
                    AllowOwn |= Mask;
                break;

            case ACCESS_DENIED_ACE_TYPE:
            case ACCESS_DENIED_OBJECT_ACE_TYPE:
                Deny |= Mask;
                if (!(AceHeader->AceFlags & INHERITED_ACE))
                    DenyOwn |= Mask;
                break;
        }
    }

    Count = (INT)SendMessage(sp->hAceCheckList,
                             CLM_GETITEMCOUNT,
                             0,
                             0);
    for (Index = 0; Index < Count; Index++)
    {
        ACCESS_MASK ItemMask;
        DWORD State = CIS_NONE;

        if (Index == sp->SpecialPermCheckIndex)
            continue;

        ItemMask = (ACCESS_MASK)SendMessage(sp->hAceCheckList,
                                            CLM_GETITEMACCESSMASK,
                                            (WPARAM)Index,
                                            0);
        if (ItemMask == 0)
            continue;
        Covered |= ItemMask;

        if ((Deny & ItemMask) == ItemMask)
            State |= CIS_DENY | (((DenyOwn & ItemMask) == ItemMask) ? 0 : CIS_DENYDISABLED);
        else if ((Allow & ItemMask) == ItemMask)
            State |= CIS_ALLOW | (((AllowOwn & ItemMask) == ItemMask) ? 0 : CIS_ALLOWDISABLED);

        SendMessage(sp->hAceCheckList,
                    CLM_SETITEMSTATE,
                    (WPARAM)Index,
                    State);
    }

    /* Special Permissions: rights none of the listed permissions stand for */
    if (sp->SpecialPermCheckIndex != -1)
    {
        DWORD State = CIS_DISABLED;

        if (Deny & ~Covered)
            State |= CIS_DENY;
        else if (Allow & ~Covered)
            State |= CIS_ALLOW;

        SendMessage(sp->hAceCheckList,
                    CLM_SETITEMSTATE,
                    (WPARAM)sp->SpecialPermCheckIndex,
                    State);
    }
}

/* "Permissions for <name>" keeps its bottom on the Allow/Deny row and takes a
   second line above it when the name is long, as Windows shows it, instead of
   cutting the name off at the first line */
static VOID
FitPermissionsForLabel(IN PSECURITY_PAGE sp)
{
    RECT rcLabel, rcAllow, rcText, rcButton, rcList;
    TEXTMETRICW tm;
    WCHAR szText[300];
    HFONT hFont, hOldFont;
    HWND hWndAllow;
    HDC hDC;
    INT cyLine, cyText, cxWidth;

    /* the page layout puts Allow/Deny where they belong: follow them */
    hWndAllow = GetDlgItem(sp->hWnd, IDC_LABEL_ALLOW);
    if (hWndAllow == NULL ||
        !GetWindowRect(sp->hPermissionsForLabel, &rcLabel) ||
        !GetWindowRect(hWndAllow, &rcAllow))
    {
        return;
    }
    MapWindowPoints(NULL, sp->hWnd, (LPPOINT)&rcLabel, 2);
    MapWindowPoints(NULL, sp->hWnd, (LPPOINT)&rcAllow, 2);

    GetWindowTextW(sp->hPermissionsForLabel, szText, ARRAYSIZE(szText));

    hDC = GetDC(sp->hPermissionsForLabel);
    if (hDC == NULL)
        return;
    hFont = (HFONT)SendMessageW(sp->hPermissionsForLabel, WM_GETFONT, 0, 0);
    hOldFont = (hFont != NULL) ? SelectObject(hDC, hFont) : NULL;
    GetTextMetricsW(hDC, &tm);
    cyLine = tm.tmHeight;

    cxWidth = rcAllow.left - 2 - rcLabel.left;
    SetRect(&rcText, 0, 0, cxWidth, 0);
    DrawTextW(hDC, szText, -1, &rcText, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    cyText = cyLine;
    if (rcText.bottom > cyLine)
    {
        /* two lines rise next to Add.../Remove: keep clear of the leftmost one */
        if (IsWindowVisible(sp->hBtnAdd) && GetWindowRect(sp->hBtnAdd, &rcButton))
        {
            MapWindowPoints(NULL, sp->hWnd, (LPPOINT)&rcButton, 2);
            if (rcButton.bottom > rcAllow.bottom - 2 * cyLine &&
                rcButton.left - 4 > rcLabel.left)
            {
                cxWidth = min(cxWidth, rcButton.left - 4 - rcLabel.left);
            }
        }

        /* the narrower width may need more lines: measure again, stay below the list */
        SetRect(&rcText, 0, 0, cxWidth, 0);
        DrawTextW(hDC, szText, -1, &rcText, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        cyText = max(2 * cyLine, ((rcText.bottom + cyLine - 1) / cyLine) * cyLine);
        if (GetWindowRect(sp->hWndPrincipalsList, &rcList))
        {
            MapWindowPoints(NULL, sp->hWnd, (LPPOINT)&rcList, 2);
            cyText = min(cyText, max(2 * cyLine,
                                     ((rcAllow.bottom - rcList.bottom - 2) / cyLine) * cyLine));
        }
    }

    if (hOldFont != NULL)
        SelectObject(hDC, hOldFont);
    ReleaseDC(sp->hPermissionsForLabel, hDC);

    SetWindowPos(sp->hPermissionsForLabel,
                 NULL,
                 rcLabel.left,
                 rcAllow.bottom - cyText,
                 cxWidth,
                 cyText,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    /* a narrower label keeps the old lines' pixels otherwise */
    InvalidateRect(sp->hPermissionsForLabel, NULL, TRUE);
}

/* during WM_INITDIALOG the page itself is not visible yet */
static BOOL
HasVisibleStyle(IN HWND hWnd)
{
    return (GetWindowLongPtrW(hWnd, GWL_STYLE) & WS_VISIBLE) != 0;
}

/* Without Read permission Windows replaces the names and permissions with an
   information line that sends the user to Advanced */
static VOID
UpdateReadDeniedView(IN PSECURITY_PAGE sp)
{
    HWND NamesLabel = GetWindow(sp->hWndPrincipalsList, GW_HWNDPREV);
    HWND Hide[] = { NamesLabel, sp->hWndPrincipalsList, sp->hBtnAdd, sp->hBtnRemove,
                    GetDlgItem(sp->hWnd, IDC_LABEL_EDIT), sp->hPermissionsForLabel,
                    GetDlgItem(sp->hWnd, IDC_LABEL_ALLOW), GetDlgItem(sp->hWnd, IDC_LABEL_DENY),
                    sp->hAceCheckList };
    BOOL Denied = (sp->DaclKind == DACL_KIND_DENIED);
    UINT i;

    if (Denied && sp->hDeniedText == NULL && NamesLabel != NULL)
    {
        HFONT Font = (HFONT)SendMessage(sp->hWnd, WM_GETFONT, 0, 0);
        WCHAR Text[256];
        RECT rcTop, rcBottom;
        INT cxIcon = GetSystemMetrics(SM_CXSMICON), cyIcon = GetSystemMetrics(SM_CYSMICON);

        if (!LoadStringW(hDllInstance, IDS_READ_DENIED_PAGE, Text, ARRAYSIZE(Text)))
            Text[0] = L'\0';
        GetWindowRect(NamesLabel, &rcTop);
        GetWindowRect(sp->hAceCheckList, &rcBottom);
        MapWindowPoints(HWND_DESKTOP, sp->hWnd, (LPPOINT)&rcTop, 2);
        MapWindowPoints(HWND_DESKTOP, sp->hWnd, (LPPOINT)&rcBottom, 2);

        sp->hDeniedIcon = CreateWindowExW(0, WC_STATICW, NULL, WS_CHILD | SS_ICON | SS_REALSIZEIMAGE,
                                          rcTop.left, rcTop.top, cxIcon, cyIcon,
                                          sp->hWnd, NULL, hDllInstance, NULL);
        if (sp->hDeniedIcon != NULL)
        {
            HICON Icon = (HICON)LoadImageW(NULL, (LPCWSTR)IDI_INFORMATION, IMAGE_ICON,
                                           cxIcon, cyIcon, LR_SHARED);
            SendMessage(sp->hDeniedIcon, STM_SETICON, (WPARAM)Icon, 0);
        }
        sp->hDeniedText = CreateWindowExW(0, WC_STATICW, Text, WS_CHILD | SS_LEFT | SS_NOPREFIX,
                                          rcTop.left + cxIcon + 6, rcTop.top,
                                          rcBottom.right - rcTop.left - cxIcon - 6,
                                          rcBottom.bottom - rcTop.top,
                                          sp->hWnd, NULL, hDllInstance, NULL);
        if (sp->hDeniedText != NULL && Font != NULL)
            SendMessage(sp->hDeniedText, WM_SETFONT, (WPARAM)Font, FALSE);
    }
    if (sp->hDeniedText == NULL || Denied == HasVisibleStyle(sp->hDeniedText))
        return;

    /* only what was showing comes back: read-only pages keep Add hidden */
    for (i = 0; i < ARRAYSIZE(Hide); i++)
    {
        if (Hide[i] == NULL)
            continue;
        if (Denied && HasVisibleStyle(Hide[i]))
        {
            sp->DeniedHidden |= 1u << i;
            ShowWindow(Hide[i], SW_HIDE);
        }
        else if (!Denied && (sp->DeniedHidden & (1u << i)))
        {
            ShowWindow(Hide[i], SW_SHOW);
        }
    }
    if (!Denied)
        sp->DeniedHidden = 0;
    ShowWindow(sp->hDeniedIcon, Denied ? SW_SHOW : SW_HIDE);
    ShowWindow(sp->hDeniedText, Denied ? SW_SHOW : SW_HIDE);
}

static VOID
UpdateControlStates(IN PSECURITY_PAGE sp)
{
    PPRINCIPAL_LISTITEM Selected = (PPRINCIPAL_LISTITEM)ListViewGetSelectedItemData(sp->hWndPrincipalsList);

    UpdateReadDeniedView(sp);

    /* on a page with Advanced this is the Edit... button, always there */
    EnableWindow(sp->hBtnRemove,
                 sp->DaclKind != DACL_KIND_DENIED && (sp->ReadOnly || Selected != NULL));
    EnableWindow(sp->hAceCheckList,
                 Selected != NULL && !sp->ReadOnly);

    if (Selected != NULL)
    {
        LPWSTR szLabel;
        LPWSTR szDisplayString;

        szDisplayString = GetPrincipalAccountNameString(Selected);
        if (LoadAndFormatString(hDllInstance,
                                IDS_PERMISSIONS_FOR,
                                &szLabel,
                                szDisplayString))
        {
            SetWindowText(sp->hPermissionsForLabel,
                          szLabel);
            FitPermissionsForLabel(sp);

            LocalFree((HLOCAL)szLabel);
        }

        LocalFree((HLOCAL)szDisplayString);

        UpdateAceCheckBoxes(sp,
                            Selected);
    }
    else
    {
        WCHAR szPermissions[255];

        if (LoadString(hDllInstance,
                       IDS_PERMISSIONS,
                       szPermissions,
                       sizeof(szPermissions) / sizeof(szPermissions[0])))
        {
            SetWindowText(sp->hPermissionsForLabel,
                          szPermissions);
            FitPermissionsForLabel(sp);
        }

        SendMessage(sp->hAceCheckList,
                    CLM_CLEARCHECKBOXES,
                    0,
                    0);
    }
}

static void
UpdatePrincipalInfo(IN PSECURITY_PAGE sp,
                    IN PSIDLOOKUPNOTIFYINFO LookupInfo)
{
    PPRINCIPAL_LISTITEM CurItem;
    LPWSTR DisplayName;

    if (sp->OwnerSid != NULL &&
        EqualSid(sp->OwnerSid,
                 LookupInfo->Sid))
    {
        if (LookupInfo->SidRequestResult != NULL)
            DisplayName = GetDisplayStringFromSidRequestResult(LookupInfo->SidRequestResult);
        else if (!ConvertSidToStringSidW(LookupInfo->Sid,
                                         &DisplayName))
        {
            DisplayName = NULL;
        }

        if (DisplayName != NULL)
        {
            SetOwnerText(sp,
                         DisplayName);

            LocalFree((HLOCAL)DisplayName);
        }
    }

    for (CurItem = sp->PrincipalsListHead;
         CurItem != NULL;
         CurItem = CurItem->Next)
    {
        if (EqualSid((PSID)(CurItem + 1),
                     LookupInfo->Sid))
        {
            INT PrincipalIndex;
            LVFINDINFO lvfi;

            /* find the principal in the list */
            lvfi.flags = LVFI_PARAM;
            lvfi.lParam = (LPARAM)CurItem;
            PrincipalIndex = ListView_FindItem(sp->hWndPrincipalsList,
                                               -1,
                                               &lvfi);

            if (PrincipalIndex != -1)
            {
                /* update the principal in the list view control */
                UpdatePrincipalListItem(sp,
                                        PrincipalIndex,
                                        CurItem,
                                        LookupInfo->SidRequestResult);

                if (ListViewGetSelectedItemData(sp->hWndPrincipalsList) == (LPARAM)CurItem)
                {
                    UpdateControlStates(sp);
                }
            }
            else
            {
                /* A cached SID completes inside LookupSidCache, before its
                   principal is in the list view (every reload after Apply):
                   keep the result so the entry shows the name, not the SID */
                if (CurItem->SidReqResult == NULL &&
                    LookupInfo->SidRequestResult != NULL)
                {
                    ReferenceSidReqResult(sp->SidCacheMgr,
                                          LookupInfo->SidRequestResult);
                    CurItem->SidReqResult = LookupInfo->SidRequestResult;
                }

                AddPrincipalListEntry(sp,
                                      CurItem,
                                      -1,
                                      FALSE);
            }
            break;
        }
    }
}

static UINT CALLBACK
SecurityPageCallback(IN HWND hwnd,
                     IN UINT uMsg,
                     IN LPPROPSHEETPAGE ppsp)
{
    PSECURITY_PAGE sp = (PSECURITY_PAGE)ppsp->lParam;

    switch (uMsg)
    {
        case PSPCB_CREATE:
        {
            return TRUE;
        }
        case PSPCB_RELEASE:
        {
            DestroySecurityPage(sp);
            return FALSE;
        }
    }

    return FALSE;
}

static VOID
SetAceCheckListColumns(IN HWND hAceCheckList,
                       IN UINT Button,
                       IN HWND hLabel)
{
    POINT pt;
    RECT rcLabel;

    GetWindowRect(hLabel,
                  &rcLabel);
    pt.y = 0;
    pt.x = (rcLabel.right - rcLabel.left) / 2;
    MapWindowPoints(hLabel,
                    hAceCheckList,
                    &pt,
                    1);

    SendMessage(hAceCheckList,
                CLM_SETCHECKBOXCOLUMN,
                Button,
                pt.x);
}

static VOID
LoadPermissionsList(IN PSECURITY_PAGE sp,
                    IN GUID *GuidObjectType,
                    IN DWORD dwFlags,
                    OUT SI_ACCESS *DefaultAccess)
{
    HRESULT hRet;
    PSI_ACCESS AccessList;
    ULONG nAccessList, DefaultAccessIndex;
    WCHAR szSpecialPermissions[255];
    BOOLEAN SpecialPermissionsPresent = FALSE;
    ACCESS_MASK SpecialPermissionsMask = 0;

    /* clear the permissions list */

    SendMessage(sp->hAceCheckList,
                CLM_CLEAR,
                0,
                0);

    /* query the access rights from the server */
    hRet = sp->psi->lpVtbl->GetAccessRights(sp->psi,
                                            GuidObjectType,
                                            dwFlags, /* FIXME */
                                            &AccessList,
                                            &nAccessList,
                                            &DefaultAccessIndex);
    if (SUCCEEDED(hRet) && nAccessList != 0)
    {
        LPCWSTR NameStr;
        PSI_ACCESS CurAccess, LastAccess;
        WCHAR NameBuffer[MAX_PATH];

        /* save the default access rights to be used when adding ACEs later */
        if (DefaultAccess != NULL)
        {
            *DefaultAccess = AccessList[DefaultAccessIndex];
        }

        LastAccess = AccessList + nAccessList;
        for (CurAccess = &AccessList[0];
             CurAccess != LastAccess;
             CurAccess++)
        {
            /* the widest general right is Full control: Deny of it locks the object */
            if ((CurAccess->dwFlags & SI_ACCESS_GENERAL) &&
                (CurAccess->mask & sp->FullAccess) == sp->FullAccess)
            {
                sp->FullAccess = CurAccess->mask;
            }

            if (CurAccess->dwFlags & dwFlags)
            {
                /* get the permission name, load it from a string table if necessary */
                if (IS_INTRESOURCE(CurAccess->pszName))
                {
                    if (!LoadString(sp->ObjectInfo.hInstance,
                                    (UINT)((ULONG_PTR)CurAccess->pszName),
                                    NameBuffer,
                                    sizeof(NameBuffer) / sizeof(NameBuffer[0])))
                    {
                        LoadString(hDllInstance,
                                   IDS_UNKNOWN,
                                   NameBuffer,
                                   sizeof(NameBuffer) / sizeof(NameBuffer[0]));
                    }
                    NameStr = NameBuffer;
                }
                else
                {
                    NameStr = CurAccess->pszName;
                }

                SendMessage(sp->hAceCheckList,
                            CLM_ADDITEM,
                            (WPARAM)CurAccess->mask,
                            (LPARAM)NameStr);
            }
            else if (CurAccess->dwFlags & SI_ACCESS_SPECIFIC)
            {
                SpecialPermissionsPresent = TRUE;
                SpecialPermissionsMask |= CurAccess->mask;
            }
        }
    }

    /* add the special permissions check item in case the specific access rights
       aren't displayed */
    if (SpecialPermissionsPresent &&
        LoadString(hDllInstance,
                   IDS_SPECIAL_PERMISSIONS,
                   szSpecialPermissions,
                   sizeof(szSpecialPermissions) / sizeof(szSpecialPermissions[0])))
    {
        /* add the special permissions check item */
        sp->SpecialPermCheckIndex = (INT)SendMessage(sp->hAceCheckList,
                                                     CLM_ADDITEM,
                                                     (WPARAM)SpecialPermissionsMask,
                                                     (LPARAM)szSpecialPermissions);
        if (sp->SpecialPermCheckIndex != -1)
        {
            SendMessage(sp->hAceCheckList,
                        CLM_SETITEMSTATE,
                        (WPARAM)sp->SpecialPermCheckIndex,
                        CIS_ALLOWDISABLED | CIS_DENYDISABLED | CIS_NONE);
        }
    }
}

static VOID
ResizeControls(IN PSECURITY_PAGE sp,
               IN INT Width,
               IN INT Height)
{
    HWND hWndAllow, hWndDeny, hWndOwnerEdit;
    RECT rcControl, rcControl2, rcControl3, rcWnd;
    INT cxWidth, cxEdge, btnSpacing;
    POINT pt, pt2;
    HDWP dwp;
    INT nControls = 8;
    LVCOLUMN lvc;

    hWndAllow = GetDlgItem(sp->hWnd,
                           IDC_LABEL_ALLOW);
    hWndDeny = GetDlgItem(sp->hWnd,
                          IDC_LABEL_DENY);

    GetWindowRect(sp->hWnd,
                  &rcWnd);

    cxEdge = GetSystemMetrics(SM_CXEDGE);

    /* use the left margin of the principal list view control for all control
       margins */
    pt.x = 0;
    pt.y = 0;
    MapWindowPoints(sp->hWndPrincipalsList,
                    sp->hWnd,
                    &pt,
                    1);
    cxWidth = Width - (2 * pt.x);

    if (sp->ObjectInfo.dwFlags & SI_ADVANCED)
    {
        nControls += 2;
    }

    if ((dwp = BeginDeferWindowPos(nControls)))
    {
        /* resize the owner edit field */
        hWndOwnerEdit = GetDlgItem(sp->hWnd,
                                   IDC_OWNER);
        GetWindowRect(hWndOwnerEdit,
                      &rcControl);
        pt2.x = 0;
        pt2.y = 0;
        MapWindowPoints(hWndOwnerEdit,
                        sp->hWnd,
                        &pt2,
                        1);
        if (!(dwp = DeferWindowPos(dwp,
                                   hWndOwnerEdit,
                                   NULL,
                                   0,
                                   0,
                                   Width - pt.x - pt2.x,
                                   rcControl.bottom - rcControl.top,
                                   SWP_NOMOVE | SWP_NOZORDER)))
        {
            goto EndDeferWnds;
        }

        /* resize the Principal list view */
        GetWindowRect(sp->hWndPrincipalsList,
                      &rcControl);
        if (!(dwp = DeferWindowPos(dwp,
                                   sp->hWndPrincipalsList,
                                   NULL,
                                   0,
                                   0,
                                   cxWidth,
                                   rcControl.bottom - rcControl.top,
                                   SWP_NOMOVE | SWP_NOZORDER)))
        {
            goto EndDeferWnds;
        }

        /* move the Add Principal button */
        GetWindowRect(sp->hBtnAdd,
                      &rcControl);
        GetWindowRect(sp->hBtnRemove,
                      &rcControl2);
        btnSpacing = rcControl2.left - rcControl.right;
        pt2.x = 0;
        pt2.y = 0;
        MapWindowPoints(sp->hBtnAdd,
                        sp->hWnd,
                        &pt2,
                        1);
        if (!(dwp = DeferWindowPos(dwp,
                                   sp->hBtnAdd,
                                   NULL,
                                   pt.x + cxWidth - (rcControl2.right - rcControl2.left) -
                                       (rcControl.right - rcControl.left) -
                                       btnSpacing - cxEdge,
                                   pt2.y,
                                   0,
                                   0,
                                   SWP_NOSIZE | SWP_NOZORDER)))
        {
            goto EndDeferWnds;
        }

        /* move the Delete Principal button */
        pt2.x = 0;
        pt2.y = 0;
        MapWindowPoints(sp->hBtnRemove,
                        sp->hWnd,
                        &pt2,
                        1);
        if (!(dwp = DeferWindowPos(dwp,
                                   sp->hBtnRemove,
                                   NULL,
                                   pt.x + cxWidth - (rcControl2.right - rcControl2.left) - cxEdge,
                                   pt2.y,
                                   0,
                                   0,
                                   SWP_NOSIZE | SWP_NOZORDER)))
        {
            goto EndDeferWnds;
        }

        /* move the Permissions For label */
        GetWindowRect(hWndAllow,
                      &rcControl);
        GetWindowRect(hWndDeny,
                      &rcControl2);
        GetWindowRect(sp->hPermissionsForLabel,
                      &rcControl3);
        pt2.x = 0;
        pt2.y = 0;
        MapWindowPoints(sp->hPermissionsForLabel,
                        sp->hWnd,
                        &pt2,
                        1);
        if (!(dwp = DeferWindowPos(dwp,
                                   sp->hPermissionsForLabel,
                                   NULL,
                                   0,
                                   0,
                                   cxWidth - (rcControl2.right - rcControl2.left) -
                                       (rcControl.right - rcControl.left) -
                                       (2 * btnSpacing) - cxEdge,
                                   rcControl3.bottom - rcControl3.top,
                                   SWP_NOMOVE | SWP_NOZORDER)))
        {
            goto EndDeferWnds;
        }

        /* move the Allow label */
        pt2.x = 0;
        pt2.y = 0;
        MapWindowPoints(hWndAllow,
                        sp->hWnd,
                        &pt2,
                        1);
        if (!(dwp = DeferWindowPos(dwp,
                                   hWndAllow,
                                   NULL,
                                   cxWidth - (rcControl2.right - rcControl2.left) -
                                       (rcControl.right - rcControl.left) -
                                       btnSpacing - cxEdge,
                                   pt2.y,
                                   0,
                                   0,
                                   SWP_NOSIZE | SWP_NOZORDER)))
        {
            goto EndDeferWnds;
        }

        /* move the Deny label */
        pt2.x = 0;
        pt2.y = 0;
        MapWindowPoints(hWndDeny,
                        sp->hWnd,
                        &pt2,
                        1);
        if (!(dwp = DeferWindowPos(dwp,
                                   hWndDeny,
                                   NULL,
                                   cxWidth - (rcControl2.right - rcControl2.left) - cxEdge,
                                   pt2.y,
                                   0,
                                   0,
                                   SWP_NOSIZE | SWP_NOZORDER)))
        {
            goto EndDeferWnds;
        }

        /* resize the Permissions check list box */
        GetWindowRect(sp->hAceCheckList,
                      &rcControl);
        GetWindowRect(sp->hBtnAdvanced,
                      &rcControl2);
        GetWindowRect(GetDlgItem(sp->hWnd,
                                 IDC_LABEL_ADVANCED),
                      &rcControl3);
        if (!(dwp = DeferWindowPos(dwp,
                                   sp->hAceCheckList,
                                   NULL,
                                   0,
                                   0,
                                   cxWidth,
                                   ((sp->ObjectInfo.dwFlags & SI_ADVANCED) ?
                                       Height - (rcControl.top - rcWnd.top) -
                                           (rcControl3.bottom - rcControl3.top) - pt.x - btnSpacing :
                                       Height - (rcControl.top - rcWnd.top) - pt.x),
                                   SWP_NOMOVE | SWP_NOZORDER)))
        {
            goto EndDeferWnds;
        }

        if (sp->ObjectInfo.dwFlags & SI_ADVANCED)
        {
            /* move and resize the Advanced label */
            if (!(dwp = DeferWindowPos(dwp,
                                       GetDlgItem(sp->hWnd,
                                                  IDC_LABEL_ADVANCED),
                                       NULL,
                                       pt.x,
                                       Height - (rcControl3.bottom - rcControl3.top) - pt.x,
                                       cxWidth - (rcControl2.right - rcControl2.left) - cxEdge,
                                       rcControl3.bottom - rcControl3.top,
                                       SWP_NOZORDER)))
            {
                goto EndDeferWnds;
            }

            /* move and resize the Advanced button */
            if (!(dwp = DeferWindowPos(dwp,
                                       sp->hBtnAdvanced,
                                       NULL,
                                       cxWidth - (rcControl2.right - rcControl2.left) + pt.x,
                                       Height - (rcControl2.bottom - rcControl2.top) - pt.x,
                                       0,
                                       0,
                                       SWP_NOSIZE | SWP_NOZORDER)))
            {
                goto EndDeferWnds;
            }
        }

        EndDeferWindowPos(dwp);
    }

EndDeferWnds:
    /* update the width of the principal list view column */
    GetClientRect(sp->hWndPrincipalsList,
                  &rcControl);
    lvc.mask = LVCF_WIDTH;
    lvc.cx = rcControl.right;
    (void)ListView_SetColumn(sp->hWndPrincipalsList,
                             0,
                             &lvc);

    /* calculate the columns of the allow/deny checkboxes */
    SetAceCheckListColumns(sp->hAceCheckList,
                           CLB_ALLOW,
                           hWndAllow);
    SetAceCheckListColumns(sp->hAceCheckList,
                           CLB_DENY,
                           hWndDeny);

    /* the label follows Allow/Deny and the buttons it rises next to */
    FitPermissionsForLabel(sp);
}

/* What a permission set on the basic page applies to: a container passes it
   on to its subfolders and files, as Windows does */
static UCHAR
DefaultAceFlags(IN PSECURITY_PAGE sp)
{
    return (sp->ObjectInfo.dwFlags & SI_CONTAINER) ?
           (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE) : 0;
}

static VOID
MarkPageChanged(IN PSECURITY_PAGE sp)
{
    sp->Dirty = TRUE;
    PropSheet_Changed(GetParent(sp->hWnd),
                      sp->hWnd);
}

static BOOL
IsAllowAce(IN PACE_HEADER AceHeader)
{
    return AceHeader->AceType == ACCESS_ALLOWED_ACE_TYPE;
}

static BOOL
IsDenyAce(IN PACE_HEADER AceHeader)
{
    return AceHeader->AceType == ACCESS_DENIED_ACE_TYPE;
}

/* Takes the rights in Mask away from the principal's own (not inherited)
   allow or deny entries that apply to the object; emptied entries go */
static VOID
RemoveExplicitRights(IN PSECURITY_PAGE sp,
                     IN PPRINCIPAL_LISTITEM Principal,
                     IN BOOL Deny,
                     IN ACCESS_MASK Mask)
{
    PACE_ENTRY *Link = &Principal->ACEs;

    while (*Link != NULL)
    {
        PACE_ENTRY AceEntry = *Link;
        PACE_HEADER AceHeader = (PACE_HEADER)(AceEntry + 1);

        if (!(AceHeader->AceFlags & (INHERITED_ACE | INHERIT_ONLY_ACE)) &&
            (Deny ? IsDenyAce(AceHeader) : IsAllowAce(AceHeader)))
        {
            PACCESS_ALLOWED_ACE Ace = (PACCESS_ALLOWED_ACE)AceHeader;
            UCHAR AceFlags = AceHeader->AceFlags;
            ACCESS_MASK AceMask = Ace->Mask;

            sp->psi->lpVtbl->MapGeneric(sp->psi,
                                        NULL,
                                        &AceFlags,
                                        &AceMask);
            Ace->Mask = AceMask & ~Mask;
            if (Ace->Mask == 0)
            {
                *Link = AceEntry->Next;
                HeapFree(GetProcessHeap(),
                         0,
                         AceEntry);
                continue;
            }
        }
        Link = &AceEntry->Next;
    }
}

/* Gives the principal the rights in Mask as its own allow or deny entry */
static BOOL
AddExplicitRights(IN PSECURITY_PAGE sp,
                  IN PPRINCIPAL_LISTITEM Principal,
                  IN BOOL Deny,
                  IN ACCESS_MASK Mask)
{
    PACE_ENTRY AceEntry;
    PACCESS_ALLOWED_ACE Ace;
    PSID Sid = (PSID)(Principal + 1);
    DWORD SidLen = GetLengthSid(Sid);
    WORD AceSize;
    UCHAR Flags = DefaultAceFlags(sp);

    /* widen an entry of the same kind if there is one */
    for (AceEntry = Principal->ACEs;
         AceEntry != NULL;
         AceEntry = AceEntry->Next)
    {
        PACE_HEADER AceHeader = (PACE_HEADER)(AceEntry + 1);

        if (AceHeader->AceFlags == Flags &&
            (Deny ? IsDenyAce(AceHeader) : IsAllowAce(AceHeader)))
        {
            ((PACCESS_ALLOWED_ACE)AceHeader)->Mask |= Mask;
            return TRUE;
        }
    }

    AceSize = (WORD)(FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + SidLen);
    Ace = HeapAlloc(GetProcessHeap(),
                    0,
                    AceSize);
    if (Ace == NULL)
        return FALSE;

    Ace->Header.AceType = Deny ? ACCESS_DENIED_ACE_TYPE : ACCESS_ALLOWED_ACE_TYPE;
    Ace->Header.AceFlags = Flags;
    Ace->Header.AceSize = AceSize;
    Ace->Mask = Mask;
    CopySid(SidLen,
            (PSID)&Ace->SidStart,
            Sid);

    AceEntry = AddAceToPrincipal(Principal,
                                 &Ace->Header);
    HeapFree(GetProcessHeap(),
             0,
             Ace);
    return AceEntry != NULL;
}

/* A box of the permissions list changed for the selected principal */
static VOID
ApplyCheckBoxChange(IN PSECURITY_PAGE sp,
                    IN PNMCHANGEITEMCHECKBOX Change)
{
    PPRINCIPAL_LISTITEM Selected = (PPRINCIPAL_LISTITEM)ListViewGetSelectedItemData(sp->hWndPrincipalsList);
    ACCESS_MASK Mask = Change->AccessMask;

    if (Selected == NULL || Mask == 0)
        return;

    if (Change->NewState & CIS_ALLOW)
    {
        RemoveExplicitRights(sp, Selected, TRUE, Mask);
        AddExplicitRights(sp, Selected, FALSE, Mask);
    }
    else if (Change->NewState & CIS_DENY)
    {
        RemoveExplicitRights(sp, Selected, FALSE, Mask);
        AddExplicitRights(sp, Selected, TRUE, Mask);
    }
    else
    {
        RemoveExplicitRights(sp, Selected, Change->CheckBox == CLB_DENY, Mask);
    }

    MarkPageChanged(sp);

    /* the other permissions follow (Full control takes the rest along) */
    PostMessage(sp->hWnd,
                WM_ACLUI_REFRESHCHECKS,
                0,
                0);
}

/* Remove: the principal's own entries go; inherited ones stay with the parent */
static VOID
RemoveSelectedPrincipal(IN PSECURITY_PAGE sp)
{
    PPRINCIPAL_LISTITEM Selected = (PPRINCIPAL_LISTITEM)ListViewGetSelectedItemData(sp->hWndPrincipalsList);
    PPRINCIPAL_LISTITEM *Link;
    PACE_ENTRY AceEntry, Next;
    LVFINDINFO lvfi;
    INT Index;

    if (Selected == NULL)
        return;

    for (AceEntry = Selected->ACEs; AceEntry != NULL; AceEntry = AceEntry->Next)
    {
        if (((PACE_HEADER)(AceEntry + 1))->AceFlags & INHERITED_ACE)
        {
            LPWSTR Name = GetPrincipalAccountNameString(Selected), Text;

            if (LoadAndFormatString(hDllInstance,
                                    IDS_CANT_REMOVE_INHERITED,
                                    &Text,
                                    Name ? Name : L""))
            {
                MessageBoxW(sp->hWnd,
                            Text,
                            NULL,
                            MB_ICONWARNING);
                LocalFree((HLOCAL)Text);
            }
            if (Name != NULL)
                LocalFree((HLOCAL)Name);
            return;
        }
    }

    lvfi.flags = LVFI_PARAM;
    lvfi.lParam = (LPARAM)Selected;
    Index = ListView_FindItem(sp->hWndPrincipalsList,
                              -1,
                              &lvfi);
    if (Index != -1)
    {
        (void)ListView_DeleteItem(sp->hWndPrincipalsList,
                                  Index);
    }

    for (Link = &sp->PrincipalsListHead; *Link != NULL; Link = &(*Link)->Next)
    {
        if (*Link == Selected)
        {
            *Link = Selected->Next;
            break;
        }
    }

    for (AceEntry = Selected->ACEs; AceEntry != NULL; AceEntry = Next)
    {
        Next = AceEntry->Next;
        HeapFree(GetProcessHeap(), 0, AceEntry);
    }
    if (Selected->SidReqResult != NULL)
        DereferenceSidReqResult(sp->SidCacheMgr, Selected->SidReqResult);
    if (Selected->DisplayString != NULL)
        LocalFree((HLOCAL)Selected->DisplayString);
    HeapFree(GetProcessHeap(), 0, Selected);

    ListViewSelectItem(sp->hWndPrincipalsList,
                       (Index > 0) ? Index - 1 : 0);
    UpdateControlStates(sp);
    MarkPageChanged(sp);
}

/* Collects the ACEs of one kind from every principal into Acl (or only counts their size) */
static DWORD
CollectAces(IN PSECURITY_PAGE sp,
            IN PACL Acl OPTIONAL,
            IN INT Pass)
{
    PPRINCIPAL_LISTITEM Principal;
    PACE_ENTRY AceEntry;
    DWORD Size = 0;

    for (Principal = sp->PrincipalsListHead; Principal != NULL; Principal = Principal->Next)
    {
        for (AceEntry = Principal->ACEs; AceEntry != NULL; AceEntry = AceEntry->Next)
        {
            PACE_HEADER AceHeader = (PACE_HEADER)(AceEntry + 1);
            BOOL Inherited = (AceHeader->AceFlags & INHERITED_ACE) != 0;
            BOOL Deny = (AceHeader->AceType == ACCESS_DENIED_ACE_TYPE ||
                         AceHeader->AceType == ACCESS_DENIED_OBJECT_ACE_TYPE);

            /* canonical order: own deny, own allow (and the rest), inherited */
            if ((Pass == 0 && !Inherited && Deny) ||
                (Pass == 1 && !Inherited && !Deny) ||
                (Pass == 2 && Inherited))
            {
                Size += AceHeader->AceSize;
                if (Acl != NULL)
                {
                    AddAce(Acl,
                           Acl->AclRevision,
                           MAXDWORD,
                           AceHeader,
                           AceHeader->AceSize);
                }
            }
        }
    }
    return Size;
}

/* TRUE when an explicit Deny entry for Everyone takes away full access */
static BOOL
DeniesEveryone(IN PSECURITY_PAGE sp)
{
    SID_IDENTIFIER_AUTHORITY World = SECURITY_WORLD_SID_AUTHORITY;
    PSID Everyone = NULL;
    PPRINCIPAL_LISTITEM Principal;
    PACE_ENTRY AceEntry;
    BOOL Denied = FALSE;

    if (sp->FullAccess == 0 ||
        !AllocateAndInitializeSid(&World, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &Everyone))
        return FALSE;

    for (Principal = sp->PrincipalsListHead; Principal != NULL && !Denied; Principal = Principal->Next)
    {
        for (AceEntry = Principal->ACEs; AceEntry != NULL && !Denied; AceEntry = AceEntry->Next)
        {
            PACE_HEADER AceHeader = (PACE_HEADER)(AceEntry + 1);

            Denied = AceHeader->AceType == ACCESS_DENIED_ACE_TYPE &&
                     !(AceHeader->AceFlags & (INHERITED_ACE | INHERIT_ONLY_ACE)) &&
                     (((PACCESS_DENIED_ACE)AceHeader)->Mask & sp->FullAccess) == sp->FullAccess &&
                     EqualSid(AceHeaderToSID(AceHeader), Everyone);
        }
    }
    FreeSid(Everyone);
    return Denied;
}

/* Windows asks before writing a DACL that locks everyone out */
static BOOL
ConfirmDenyEveryone(IN PSECURITY_PAGE sp)
{
    LPCWSTR Name = sp->ObjectInfo.pszObjectName ? sp->ObjectInfo.pszObjectName : L"";
    LPCWSTR Leaf = wcsrchr(Name, L'\\');
    LPWSTR Text = NULL, Title = NULL;
    INT Answer = IDYES;

    Leaf = (Leaf != NULL && Leaf[1] != L'\0') ? Leaf + 1 : Name;
    if (LoadAndFormatString(hDllInstance, IDS_DENY_EVERYONE, &Text, Leaf))
    {
        LoadAndFormatString(hDllInstance, IDS_ADV_SECURITY_TITLE, &Title);
        Answer = MessageBoxW(sp->hWnd, Text, Title, MB_YESNO | MB_ICONWARNING);
        LocalFree((HLOCAL)Text);
        if (Title != NULL)
            LocalFree((HLOCAL)Title);
    }
    return Answer == IDYES;
}

/* An ACL holds at most 64 KB; like Windows, say roughly how many entries must go */
BOOL
AclFitsOrReport(IN HWND hWnd,
                IN DWORD AclSize,
                IN DWORD AceCount)
{
    WCHAR Number[16];
    LPWSTR Text = NULL, Title = NULL;
    DWORD Average, Excess;

    if (AclSize <= MAXWORD)
        return TRUE;

    Average = AceCount ? (AclSize - sizeof(ACL)) / AceCount : 1;
    if (Average == 0)
        Average = 1;
    Excess = AclSize - MAXWORD;
    StringCchPrintfW(Number, ARRAYSIZE(Number), L"%lu", (Excess + Average - 1) / Average);
    if (LoadAndFormatString(hDllInstance, IDS_ACL_TOO_LARGE, &Text, Number))
    {
        LoadAndFormatString(hDllInstance, IDS_ADV_SECURITY_TITLE, &Title);
        MessageBoxW(hWnd, Text, Title, MB_OK | MB_ICONERROR);
        LocalFree((HLOCAL)Text);
        if (Title != NULL)
            LocalFree((HLOCAL)Title);
    }
    return FALSE;
}

static DWORD
CountAces(IN PSECURITY_PAGE sp)
{
    PPRINCIPAL_LISTITEM Principal;
    PACE_ENTRY AceEntry;
    DWORD Count = 0;

    for (Principal = sp->PrincipalsListHead; Principal != NULL; Principal = Principal->Next)
    {
        for (AceEntry = Principal->ACEs; AceEntry != NULL; AceEntry = AceEntry->Next)
            Count++;
    }
    return Count;
}

/* PSN_APPLY: the principals' entries become the object's DACL */
static BOOL
ApplySecurity(IN PSECURITY_PAGE sp)
{
    SECURITY_DESCRIPTOR Sd;
    PACL Acl;
    DWORD AclSize;
    HRESULT hRet = E_OUTOFMEMORY;
    INT Pass;

    if (!sp->Dirty)
        return TRUE;

    if (DeniesEveryone(sp) && !ConfirmDenyEveryone(sp))
        return FALSE;

    AclSize = sizeof(ACL);
    for (Pass = 0; Pass < 3; Pass++)
        AclSize += CollectAces(sp, NULL, Pass);
    if (!AclFitsOrReport(sp->hWnd, AclSize, CountAces(sp)))
        return FALSE;

    Acl = HeapAlloc(GetProcessHeap(),
                    HEAP_ZERO_MEMORY,
                    AclSize);
    if (Acl != NULL)
    {
        /* object ACEs need the DS revision */
        InitializeAcl(Acl,
                      AclSize,
                      ACL_REVISION_DS);
        for (Pass = 0; Pass < 3; Pass++)
            CollectAces(sp, Acl, Pass);

        InitializeSecurityDescriptor(&Sd,
                                     SECURITY_DESCRIPTOR_REVISION);
        SetSecurityDescriptorDacl(&Sd,
                                  TRUE,
                                  Acl,
                                  FALSE);
        SetSecurityDescriptorControl(&Sd,
                                     SE_DACL_PROTECTED | SE_DACL_AUTO_INHERIT_REQ,
                                     sp->DaclProtected ? SE_DACL_PROTECTED : SE_DACL_AUTO_INHERIT_REQ);

        hRet = sp->psi->lpVtbl->SetSecurity(sp->psi,
                                            DACL_SECURITY_INFORMATION,
                                            &Sd);
        HeapFree(GetProcessHeap(),
                 0,
                 Acl);
    }

    if (FAILED(hRet))
    {
        LPWSTR Reason = NULL, Text;

        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL,
                       (HRESULT_FACILITY(hRet) == FACILITY_WIN32) ? HRESULT_CODE(hRet) : (DWORD)hRet,
                       0,
                       (LPWSTR)&Reason,
                       0,
                       NULL);
        if (LoadAndFormatString(hDllInstance,
                                IDS_APPLY_FAILED,
                                &Text,
                                Reason ? Reason : L""))
        {
            MessageBoxW(sp->hWnd,
                        Text,
                        NULL,
                        MB_ICONERROR);
            LocalFree((HLOCAL)Text);
        }
        if (Reason != NULL)
            LocalFree((HLOCAL)Reason);
        return FALSE;
    }

    /* show what the object holds now */
    sp->Dirty = FALSE;
    (void)ListView_DeleteAllItems(sp->hWndPrincipalsList);
    ReloadPrincipalsList(sp);
    ListViewSelectItem(sp->hWndPrincipalsList, 0);
    UpdateControlStates(sp);
    return TRUE;
}

/* Windows keeps the owner on the Advanced page: the basic page starts with the names */
static VOID
HideOwnerRow(IN PSECURITY_PAGE sp)
{
    HWND OwnerEdit = GetDlgItem(sp->hWnd, IDC_OWNER);
    HWND OwnerLabel = GetWindow(OwnerEdit, GW_HWNDPREV);
    HWND NamesLabel = GetWindow(sp->hWndPrincipalsList, GW_HWNDPREV);
    HWND Child;
    RECT rcOwner, rcNames, rc;
    INT dy;

    if (OwnerEdit == NULL || OwnerLabel == NULL || NamesLabel == NULL)
        return;

    GetWindowRect(OwnerEdit, &rcOwner);
    GetWindowRect(NamesLabel, &rcNames);
    dy = rcNames.top - rcOwner.top;
    if (dy <= 0)
        return;

    ShowWindow(OwnerEdit, SW_HIDE);
    ShowWindow(OwnerLabel, SW_HIDE);

    for (Child = GetWindow(sp->hWnd, GW_CHILD); Child != NULL; Child = GetWindow(Child, GW_HWNDNEXT))
    {
        INT Id = GetDlgCtrlID(Child);

        if (Child == OwnerEdit || Child == OwnerLabel ||
            Id == IDC_ADVANCED || Id == IDC_LABEL_ADVANCED)
        {
            continue;
        }

        GetWindowRect(Child, &rc);
        MapWindowPoints(HWND_DESKTOP, sp->hWnd, (LPPOINT)&rc, 2);

        /* the permissions list keeps its bottom edge and grows */
        SetWindowPos(Child,
                     NULL,
                     rc.left,
                     rc.top - dy,
                     rc.right - rc.left,
                     (Child == sp->hAceCheckList) ? (rc.bottom - rc.top + dy) : (rc.bottom - rc.top),
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

/* Pages with Advanced (files, folders) and the Edit... sheet name the object on
   their first row, as Windows does; the others start with the names */
static VOID
ArrangeTopRow(IN PSECURITY_PAGE sp)
{
    HWND OwnerEdit = GetDlgItem(sp->hWnd, IDC_OWNER);
    HWND OwnerLabel = GetWindow(OwnerEdit, GW_HWNDPREV);
    WCHAR Label[64];

    if (!(sp->ReadOnly || sp->EditMode))
    {
        HideOwnerRow(sp);
        return;
    }

    if (OwnerLabel != NULL &&
        LoadStringW(hDllInstance, IDS_OBJECT_NAME, Label, ARRAYSIZE(Label)))
    {
        SetWindowTextW(OwnerLabel, Label);
    }
    SetWindowTextW(OwnerEdit,
                   sp->ObjectInfo.pszObjectName ? sp->ObjectInfo.pszObjectName : L"");
}

/* A page with Advanced shows the permissions; Edit... opens the sheet that changes them */
static VOID
MakePageReadOnly(IN PSECURITY_PAGE sp)
{
    HFONT Font = (HFONT)SendMessage(sp->hWnd, WM_GETFONT, 0, 0);
    RECT rcList, rcRemove;
    HWND Label, Edit;
    WCHAR Text[128], Button[32];

    GetWindowRect(sp->hWndPrincipalsList, &rcList);
    GetWindowRect(sp->hBtnRemove, &rcRemove);
    MapWindowPoints(HWND_DESKTOP, sp->hWnd, (LPPOINT)&rcList, 2);
    MapWindowPoints(HWND_DESKTOP, sp->hWnd, (LPPOINT)&rcRemove, 2);

    ShowWindow(sp->hBtnAdd, SW_HIDE);
    ShowWindow(sp->hBtnRemove, SW_HIDE);

    if (!LoadStringW(hDllInstance, IDS_CHANGE_PERMISSIONS, Text, ARRAYSIZE(Text)))
        Text[0] = L'\0';
    if (!LoadStringW(hDllInstance, IDS_EDIT_BUTTON, Button, ARRAYSIZE(Button)))
        StringCchCopyW(Button, ARRAYSIZE(Button), L"&Edit...");

    Label = CreateWindowExW(0, WC_STATICW, Text, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                            rcList.left, rcRemove.top + 2,
                            rcRemove.left - rcList.left - 8, rcRemove.bottom - rcRemove.top,
                            sp->hWnd, (HMENU)(INT_PTR)IDC_LABEL_EDIT, hDllInstance, NULL);
    Edit = CreateWindowExW(0, WC_BUTTONW, Button, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                           rcRemove.left, rcRemove.top,
                           rcRemove.right - rcRemove.left, rcRemove.bottom - rcRemove.top,
                           sp->hWnd, (HMENU)(INT_PTR)IDC_EDIT_PERMISSIONS, hDllInstance, NULL);
    if (Font != NULL)
    {
        SendMessage(Label, WM_SETFONT, (WPARAM)Font, FALSE);
        SendMessage(Edit, WM_SETFONT, (WPARAM)Font, FALSE);
    }

    /* the layout code places the Remove button: the Edit button takes its place */
    if (Edit != NULL)
        sp->hBtnRemove = Edit;
}

/* how a page is used: in a caller's sheet (CreateSecurityPage), in the Edit...
   sheet, or in the EditSecurity dialog */
typedef enum _PAGE_MODE { PageInSheet, PageInEditSheet, PageInDialog } PAGE_MODE;

static HPROPSHEETPAGE
CreateSecurityPageEx(IN LPSECURITYINFO psi,
                     IN PAGE_MODE Mode);

/* Edit...: the sheet with the changeable page; the page shows the result afterwards */
static VOID
EditPermissions(IN PSECURITY_PAGE sp)
{
    PROPSHEETHEADERW psh;
    HPROPSHEETPAGE hPage;
    LPCWSTR Name = sp->ObjectInfo.pszObjectName ? sp->ObjectInfo.pszObjectName : L"";
    LPCWSTR Leaf = wcsrchr(Name, L'\\');
    LPWSTR Caption = NULL;

    hPage = CreateSecurityPageEx(sp->psi, PageInEditSheet);
    if (hPage == NULL)
        return;

    Leaf = (Leaf != NULL && Leaf[1] != L'\0') ? Leaf + 1 : Name;
    LoadAndFormatString(hDllInstance, IDS_EDIT_TITLE, &Caption, Leaf);

    ZeroMemory(&psh, sizeof(psh));
    psh.dwSize = sizeof(psh);
    psh.dwFlags = PSH_NOCONTEXTHELP;
    psh.hwndParent = GetParent(sp->hWnd);
    psh.pszCaption = Caption ? Caption : Leaf;
    psh.nPages = 1;
    psh.phpage = &hPage;
    {
        ULONG_PTR Cookie;
        BOOL Activated = AcluiActivate(&Cookie);

        PropertySheetW(&psh);
        AcluiDeactivate(Activated, Cookie);
    }

    if (Caption != NULL)
        LocalFree((HLOCAL)Caption);

    (void)ListView_DeleteAllItems(sp->hWndPrincipalsList);
    ReloadPrincipalsList(sp);
    ListViewSelectItem(sp->hWndPrincipalsList, 0);
    UpdateControlStates(sp);
}

static PACE_HEADER
BuildDefaultPrincipalAce(IN PSECURITY_PAGE sp,
                         IN PSID pSid)
{
    PACCESS_ALLOWED_ACE Ace;
    DWORD SidLen;
    WORD AceSize;

    SidLen = GetLengthSid(pSid);
    AceSize = FIELD_OFFSET(ACCESS_ALLOWED_ACE,
                           SidStart) + (WORD)SidLen;
    Ace = HeapAlloc(GetProcessHeap(),
                    0,
                    AceSize);
    if (Ace != NULL)
    {
        Ace->Header.AceType = ACCESS_ALLOWED_ACE_TYPE;
        Ace->Header.AceFlags = DefaultAceFlags(sp);
        Ace->Header.AceSize = AceSize;
        Ace->Mask = sp->DefaultAccess.mask;

        if (CopySid(SidLen,
                    (PSID)&Ace->SidStart,
                    pSid))
        {
            return &Ace->Header;
        }

        HeapFree(GetProcessHeap(),
                 0,
                 Ace);
    }

    return NULL;
}

static BOOL
AddSelectedPrincipal(IN IDsObjectPicker *pDsObjectPicker,
                     IN HWND hwndParent  OPTIONAL,
                     IN PSID pSid,
                     IN PVOID Context  OPTIONAL)
{
    PACE_HEADER AceHeader;
    PSECURITY_PAGE sp = (PSECURITY_PAGE)Context;

    AceHeader = BuildDefaultPrincipalAce(sp,
                                         pSid);
    if (AceHeader != NULL)
    {
        PPRINCIPAL_LISTITEM PrincipalListItem;
        BOOL LookupDeferred;

        PrincipalListItem = AddPrincipalToList(sp,
                                               pSid,
                                               AceHeader,
                                               &LookupDeferred);

        if (PrincipalListItem != NULL && LookupDeferred)
        {
            AddPrincipalListEntry(sp,
                                  PrincipalListItem,
                                  -1,
                                  FALSE);
        }

        HeapFree(GetProcessHeap(),
                 0,
                 AceHeader);

        MarkPageChanged(sp);
        PostMessage(sp->hWnd,
                    WM_ACLUI_REFRESHCHECKS,
                    0,
                    0);
    }

    return TRUE;
}

static INT_PTR CALLBACK
SecurityPageProc(IN HWND hwndDlg,
                 IN UINT uMsg,
                 IN WPARAM wParam,
                 IN LPARAM lParam)
{
    PSECURITY_PAGE sp;
    INT_PTR Ret = FALSE;

    sp = (PSECURITY_PAGE)GetWindowLongPtr(hwndDlg, DWLP_USER);
    if (sp != NULL || uMsg == WM_INITDIALOG)
    {
        switch (uMsg)
        {
            case WM_NOTIFY:
            {
                NMHDR *pnmh = (NMHDR*)lParam;

                if (pnmh->hwndFrom == sp->hWndPrincipalsList)
                {
                    switch (pnmh->code)
                    {
                        case LVN_GETEMPTYMARKUP:
                        {
                            NMLVEMPTYMARKUP *Markup = (NMLVEMPTYMARKUP *)lParam;

                            /* Windows says why there are no names instead of leaving the list blank */
                            if (sp->DaclKind != DACL_KIND_ACES && sp->DaclKind != DACL_KIND_DENIED &&
                                LoadStringW(hDllInstance,
                                            (sp->DaclKind == DACL_KIND_NULL) ? IDS_DACL_NULL :
                                            IDS_DACL_EMPTY,
                                            Markup->szMarkup,
                                            _countof(Markup->szMarkup)))
                            {
                                Markup->dwFlags = 0;
                                SetWindowLongPtr(hwndDlg, DWLP_MSGRESULT, TRUE);
                                Ret = TRUE;
                            }
                            break;
                        }

                        case LVN_ITEMCHANGED:
                        {
                            LPNMLISTVIEW pnmv = (LPNMLISTVIEW)lParam;

                            if ((pnmv->uChanged & LVIF_STATE) &&
                                ((pnmv->uOldState & (LVIS_FOCUSED | LVIS_SELECTED)) ||
                                 (pnmv->uNewState & (LVIS_FOCUSED | LVIS_SELECTED))))
                            {
                                UpdateControlStates(sp);
                            }
                            break;
                        }
                    }
                }
                else if (pnmh->hwndFrom == sp->hAceCheckList)
                {
                    switch (pnmh->code)
                    {
                        case CLN_CHANGINGITEMCHECKBOX:
                        {
                            PNMCHANGEITEMCHECKBOX pcicb = (PNMCHANGEITEMCHECKBOX)lParam;

                            /* make sure only one of both checkboxes is only checked
                               at the same time */
                            /* a page with Advanced changes nothing itself: Edit... does */
                            if (sp->ReadOnly)
                            {
                                SetWindowLongPtr(hwndDlg, DWLP_MSGRESULT, -1);
                                Ret = TRUE;
                                break;
                            }

                            if (pcicb->Checked)
                            {
                                pcicb->NewState &= ~((pcicb->CheckBox != CLB_DENY) ? CIS_DENY : CIS_ALLOW);
                            }

                            /* the principal's entries follow the box */
                            ApplyCheckBoxChange(sp,
                                                pcicb);
                            break;
                        }
                    }
                }
                else if (pnmh->hwndFrom == sp->hWnd)
                {
                    switch(pnmh->code)
                    {
                        case SIDN_LOOKUPSUCCEEDED:
                        {
                            PSIDLOOKUPNOTIFYINFO LookupInfo = CONTAINING_RECORD(lParam,
                                                                                SIDLOOKUPNOTIFYINFO,
                                                                                nmh);

                            /* a SID lookup succeeded, update the information */
                            UpdatePrincipalInfo(sp,
                                                LookupInfo);
                            break;
                        }
                    }
                }
                else if (pnmh->code == PSN_SETACTIVE)
                {
                    /* once per sheet, after the page is on screen; the Edit... sheet does not repeat it */
                    if (sp->NotCanonical && !sp->OrderWarned && !sp->EditMode)
                    {
                        sp->OrderWarned = TRUE;
                        PostMessage(hwndDlg, WM_ACLUI_ORDERWARNING, 0, 0);
                    }
                }
                else if (pnmh->code == PSN_APPLY)
                {
                    SetWindowLongPtr(hwndDlg,
                                     DWLP_MSGRESULT,
                                     ApplySecurity(sp) ? PSNRET_NOERROR : PSNRET_INVALID_NOCHANGEPAGE);
                    Ret = TRUE;
                }
                break;
            }

            case WM_ACLUI_ORDERWARNING:
            {
                LPCWSTR Name = sp->ObjectInfo.pszObjectName ? sp->ObjectInfo.pszObjectName : L"";
                LPCWSTR Leaf = wcsrchr(Name, L'\\');
                LPWSTR Text = NULL, Title = NULL;

                Leaf = (Leaf != NULL && Leaf[1] != L'\0') ? Leaf + 1 : Name;
                if (LoadAndFormatString(hDllInstance, IDS_ACL_NOT_CANONICAL, &Text, Leaf))
                {
                    LoadAndFormatString(hDllInstance, IDS_ADV_SECURITY_TITLE, &Title);
                    MessageBoxW(hwndDlg, Text, Title, MB_OK | MB_ICONINFORMATION);
                    LocalFree((HLOCAL)Text);
                    if (Title != NULL)
                        LocalFree((HLOCAL)Title);
                }
                break;
            }

            case WM_ACLUI_REFRESHCHECKS:
            {
                UpdateControlStates(sp);
                break;
            }

            case WM_COMMAND:
            {
                switch (LOWORD(wParam))
                {
                    case IDC_ADD_PRINCIPAL:
                    {
                        HRESULT hRet;

                        hRet = InitializeObjectPicker(sp->ServerName,
                                                      &sp->ObjectInfo,
                                                      &sp->pDsObjectPicker);
                        if (SUCCEEDED(hRet))
                        {
                            hRet = InvokeObjectPickerDialog(sp->pDsObjectPicker,
                                                            hwndDlg,
                                                            AddSelectedPrincipal,
                                                            sp);
                            if (FAILED(hRet))
                            {
                                MessageBox(hwndDlg, L"InvokeObjectPickerDialog failed!\n", NULL, 0);
                            }

                            /* delete the instance */
                            FreeObjectPicker(sp->pDsObjectPicker);
                        }
                        else
                        {
                            MessageBox(hwndDlg, L"InitializeObjectPicker failed!\n", NULL, 0);
                        }
                        break;
                    }

                    case IDC_REMOVE_PRINCIPAL:
                    {
                        PPRINCIPAL_LISTITEM SelectedPrincipal;

                        SelectedPrincipal = (PPRINCIPAL_LISTITEM)ListViewGetSelectedItemData(sp->hWndPrincipalsList);
                        if (SelectedPrincipal != NULL)
                        {
                            RemoveSelectedPrincipal(sp);
                        }
                        break;
                    }

                    case IDC_ADVANCED:
                    {
                        /* changes not applied yet go first: Advanced shows what the object holds */
                        if (sp->Dirty && !sp->ReadOnly && !ApplySecurity(sp))
                            break;
                        if (ShowAdvancedSecurity(sp))
                        {
                            (void)ListView_DeleteAllItems(sp->hWndPrincipalsList);
                            ReloadPrincipalsList(sp);
                            ListViewSelectItem(sp->hWndPrincipalsList, 0);
                            UpdateControlStates(sp);
                        }
                        break;
                    }

                    case IDC_EDIT_PERMISSIONS:
                    {
                        EditPermissions(sp);
                        break;
                    }
                }
                break;
            }

            case WM_SIZE:
            {
                ResizeControls(sp,
                               (INT)LOWORD(lParam),
                               (INT)HIWORD(lParam));
                break;
            }

            case WM_INITDIALOG:
            {
                sp = (PSECURITY_PAGE)((LPPROPSHEETPAGE)lParam)->lParam;
                if(sp != NULL)
                {
                    LV_COLUMN lvc;
                    RECT rcLvClient;

                    sp->hWnd = hwndDlg;
                    sp->hWndPrincipalsList = GetDlgItem(hwndDlg, IDC_PRINCIPALS);
                    sp->hBtnAdd = GetDlgItem(hwndDlg, IDC_ADD_PRINCIPAL);
                    sp->hBtnRemove = GetDlgItem(hwndDlg, IDC_REMOVE_PRINCIPAL);
                    sp->hBtnAdvanced = GetDlgItem(hwndDlg, IDC_ADVANCED);
                    sp->hAceCheckList = GetDlgItem(hwndDlg, IDC_ACE_CHECKLIST);
                    sp->hPermissionsForLabel = GetDlgItem(hwndDlg, IDC_LABEL_PERMISSIONS_FOR);

                    sp->SpecialPermCheckIndex = -1;

                    /* save the pointer to the structure */
                    SetWindowLongPtr(hwndDlg, DWLP_USER, (DWORD_PTR)sp);

                    (void)ListView_SetExtendedListViewStyleEx(sp->hWndPrincipalsList,
                                                              LVS_EX_FULLROWSELECT,
                                                              LVS_EX_FULLROWSELECT);

                    sp->hiPrincipals = ImageList_Create(16,
                                                        16,
                                                        ILC_COLOR32 | ILC_MASK,
                                                        0,
                                                        3);
                    if (sp->hiPrincipals != NULL)
                    {
                        HBITMAP hbmImages;

                        /* the Forma resources name the user and group strip "usrgrp" */
                        hbmImages = LoadBitmap(hDllInstance,
                                               TEXT("usrgrp"));
                        if (hbmImages == NULL)
                        {
                            hbmImages = LoadBitmap(hDllInstance,
                                                   MAKEINTRESOURCE(IDB_USRGRPIMAGES));
                        }
                        if (hbmImages != NULL)
                        {
                            ImageList_AddMasked(sp->hiPrincipals,
                                                hbmImages,
                                                RGB(255,
                                                    0,
                                                    255));

                            DeleteObject(hbmImages);
                        }
                    }

                    /* setup the listview control */
                    if (sp->hiPrincipals != NULL)
                    {
                        (void)ListView_SetImageList(sp->hWndPrincipalsList,
                                                    sp->hiPrincipals,
                                                    LVSIL_SMALL);
                    }

                    GetClientRect(sp->hWndPrincipalsList,
                                  &rcLvClient);

                    /* add a column to the list view */
                    lvc.mask = LVCF_FMT | LVCF_WIDTH;
                    lvc.fmt = LVCFMT_LEFT;
                    lvc.cx = rcLvClient.right;
                    (void)ListView_InsertColumn(sp->hWndPrincipalsList,
                                                0,
                                                &lvc);

                    ReloadPrincipalsList(sp);

                    ListViewSelectItem(sp->hWndPrincipalsList,
                                       0);

                    /* calculate the columns of the allow/deny checkboxes */
                    SetAceCheckListColumns(sp->hAceCheckList,
                                           CLB_ALLOW,
                                           GetDlgItem(hwndDlg, IDC_LABEL_ALLOW));
                    SetAceCheckListColumns(sp->hAceCheckList,
                                           CLB_DENY,
                                           GetDlgItem(hwndDlg, IDC_LABEL_DENY));

                    LoadPermissionsList(sp,
                                        NULL,
                                        SI_ACCESS_GENERAL |
                                        ((sp->ObjectInfo.dwFlags & SI_CONTAINER) ? SI_ACCESS_CONTAINER : 0),
                                        &sp->DefaultAccess);

                    /* hide controls in case the flags aren't present */
                    if (sp->ObjectInfo.dwFlags & SI_ADVANCED)
                    {
                        /* editing the permissions is least the user can do when
                           the advanced button is showed */
                        sp->ObjectInfo.dwFlags |= SI_EDIT_PERMS;
                    }
                    else
                    {
                        ShowWindow(sp->hBtnAdvanced,
                                   SW_HIDE);
                        ShowWindow(GetDlgItem(hwndDlg, IDC_LABEL_ADVANCED),
                                   SW_HIDE);
                    }

                    if (sp->ReadOnly)
                        MakePageReadOnly(sp);
                    ArrangeTopRow(sp);

                    /* enable quicksearch for the permissions checklist control */
                    SendMessage(sp->hAceCheckList,
                                CLM_ENABLEQUICKSEARCH,
                                TRUE,
                                0);

                    UpdateControlStates(sp);
                }

                Ret = TRUE;
                break;
            }
        }
    }
    return Ret;
}


/*
 * CreateSecurityPage							EXPORTED
 *
 * @implemented
 */
HPROPSHEETPAGE
WINAPI
CreateSecurityPage(IN LPSECURITYINFO psi)
{
    return CreateSecurityPageEx(psi,
                                PageInSheet);
}

/* PageInSheet with Advanced (files, folders): read-only, Edit... changes it;
   PageInEditSheet: changeable, names the object, no Advanced;
   PageInDialog (EditSecurity) and pages without Advanced: changeable in place */
static HPROPSHEETPAGE
CreateSecurityPageEx(IN LPSECURITYINFO psi,
                     IN PAGE_MODE Mode)
{
    PROPSHEETPAGE psp = {0};
    PSECURITY_PAGE sPage;
    SI_OBJECT_INFO ObjectInfo = {0};
    HANDLE SidCacheMgr;
    LPCWSTR SystemName = NULL;
    HRESULT hRet;

    if (psi == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);

        DPRINT("No ISecurityInformation class passed!\n");
        return NULL;
    }

    /* get the object information from the server. Zero the structure before
       because some applications seem to return SUCCESS but only seem to set the
       fields they care about. */
    hRet = psi->lpVtbl->GetObjectInformation(psi,
                                             &ObjectInfo);

    if (FAILED(hRet))
    {
        SetLastError(hRet);

        DPRINT("CreateSecurityPage() failed! Failed to query the object information!\n");
        return NULL;
    }

    if ((ObjectInfo.dwFlags & SI_SERVER_IS_DC) &&
         ObjectInfo.pszServerName != NULL &&
         ObjectInfo.pszServerName[0] != L'\0')
    {
        SystemName = ObjectInfo.pszServerName;
    }

    SidCacheMgr = CreateSidCacheMgr(GetProcessHeap(),
                                    SystemName);
    if (SidCacheMgr == NULL)
    {
        DPRINT("Creating the SID cache failed!\n");
        return NULL;
    }

    hRet = CoInitialize(NULL);
    if (FAILED(hRet))
    {
        DestroySidCacheMgr(SidCacheMgr);
        DPRINT("CoInitialize failed!\n");
        return NULL;
    }

    sPage = HeapAlloc(GetProcessHeap(),
                      HEAP_ZERO_MEMORY,
                      sizeof(SECURITY_PAGE));
    if (sPage == NULL)
    {
        DestroySidCacheMgr(SidCacheMgr);
        CoUninitialize();

        SetLastError(ERROR_NOT_ENOUGH_MEMORY);

        DPRINT("Not enough memory to allocate a SECURITY_PAGE!\n");
        return NULL;
    }

    ZeroMemory(sPage,
               sizeof(*sPage));

    /* The page keeps the object alive until it is destroyed, as on Windows:
       callers release their own reference once the page exists */
    sPage->psi = psi;
    psi->lpVtbl->AddRef(psi);
    sPage->ObjectInfo = ObjectInfo;
    sPage->EditMode = (Mode == PageInEditSheet);
    if (Mode == PageInEditSheet)
    {
        /* the Edit... sheet has no Advanced button of its own */
        sPage->ObjectInfo.dwFlags &= ~SI_ADVANCED;
        sPage->ObjectInfo.dwFlags |= SI_EDIT_PERMS;
    }
    else if (Mode == PageInSheet)
    {
        sPage->ReadOnly = (ObjectInfo.dwFlags & SI_ADVANCED) != 0;
    }
    sPage->ServerName = SystemName;
    sPage->SidCacheMgr = SidCacheMgr;

    psp.dwSize = sizeof(PROPSHEETPAGE);
    psp.dwFlags = PSP_USECALLBACK;
    psp.hInstance = hDllInstance;
    psp.pszTemplate = MAKEINTRESOURCE(IDD_SECPAGE);
    psp.pfnDlgProc = SecurityPageProc;
    psp.lParam = (LPARAM)sPage;
    psp.pfnCallback = SecurityPageCallback;

    if (ObjectInfo.dwFlags & SI_PAGE_TITLE)
    {
        psp.pszTitle = ObjectInfo.pszPageTitle;

        if (psp.pszTitle != NULL)
        {
            psp.dwFlags |= PSP_USETITLE;
        }
    }
    else
    {
        psp.pszTitle = NULL;
    }

    /* NOTE: the SECURITY_PAGE structure will be freed by the property page
             callback! */

    return CreatePropertySheetPage(&psp);
}


/*
 * EditSecurity								EXPORTED
 *
 * @implemented
 */
BOOL
WINAPI
EditSecurity(IN HWND hwndOwner,
             IN LPSECURITYINFO psi)
{
    HRESULT hRet;
    SI_OBJECT_INFO ObjectInfo = {0};
    PROPSHEETHEADER psh;
    HPROPSHEETPAGE hPages[1];
    LPWSTR lpCaption = NULL;
    BOOL Ret;

    if (psi == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);

        DPRINT("No ISecurityInformation class passed!\n");
        return FALSE;
    }

    /* get the object information from the server. Zero the structure before
       because some applications seem to return SUCCESS but only seem to set the
       fields they care about. */
    hRet = psi->lpVtbl->GetObjectInformation(psi,
                                             &ObjectInfo);

    if (FAILED(hRet))
    {
        SetLastError(hRet);

        DPRINT("GetObjectInformation() failed!\n");
        return FALSE;
    }

    /* create the page */
    hPages[0] = CreateSecurityPageEx(psi, PageInDialog);
    if (hPages[0] == NULL)
    {
        DPRINT("CreateSecurityPage(), couldn't create property sheet!\n");
        return FALSE;
    }

    psh.dwSize = sizeof(PROPSHEETHEADER);
    psh.dwFlags = PSH_DEFAULT;
    psh.hwndParent = hwndOwner;
    psh.hInstance = hDllInstance;

    /* Set the page title to the object name, make sure the format string
       has "%1" NOT "%s" because it uses FormatMessage() to automatically
       allocate the right amount of memory. */
    if (LoadAndFormatString(hDllInstance,
                            IDS_PSP_TITLE,
                            &lpCaption,
                            ObjectInfo.pszObjectName))
    {
        psh.pszCaption = lpCaption;
    }
    else
    {
        psh.pszCaption = ObjectInfo.pszObjectName;
    }

    psh.nPages = sizeof(hPages) / sizeof(HPROPSHEETPAGE);
    psh.nStartPage = 0;
    psh.phpage = hPages;

    {
        ULONG_PTR Cookie;
        BOOL Activated = AcluiActivate(&Cookie);

        Ret = (PropertySheet(&psh) != -1);
        AcluiDeactivate(Activated, Cookie);
    }

    if (lpCaption != NULL)
    {
        LocalFree((HLOCAL)lpCaption);
    }

    return Ret;
}

static HANDLE hAcluiActCtx = INVALID_HANDLE_VALUE;

HANDLE
AcluiActCtx(VOID)
{
    if (hAcluiActCtx == INVALID_HANDLE_VALUE)
    {
        ACTCTXW ActCtx = { sizeof(ActCtx) };
        HANDLE hNew;

        ActCtx.dwFlags = ACTCTX_FLAG_HMODULE_VALID | ACTCTX_FLAG_RESOURCE_NAME_VALID;
        ActCtx.hModule = hDllInstance;
        ActCtx.lpResourceName = ISOLATIONAWARE_MANIFEST_RESOURCE_ID;
        hNew = CreateActCtxW(&ActCtx);
        /* another thread may have won the race: keep its context, drop ours */
        if (hNew != INVALID_HANDLE_VALUE &&
            InterlockedCompareExchangePointer(&hAcluiActCtx, hNew, INVALID_HANDLE_VALUE) != INVALID_HANDLE_VALUE)
        {
            ReleaseActCtx(hNew);
        }
    }
    return hAcluiActCtx;
}

BOOL
AcluiActivate(OUT ULONG_PTR *Cookie)
{
    HANDLE hActCtx = AcluiActCtx();

    *Cookie = 0;
    return hActCtx != INVALID_HANDLE_VALUE && ActivateActCtx(hActCtx, Cookie);
}

VOID
AcluiDeactivate(IN BOOL Activated,
                IN ULONG_PTR Cookie)
{
    if (Activated)
        DeactivateActCtx(0, Cookie);
}

BOOL
WINAPI
DllMain(IN HINSTANCE hinstDLL,
        IN DWORD dwReason,
        IN LPVOID lpvReserved)
{
    switch (dwReason)
    {
        case DLL_PROCESS_ATTACH:
            hDllInstance = hinstDLL;

            DisableThreadLibraryCalls(hinstDLL);

            if (!RegisterCheckListControl(hinstDLL))
            {
                DPRINT("Registering the CHECKLIST_ACLUI class failed!\n");
                return FALSE;
            }
            break;

        case DLL_PROCESS_DETACH:
            UnregisterCheckListControl(hinstDLL);
            /* At process exit the loader tears contexts down itself */
            if (lpvReserved == NULL && hAcluiActCtx != INVALID_HANDLE_VALUE)
                ReleaseActCtx(hAcluiActCtx);
            break;
    }

    return TRUE;
}

