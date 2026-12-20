#ifndef _ACLUI_PCH_
#define _ACLUI_PCH_

#define _ACLUI_

#include <stdarg.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <ole2.h>
#include <objsel.h>
#include <aclui.h>
#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>
#include <reactos/aclcanonical.h>

#define EnableRedrawWindow(hwnd) \
    SendMessage((hwnd), WM_SETREDRAW, TRUE, 0)

#define DisableRedrawWindow(hwnd) \
    SendMessage((hwnd), WM_SETREDRAW, FALSE, 0)

extern HINSTANCE hDllInstance;

typedef struct _ACE_ENTRY
{
    struct _ACE_ENTRY *Next;
} ACE_ENTRY, *PACE_ENTRY;

typedef struct _PRINCIPAL_LISTITEM
{
    struct _PRINCIPAL_LISTITEM *Next;
    struct _SIDREQRESULT *SidReqResult;
    PACE_ENTRY ACEs;
    LPWSTR DisplayString;
} PRINCIPAL_LISTITEM, *PPRINCIPAL_LISTITEM;

typedef struct _SECURITY_PAGE
{
    HWND hWnd;
    HWND hBtnAdd;
    HWND hBtnRemove;
    HWND hBtnAdvanced;
    HWND hAceCheckList;
    HWND hPermissionsForLabel;
    /* shown instead of the names and permissions without Read permission */
    HWND hDeniedIcon;
    HWND hDeniedText;
    UINT DeniedHidden;

    /* Main Principals List */
    HWND hWndPrincipalsList;
    PPRINCIPAL_LISTITEM PrincipalsListHead;

    PSID OwnerSid;
    BOOL OwnerDefaulted;

    INT ControlsMargin;

    INT SpecialPermCheckIndex;

    HIMAGELIST hiPrincipals;

    LPSECURITYINFO psi;
    SI_OBJECT_INFO ObjectInfo;
    IDsObjectPicker *pDsObjectPicker;

    SI_ACCESS DefaultAccess;

    HANDLE SidCacheMgr;
    LONG SidLookupsPending;
    UINT Initializing : 1;
    UINT DaclProtected : 1; /* the object does not inherit permissions */
    UINT Dirty : 1;         /* the principals' ACEs were edited since the last apply */
    UINT EditMode : 1;      /* the page of the Edit... sheet */
    UINT ReadOnly : 1;      /* a page with Advanced: changes go through Edit... */
    UINT DaclKind : 2;      /* DACL_KIND_*: what the list shows when it has no names */
    UINT NotCanonical : 1;  /* the object's DACL is not in canonical order */
    UINT OrderWarned : 1;   /* that was reported once already */
    ACCESS_MASK FullAccess; /* the provider's widest general right (Full control) */
    LPWSTR OwnerText;       /* the owner's display name (Advanced shows it) */

    LPCWSTR ServerName;
} SECURITY_PAGE, *PSECURITY_PAGE;

#define DACL_KIND_ACES  0
#define DACL_KIND_EMPTY 1   /* a DACL without entries: no one has access */
#define DACL_KIND_NULL  2   /* no DACL: everyone has full access */
#define DACL_KIND_DENIED 3  /* the object's security could not be read: Advanced can still take ownership */

/* MISC ***********************************************************************/

DWORD
LoadAndFormatString(IN HINSTANCE hInstance,
                    IN UINT uID,
                    OUT LPWSTR *lpTarget,
                    ...);

BOOL
AclFitsOrReport(IN HWND hWnd,
                IN DWORD AclSize,
                IN DWORD AceCount);

LPARAM
ListViewGetSelectedItemData(IN HWND hwnd);

BOOL
ListViewSelectItem(IN HWND hwnd,
                   IN INT Index);

HRESULT
InitializeObjectPicker(IN PCWSTR ServerName,
                       IN PSI_OBJECT_INFO ObjectInfo,
                       OUT IDsObjectPicker **pDsObjectPicker);

VOID
FreeObjectPicker(IN IDsObjectPicker *pDsObjectPicker);

typedef BOOL (*POBJPICK_SELECTED_SID)(IN IDsObjectPicker *pDsObjectPicker,
                                      IN HWND hwndParent  OPTIONAL,
                                      IN PSID pSid,
                                      IN PVOID Context  OPTIONAL);

HRESULT
InvokeObjectPickerDialog(IN IDsObjectPicker *pDsObjectPicker,
                         IN HWND hwndParent  OPTIONAL,
                         IN POBJPICK_SELECTED_SID SelectedSidCallback,
                         IN PVOID Context  OPTIONAL);

/* ADVANCED SECURITY SETTINGS ***********************************************/

BOOL
ShowAdvancedSecurity(IN PSECURITY_PAGE sp);

/* CHECKLIST CONTROL **********************************************************/

#define CIS_DENYDISABLED        (0x8)
#define CIS_DENYENABLED (0x0)
#define CIS_ALLOWDISABLED       (0x4)
#define CIS_ALLOWENABLED        (0x0)
#define CIS_ALLOW       (0x2)
#define CIS_DENY        (0x1)
#define CIS_NONE        (0x0)
#define CIS_DISABLED    (CIS_ALLOWDISABLED | CIS_DENYDISABLED)

#define CLB_ALLOW       (0x1)
#define CLB_DENY        (0x0)

#define CIS_MASK (CIS_DISABLED | CIS_ALLOW | CIS_DENY)

#define CLM_ADDITEM     (WM_USER + 1)
#define CLM_DELITEM     (WM_USER + 2)
#define CLM_GETITEMCOUNT        (WM_USER + 3)
#define CLM_CLEAR       (WM_USER + 4)
#define CLM_SETCHECKBOXCOLUMN   (WM_USER + 5)
#define CLM_GETCHECKBOXCOLUMN   (WM_USER + 6)
#define CLM_CLEARCHECKBOXES     (WM_USER + 7)
#define CLM_SETITEMSTATE        (WM_USER + 8)
#define CLM_ENABLEQUICKSEARCH   (WM_USER + 9)
#define CLM_SETQUICKSEARCH_TIMEOUT_RESET        (WM_USER + 10)
#define CLM_SETQUICKSEARCH_TIMEOUT_SETFOCUS     (WM_USER + 11)
#define CLM_FINDITEMBYACCESSMASK    (WM_USER + 12)
#define CLM_GETITEMACCESSMASK       (WM_USER + 13)

#define CLN_CHANGINGITEMCHECKBOX        (101)

typedef struct _NMCHANGEITEMCHECKBOX
{
    NMHDR nmhdr;
    DWORD OldState;
    DWORD NewState;
    DWORD CheckBox;
    BOOL Checked;
    ACCESS_MASK AccessMask; /* the rights of the item whose box changes */
} NMCHANGEITEMCHECKBOX, *PNMCHANGEITEMCHECKBOX;

BOOL
RegisterCheckListControl(HINSTANCE hInstance);

VOID
UnregisterCheckListControl(HINSTANCE hInstance);

/* DLLMAIN ********************************************************************/

BOOL
WINAPI
DllMain(IN HINSTANCE hinstDLL,
        IN DWORD dwReason,
        IN LPVOID lpvReserved);

/* SIDCACHE *******************************************************************/

typedef struct _SIDREQRESULT
{
    LONG RefCount;
    SID_NAME_USE SidNameUse;
    LPWSTR AccountName;
    LPWSTR DomainName;
} SIDREQRESULT, *PSIDREQRESULT;

typedef VOID (*PSIDREQCOMPLETIONPROC)(IN HANDLE SidCacheMgr,
                                      IN PSID Sid,
                                      IN PSIDREQRESULT SidRequestResult,
                                      IN PVOID Context);

HANDLE
CreateSidCacheMgr(IN HANDLE Heap,
                  IN LPCWSTR SystemName);

VOID
DestroySidCacheMgr(IN HANDLE SidCacheMgr);

VOID
DequeueSidLookup(IN HANDLE SidCacheMgr,
                 IN PSID pSid);

BOOL
LookupSidCache(IN HANDLE SidCacheMgr,
               IN PSID pSid,
               IN PSIDREQCOMPLETIONPROC CompletionProc,
               IN PVOID Context);

VOID
ReferenceSidReqResult(IN HANDLE SidCacheMgr,
                      IN PSIDREQRESULT ReqResult);

VOID
DereferenceSidReqResult(IN HANDLE SidCacheMgr,
                        IN PSIDREQRESULT ReqResult);

/* aclui's own activation context (its resource-2 manifest), so its dialogs get
   the common controls they were designed for whatever the host process uses */
HANDLE
AcluiActCtx(VOID);

BOOL
AcluiActivate(OUT ULONG_PTR *Cookie);

VOID
AcluiDeactivate(IN BOOL Activated,
                IN ULONG_PTR Cookie);

#endif /* _ACLUI_PCH_ */
