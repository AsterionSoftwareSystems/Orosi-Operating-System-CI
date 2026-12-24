/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Shell change notification
 * COPYRIGHT:   Copyright 2020 Katayama Hirofumi MZ (katayama.hirofumi.mz@gmail.com)
 */
#include "shelldesktop.h"
#include "shlwapi_undoc.h"
#include "CDirectoryWatcher.h"
#include <assert.h>      // for assert

WINE_DEFAULT_DEBUG_CHANNEL(shcn);

// How long a SHCNF_FLUSH delivery waits for the windows it notified. SHCNF_FLUSH
// promises the notification was delivered when SHChangeNotify returns; a window
// that does not answer within this bound (hung, or busy for long) is given up on
// for the wait only: it still gets the notification when it pumps again, and the
// ticket stays alive until then. Non-flush deliveries never wait.
#define FLUSH_DELIVERY_TIMEOUT 3000

// A delivery ticket kept alive until every window it was sent to has handled it
struct CPendingTicket
{
    HANDLE hTicket;
    LONG cRefs;
};

// One window that has not yet handled its notification
struct CPendingDelivery
{
    UINT nID;
    HWND hwnd;
    CPendingTicket *pTicket;
};

//////////////////////////////////////////////////////////////////////////////

// notification target item
struct CWatchItem
{
    UINT nRegID;        // The registration ID.
    DWORD dwUserPID;    // The user PID; that is the process ID of the target window.
    LPREGENTRY pRegEntry;   // The registration entry.
    HWND hwndBroker;    // Client broker window (if any).
    CDirectoryWatcher *pDirWatch; // for filesystem notification
};

struct CRecentEvent
{
    LONG wEventId;
    LPITEMIDLIST pidl1;
    LPITEMIDLIST pidl2;
    DWORD dwTick;
};

#define RECENT_EVENT_LIFETIME 1000
#define RECENT_EVENT_MAX 64

//////////////////////////////////////////////////////////////////////////////
// CChangeNotifyServer
//
// CChangeNotifyServer implements a window that handles all shell change notifications.
// It runs in the context of explorer and specifically in the thread of the shell desktop.
// Shell change notification api exported from shell32 forwards all their calls
// to this window where all processing takes place.

class CChangeNotifyServer :
    public CWindowImpl<CChangeNotifyServer, CWindow, CWorkerTraits>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IOleWindow
{
public:
    CChangeNotifyServer();
    virtual ~CChangeNotifyServer();
    HRESULT Initialize();

    // *** IOleWindow methods ***
    STDMETHOD(GetWindow)(HWND *lphwnd) override;
    STDMETHOD(ContextSensitiveHelp)(BOOL fEnterMode) override;

    // Message handlers
    LRESULT OnRegister(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnUnRegister(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnDeliverNotification(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnSuspendResume(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnRemoveByPID(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnDriveChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnDestroy(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled);

    DECLARE_NOT_AGGREGATABLE(CChangeNotifyServer)

    DECLARE_PROTECT_FINAL_CONSTRUCT()
    BEGIN_COM_MAP(CChangeNotifyServer)
        COM_INTERFACE_ENTRY_IID(IID_IOleWindow, IOleWindow)
    END_COM_MAP()

    DECLARE_WND_CLASS_EX(L"WorkerW", 0, 0)

    BEGIN_MSG_MAP(CChangeNotifyServer)
        MESSAGE_HANDLER(CN_REGISTER, OnRegister)
        MESSAGE_HANDLER(CN_UNREGISTER, OnUnRegister)
        MESSAGE_HANDLER(CN_DELIVER_NOTIFICATION, OnDeliverNotification)
        MESSAGE_HANDLER(CN_SUSPEND_RESUME, OnSuspendResume)
        MESSAGE_HANDLER(CN_UNREGISTER_PROCESS, OnRemoveByPID);
        MESSAGE_HANDLER(CN_DRIVE_CHANGE, OnDriveChange)
        MESSAGE_HANDLER(WM_DESTROY, OnDestroy);
    END_MSG_MAP()

private:
    UINT m_nNextRegID;
    CSimpleArray<CWatchItem*> m_items;
    CSimpleArray<CRecentEvent> m_recent;

    BOOL AddItem(CWatchItem *pItem);
    BOOL RemoveItemsByRegID(UINT nRegID);
    BOOL RemoveItemsByProcess(DWORD dwUserPID);
    void DestroyItem(CWatchItem *pItem, HWND *phwndBroker);
    void DestroyAllItems();
    BOOL AcquireDirWatch(LPREGENTRY pRegEntry, CDirectoryWatcher **ppDirWatch);
    static void ReleaseDirWatch(CDirectoryWatcher *pDirWatch);
    void SweepDeadItems();

    UINT GetNextRegID();
    BOOL DeliverNotification(HANDLE hTicket, DWORD dwOwnerPID, BOOL *pbTicketTaken);
    void SweepPendingDeliveries();
    void WaitForDeliveries(CPendingTicket *pTicket, DWORD dwTimeout);
    static void ReleasePendingTicket(CPendingTicket *pTicket);
    static VOID CALLBACK DeliveryCallback(HWND hwnd, UINT uMsg, ULONG_PTR dwData, LRESULT lResult);

    CSimpleArray<CPendingDelivery> m_pending;
    UINT m_nNextDeliveryID;
    static CChangeNotifyServer *s_pServer; // the server window of this (desktop) thread
    void OnDeliveryDone(UINT nID);
    BOOL ShouldNotify(LPDELITICKET pTicket, LPREGENTRY pRegEntry);
    BOOL IsCrossSourceDuplicate(LPDELITICKET pTicket);
    void RemoveRecentEvent(INT i);
};

CChangeNotifyServer *CChangeNotifyServer::s_pServer = NULL;

CChangeNotifyServer::CChangeNotifyServer()
    : m_nNextRegID(INVALID_REG_ID)
    , m_nNextDeliveryID(0)
{
    // Delivery callbacks reach the server only through s_pServer, and delivery IDs
    // are per instance, so there must be one server per process (the desktop's)
    assert(s_pServer == NULL);
    if (s_pServer)
        ERR("Second change notification server in this process\n");
    s_pServer = this;
}

CChangeNotifyServer::~CChangeNotifyServer()
{
    if (s_pServer == this)
        s_pServer = NULL;
    // Windows still holding a notification can no longer report back
    while (m_pending.GetSize() > 0)
    {
        ReleasePendingTicket(m_pending[0].pTicket);
        m_pending.RemoveAt(0);
    }
    while (m_recent.GetSize() > 0)
        RemoveRecentEvent(0);
}

void CChangeNotifyServer::RemoveRecentEvent(INT i)
{
    ILFree(m_recent[i].pidl1);
    ILFree(m_recent[i].pidl2);
    m_recent.RemoveAt(i);
}

static BOOL IsSamePidl(LPCITEMIDLIST pidlA, LPCITEMIDLIST pidlB)
{
    if (!pidlA || !pidlB)
        return pidlA == pidlB;
    return ILIsEqual(pidlA, pidlB);
}

BOOL CChangeNotifyServer::IsCrossSourceDuplicate(LPDELITICKET pTicket)
{
    LPITEMIDLIST pidl1 = NULL, pidl2 = NULL;
    if (pTicket->ibOffset1)
        pidl1 = (LPITEMIDLIST)((LPBYTE)pTicket + pTicket->ibOffset1);
    if (pTicket->ibOffset2)
        pidl2 = (LPITEMIDLIST)((LPBYTE)pTicket + pTicket->ibOffset2);

    for (INT i = m_recent.GetSize() - 1; i >= 0; --i)
    {
        if (pTicket->dwTick - m_recent[i].dwTick > RECENT_EVENT_LIFETIME)
            RemoveRecentEvent(i);
    }

    for (INT i = 0; i < m_recent.GetSize(); ++i)
    {
        if ((ULONG)(m_recent[i].wEventId ^ pTicket->wEventId) == SHCNE_INTERRUPT &&
            IsSamePidl(m_recent[i].pidl1, pidl1) && IsSamePidl(m_recent[i].pidl2, pidl2))
        {
            RemoveRecentEvent(i);
            return TRUE;
        }
    }

    if (m_recent.GetSize() >= RECENT_EVENT_MAX)
        RemoveRecentEvent(0);

    CRecentEvent recent = { pTicket->wEventId, NULL, NULL, pTicket->dwTick };
    if (pidl1)
        recent.pidl1 = ILClone(pidl1);
    if (pidl2)
        recent.pidl2 = ILClone(pidl2);
    if ((pidl1 && !recent.pidl1) || (pidl2 && !recent.pidl2) || !m_recent.Add(recent))
    {
        ILFree(recent.pidl1);
        ILFree(recent.pidl2);
    }
    return FALSE;
}

BOOL CChangeNotifyServer::AddItem(CWatchItem *pItem)
{
    // find the empty room
    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        if (m_items[i] == NULL)
        {
            // found the room, populate it
            m_items[i] = pItem;
            return TRUE;
        }
    }

    // no empty room found
    m_items.Add(pItem);
    return TRUE;
}

void CChangeNotifyServer::DestroyItem(CWatchItem *pItem, HWND *phwndBroker)
{
    assert(pItem);

    // destroy broker if any and if first time
    HWND hwndBroker = pItem->hwndBroker;
    pItem->hwndBroker = NULL;
    if (hwndBroker && hwndBroker != *phwndBroker)
    {
        // The broker belongs to the client's thread, and DestroyWindow from this
        // thread fails there (ERROR_ACCESS_DENIED). Let that thread destroy it, once
        // we know the handle still names that client's broker.
        DWORD dwPID = 0;
        WCHAR szClass[16];
        if (::GetWindowThreadProcessId(hwndBroker, &dwPID) && dwPID == pItem->dwUserPID &&
            ::GetClassNameW(hwndBroker, szClass, _countof(szClass)) &&
            lstrcmpW(szClass, L"WorkerW") == 0)
        {
            ::PostMessageW(hwndBroker, WM_CLOSE, 0, 0);
        }
        *phwndBroker = hwndBroker;
    }

    CDirectoryWatcher *pDirWatch = pItem->pDirWatch;
    pItem->pDirWatch = NULL;
    ReleaseDirWatch(pDirWatch);

    // free
    SHFree(pItem->pRegEntry);
    delete pItem;
}

void CChangeNotifyServer::DestroyAllItems()
{
    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        if (m_items[i])
        {
            HWND hwndBroker = NULL;
            DestroyItem(m_items[i], &hwndBroker);
            m_items[i] = NULL;
        }
    }
    m_items.RemoveAll();
}

BOOL CChangeNotifyServer::RemoveItemsByRegID(UINT nRegID)
{
    BOOL bFound = FALSE;
    HWND hwndBroker = NULL;
    assert(nRegID != INVALID_REG_ID);
    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        if (m_items[i] && m_items[i]->nRegID == nRegID)
        {
            bFound = TRUE;
            DestroyItem(m_items[i], &hwndBroker);
            m_items[i] = NULL;
        }
    }
    return bFound;
}

BOOL CChangeNotifyServer::RemoveItemsByProcess(DWORD dwUserPID)
{
    BOOL bFound = FALSE;
    HWND hwndBroker = NULL;
    assert(dwUserPID != 0);
    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        if (m_items[i] && m_items[i]->dwUserPID == dwUserPID)
        {
            bFound = TRUE;
            DestroyItem(m_items[i], &hwndBroker);
            m_items[i] = NULL;
        }
    }
    return bFound;
}

// the drive bit (as in GetLogicalDrives) of a path that starts with a drive letter, or 0
static DWORD
GetDriveBit(LPCWSTR pszPath)
{
    if (!pszPath || !pszPath[0] || pszPath[1] != L':')
        return 0;

    WCHAR ch = pszPath[0];
    if (ch >= L'a' && ch <= L'z')
        ch -= (L'a' - L'A');
    if (ch < L'A' || ch > L'Z')
        return 0;

    return 1 << (ch - L'A');
}

// Take the running watcher of this folder, or start one. One change on disk must be
// reported once, however many registrations watch the folder.
BOOL CChangeNotifyServer::AcquireDirWatch(LPREGENTRY pRegEntry, CDirectoryWatcher **ppDirWatch)
{
    *ppDirWatch = NULL;
    if (pRegEntry->ibPidl == 0 || !(pRegEntry->fSources & SHCNRF_InterruptLevel))
        return TRUE;

    WCHAR szPath[MAX_PATH], szFull[MAX_PATH];
    LPITEMIDLIST pidl = (LPITEMIDLIST)((LPBYTE)pRegEntry + pRegEntry->ibPidl);
    if (!SHGetPathFromIDListW(pidl, szPath) || !PathIsDirectoryW(szPath))
        return TRUE;

    DWORD cch = GetFullPathNameW(szPath, _countof(szFull), szFull, NULL);
    if (cch == 0 || cch >= _countof(szFull))
        return TRUE;

    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        CDirectoryWatcher *pOther = m_items[i] ? m_items[i]->pDirWatch : NULL;
        if (pOther && pOther->m_hDirectory != INVALID_HANDLE_VALUE &&
            (pOther->IsRecursive() || !pRegEntry->fRecursive) &&
            lstrcmpiW(pOther->m_szDirectoryPath, szFull) == 0)
        {
            pOther->m_cUsers++;
            *ppDirWatch = pOther;
            return TRUE;
        }
    }

    CDirectoryWatcher *pNew = CDirectoryWatcher::Create(szFull, pRegEntry->fRecursive);
    if (!pNew)
        return TRUE;
    if (!pNew->RequestAddWatcher())
    {
        delete pNew;
        return FALSE;
    }
    pNew->m_cUsers = 1;
    *ppDirWatch = pNew;

    // It also covers the registrations that watched the same folder without subfolders
    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        CDirectoryWatcher *pOther = m_items[i] ? m_items[i]->pDirWatch : NULL;
        if (pOther && pOther != pNew && lstrcmpiW(pOther->m_szDirectoryPath, szFull) == 0)
        {
            pNew->m_cUsers++;
            m_items[i]->pDirWatch = pNew;
            ReleaseDirWatch(pOther);
        }
    }
    return TRUE;
}

void CChangeNotifyServer::ReleaseDirWatch(CDirectoryWatcher *pDirWatch)
{
    if (pDirWatch && --pDirWatch->m_cUsers == 0 && !pDirWatch->RequestTermination())
        delete pDirWatch; // no watcher thread, so nothing is in flight
}

// A program can end without deregistering; its folders must not stay watched
void CChangeNotifyServer::SweepDeadItems()
{
    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        if (m_items[i] && !::IsWindow((HWND)LongToHandle(m_items[i]->pRegEntry->hwnd)))
        {
            CWatchItem *pItem = m_items[i];
            HWND hwndBroker = NULL;
            m_items[i] = NULL;
            DestroyItem(pItem, &hwndBroker);
        }
    }
}

// Message CN_REGISTER: Register the registration entry.
//   wParam: The handle of registration entry.
//   lParam: The owner PID of registration entry.
//   return: TRUE if successful.
LRESULT CChangeNotifyServer::OnRegister(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    TRACE("OnRegister(%p, %u, %p, %p)\n", m_hWnd, uMsg, wParam, lParam);

    // lock the registration entry
    HANDLE hRegEntry = (HANDLE)wParam;
    DWORD dwOwnerPID = (DWORD)lParam;
    LPREGENTRY pRegEntry = (LPREGENTRY)SHLockSharedEx(hRegEntry, dwOwnerPID, TRUE);
    if (pRegEntry == NULL || pRegEntry->dwMagic != REGENTRY_MAGIC)
    {
        ERR("pRegEntry is invalid\n");
        SHUnlockShared(pRegEntry);
        return FALSE;
    }

    // update registration ID if necessary
    if (pRegEntry->nRegID == INVALID_REG_ID)
        pRegEntry->nRegID = GetNextRegID();

    TRACE("pRegEntry->nRegID: %u\n", pRegEntry->nRegID);

    // get the user PID; that is the process ID of the target window
    DWORD dwUserPID;
    GetWindowThreadProcessId((HWND)LongToHandle(pRegEntry->hwnd), &dwUserPID);

    // get broker if any
    HWND hwndBroker = (HWND)LongToHandle(pRegEntry->hwndBroker);

    // clone the registration entry
    LPREGENTRY pNewEntry = (LPREGENTRY)SHAlloc(pRegEntry->cbSize);
    if (pNewEntry == NULL)
    {
        ERR("Out of memory\n");
        pRegEntry->nRegID = INVALID_REG_ID;
        SHUnlockShared(pRegEntry);
        return FALSE;
    }
    CopyMemory(pNewEntry, pRegEntry, pRegEntry->cbSize);

    // create a directory watch if necessary
    SweepDeadItems();
    CDirectoryWatcher *pDirWatch;
    if (!AcquireDirWatch(pRegEntry, &pDirWatch))
    {
        ERR("RequestAddWatcher failed: %u\n", pRegEntry->nRegID);
        pRegEntry->nRegID = INVALID_REG_ID;
        SHUnlockShared(pRegEntry);
        SHFree(pNewEntry);
        return FALSE;
    }

    // unlock the registry entry
    SHUnlockShared(pRegEntry);

    // add an item
    CWatchItem *pItem = new CWatchItem { pNewEntry->nRegID, dwUserPID, pNewEntry, hwndBroker, pDirWatch };
    return AddItem(pItem);
}

// Message CN_UNREGISTER: Unregister registration entries.
//   wParam: The registration ID.
//   lParam: Ignored.
//   return: TRUE if successful.
LRESULT CChangeNotifyServer::OnUnRegister(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    TRACE("OnUnRegister(%p, %u, %p, %p)\n", m_hWnd, uMsg, wParam, lParam);

    // validate registration ID
    UINT nRegID = (UINT)wParam;
    if (nRegID == INVALID_REG_ID)
    {
        ERR("INVALID_REG_ID\n");
        return FALSE;
    }

    // remove it
    return RemoveItemsByRegID(nRegID);
}

// Message CN_DELIVER_NOTIFICATION: Perform a delivery.
//   wParam: The handle of delivery ticket.
//   lParam: The owner PID of delivery ticket.
//   return: TRUE if necessary.
LRESULT CChangeNotifyServer::OnDeliverNotification(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    TRACE("OnDeliverNotification(%p, %u, %p, %p)\n", m_hWnd, uMsg, wParam, lParam);

    HANDLE hTicket = (HANDLE)wParam;
    DWORD dwOwnerPID = (DWORD)lParam;

    // do delivery
    BOOL bTicketTaken = FALSE;
    BOOL ret = DeliverNotification(hTicket, dwOwnerPID, &bTicketTaken);

    // free the ticket, unless windows that were sent it still have to handle it
    if (!bTicketTaken)
        SHFreeShared(hTicket, dwOwnerPID);
    return ret;
}

// Message CN_SUSPEND_RESUME: Suspend or resume the change notification.
//   (specification is unknown)
LRESULT CChangeNotifyServer::OnSuspendResume(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    TRACE("OnSuspendResume\n");

    // FIXME
    return FALSE;
}

// Message CN_UNREGISTER_PROCESS: Remove registration entries by PID.
//   wParam: The user PID.
//   lParam: Ignored.
//   return: Zero.
LRESULT CChangeNotifyServer::OnRemoveByPID(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    DWORD dwUserPID = (DWORD)wParam;
    RemoveItemsByProcess(dwUserPID);
    return 0;
}

// Message CN_DRIVE_CHANGE: Drives went away or arrived.
//   wParam: Bit mask of the drive letters that went away.
//   lParam: Bit mask of the drive letters that arrived.
//   return: Zero.
//
// A directory watch keeps a handle open on its volume. A removable volume
// that went away cannot finish its removal while such a handle exists, and
// a volume that came back has to be watched again, so the watches follow
// the drives out and in.
LRESULT CChangeNotifyServer::OnDriveChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    DWORD dwRemoved = (DWORD)wParam;
    DWORD dwAdded = (DWORD)lParam;

    TRACE("OnDriveChange(removed 0x%lx, added 0x%lx)\n", dwRemoved, dwAdded);

    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        CWatchItem *pItem = m_items[i];
        if (!pItem)
            continue;

        if (pItem->pDirWatch)
        {
            if (dwRemoved & GetDriveBit(pItem->pDirWatch->m_szDirectoryPath))
            {
                TRACE("closing the watch on '%S'\n", pItem->pDirWatch->m_szDirectoryPath);
                ReleaseDirWatch(pItem->pDirWatch);
                pItem->pDirWatch = NULL;
            }
        }
        else if (dwAdded && pItem->pRegEntry->ibPidl &&
                 (pItem->pRegEntry->fSources & SHCNRF_InterruptLevel))
        {
            WCHAR szPath[MAX_PATH];
            LPITEMIDLIST pidl = (LPITEMIDLIST)((LPBYTE)pItem->pRegEntry + pItem->pRegEntry->ibPidl);
            if (!SHGetPathFromIDListW(pidl, szPath) || !(dwAdded & GetDriveBit(szPath)))
                continue;

            CDirectoryWatcher *pDirWatch;
            if (!AcquireDirWatch(pItem->pRegEntry, &pDirWatch))
                ERR("RequestAddWatcher failed: %u\n", pItem->pRegEntry->nRegID);
            pItem->pDirWatch = pDirWatch;
        }
    }

    return 0;
}

LRESULT CChangeNotifyServer::OnDestroy(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    DestroyAllItems();
    CDirectoryWatcher::RequestAllWatchersTermination();
    return 0;
}

// get next valid registration ID
UINT CChangeNotifyServer::GetNextRegID()
{
    m_nNextRegID++;
    if (m_nNextRegID == INVALID_REG_ID)
        m_nNextRegID++;
    return m_nNextRegID;
}

void CChangeNotifyServer::ReleasePendingTicket(CPendingTicket *pTicket)
{
    if (--pTicket->cRefs == 0)
    {
        SHFreeShared(pTicket->hTicket, GetCurrentProcessId());
        delete pTicket;
    }
}

// Called on this thread when a window has handled (or could not take) its notification
VOID CALLBACK
CChangeNotifyServer::DeliveryCallback(HWND hwnd, UINT uMsg, ULONG_PTR dwData, LRESULT lResult)
{
    if (s_pServer)
        s_pServer->OnDeliveryDone((UINT)dwData);
}

void CChangeNotifyServer::OnDeliveryDone(UINT nID)
{
    for (INT i = 0; i < m_pending.GetSize(); ++i)
    {
        if (m_pending[i].nID == nID)
        {
            ReleasePendingTicket(m_pending[i].pTicket);
            m_pending.RemoveAt(i);
            return;
        }
    }
    // already swept: the window was destroyed before it reported back
}

// A destroyed window can no longer read its ticket, and its callback may never come
void CChangeNotifyServer::SweepPendingDeliveries()
{
    for (INT i = m_pending.GetSize() - 1; i >= 0; --i)
    {
        if (!::IsWindow(m_pending[i].hwnd))
        {
            ReleasePendingTicket(m_pending[i].pTicket);
            m_pending.RemoveAt(i);
        }
    }
}

// Let the windows notified with this ticket handle it, for at most dwTimeout ms.
// Only sent messages are processed meanwhile, which is what the callbacks are.
//
// Sent messages handled here can re-enter the server (CN_REGISTER, CN_UNREGISTER,
// another CN_DELIVER_NOTIFICATION), which is fine: the m_items loop has finished and
// pTicket is kept alive by the caller's reference. The server window cannot be
// destroyed from inside this wait today: no client sends it WM_DESTROY or
// WM_CLOSE, and it is destroyed only when the desktop thread ends. If that ever
// changes, this wait (and DeliverNotification after it) would return into a
// destroyed server, so the window must then be kept alive across the wait.
void CChangeNotifyServer::WaitForDeliveries(CPendingTicket *pTicket, DWORD dwTimeout)
{
    DWORD dwStart = GetTickCount();
    while (pTicket->cRefs > 1)
    {
        DWORD dwElapsed = GetTickCount() - dwStart;
        if (dwElapsed >= dwTimeout)
        {
            WARN("Flush delivery timed out with %ld window(s) pending\n", pTicket->cRefs - 1);
            break;
        }
        MsgWaitForMultipleObjectsEx(0, NULL, dwTimeout - dwElapsed, QS_SENDMESSAGE, 0);
        MSG msg;
        PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    }
}

// This function is called from CChangeNotifyServer::OnDeliverNotification.
// The function notifies to the registration entries that should be notified.
//
// Each window gets the notification through SendMessageCallbackW, so a window that
// is slow or hung never blocks this thread (and with it every SHChangeNotify caller
// and registration). The ticket stays alive until the last of those windows has
// handled it; *pbTicketTaken tells the caller not to free it then.
BOOL CChangeNotifyServer::DeliverNotification(HANDLE hTicket, DWORD dwOwnerPID, BOOL *pbTicketTaken)
{
    TRACE("DeliverNotification(%p, %p, 0x%lx)\n", m_hWnd, hTicket, dwOwnerPID);

    *pbTicketTaken = FALSE;

    // lock the delivery ticket
    LPDELITICKET pTicket = (LPDELITICKET)SHLockSharedEx(hTicket, dwOwnerPID, FALSE);
    if (pTicket == NULL || pTicket->dwMagic != DELITICKET_MAGIC)
    {
        ERR("pTicket is invalid\n");
        SHUnlockShared(pTicket);
        return FALSE;
    }

    SweepPendingDeliveries();
    SweepDeadItems();

    // The ticket can outlive this call only if it belongs to this process, which is
    // how SHChangeNotify creates it; otherwise deliver synchronously as before.
    CPendingTicket *pPending = NULL;
    if (dwOwnerPID == GetCurrentProcessId())
    {
        pPending = new CPendingTicket { hTicket, 1 }; // this function holds one reference
        *pbTicketTaken = (pPending != NULL);
    }
    BOOL bFlush = (pTicket->uFlags & (SHCNF_FLUSH | SHCNF_FLUSHNOWAIT)) == SHCNF_FLUSH;

    BOOL bDuplicate = IsCrossSourceDuplicate(pTicket);

    // for all items
    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        if (m_items[i] == NULL)
            continue;

        LPREGENTRY pRegEntry = m_items[i]->pRegEntry;
        if (pRegEntry == NULL || pRegEntry->dwMagic != REGENTRY_MAGIC)
        {
            ERR("pRegEntry is invalid\n");
            continue;
        }

        if (bDuplicate &&
            (pRegEntry->fSources & (SHCNRF_ShellLevel | SHCNRF_InterruptLevel)) ==
            (SHCNRF_ShellLevel | SHCNRF_InterruptLevel))
        {
            continue;
        }

        // should we notify for it?
        BOOL bNotify = ShouldNotify(pTicket, pRegEntry);
        if (bNotify)
        {
            // do notify
            TRACE("Notifying: %p, 0x%x, %p, %lu\n",
                  LongToHandle(pRegEntry->hwnd), pRegEntry->uMsg, hTicket, dwOwnerPID);
            HWND hwnd = (HWND)LongToHandle(pRegEntry->hwnd);
            if (::IsHungAppWindow(hwnd))
            {
                WARN("Window %p is hung, notification skipped\n", hwnd);
                continue;
            }
            if (pPending)
            {
                CPendingDelivery delivery = { ++m_nNextDeliveryID, hwnd, pPending };
                if (!m_pending.Add(delivery))
                {
                    ERR("Out of memory\n");
                    continue;
                }
                pPending->cRefs++;
                // For a window of this thread the callback runs before this returns
                if (!SendMessageCallbackW(hwnd, pRegEntry->uMsg, (WPARAM)hTicket, dwOwnerPID,
                                          DeliveryCallback, delivery.nID))
                {
                    TRACE("SendMessageCallbackW failed: %ld\n", ::GetLastError());
                    OnDeliveryDone(delivery.nID);
                }
            }
            else
            {
                // The ticket is freed when this returns, so a message must never be
                // delivered late: no timeout, only skip windows that are already hung.
                DWORD_PTR dwResult;
                SendMessageTimeoutW(hwnd, pRegEntry->uMsg, (WPARAM)hTicket, dwOwnerPID,
                                    SMTO_ABORTIFHUNG, 0x7FFFFFFF, &dwResult);
            }
        }
    }

    // unlock the ticket
    SHUnlockShared(pTicket);

    if (pPending)
    {
        // SHCNF_FLUSH promises the notification was delivered when SHChangeNotify returns
        if (bFlush)
            WaitForDeliveries(pPending, FLUSH_DELIVERY_TIMEOUT);
        ReleasePendingTicket(pPending);
    }

    return TRUE;
}

BOOL CChangeNotifyServer::ShouldNotify(LPDELITICKET pTicket, LPREGENTRY pRegEntry)
{
#define RETURN(x) do { \
    TRACE("ShouldNotify return %d\n", (x)); \
    return (x); \
} while (0)

    if (pRegEntry->fWatchOnly)
        RETURN(FALSE);

    if (pTicket->wEventId & SHCNE_INTERRUPT)
    {
        if (!(pRegEntry->fSources & SHCNRF_InterruptLevel))
            RETURN(FALSE);
        if (!pRegEntry->ibPidl)
            RETURN(FALSE);
    }
    else
    {
        if (!(pRegEntry->fSources & SHCNRF_ShellLevel))
            RETURN(FALSE);
    }

    if (!(pTicket->wEventId & pRegEntry->fEvents))
        RETURN(FALSE);

    LPITEMIDLIST pidl = NULL, pidl1 = NULL, pidl2 = NULL;
    if (pRegEntry->ibPidl)
        pidl = (LPITEMIDLIST)((LPBYTE)pRegEntry + pRegEntry->ibPidl);
    if (pTicket->ibOffset1)
        pidl1 = (LPITEMIDLIST)((LPBYTE)pTicket + pTicket->ibOffset1);
    if (pTicket->ibOffset2)
        pidl2 = (LPITEMIDLIST)((LPBYTE)pTicket + pTicket->ibOffset2);

    if (pidl == NULL || (pTicket->wEventId & SHCNE_GLOBALEVENTS))
        RETURN(TRUE);

    if (pRegEntry->fRecursive)
    {
        if (ILIsParent(pidl, pidl1, FALSE) ||
            (pidl2 && ILIsParent(pidl, pidl2, FALSE)))
        {
            RETURN(TRUE);
        }
    }
    else
    {
        if (ILIsEqual(pidl, pidl1) ||
            ILIsParent(pidl, pidl1, TRUE) ||
            (pidl2 && ILIsParent(pidl, pidl2, TRUE)))
        {
            RETURN(TRUE);
        }
    }

    RETURN(FALSE);
#undef RETURN
}

HRESULT WINAPI CChangeNotifyServer::GetWindow(HWND* phwnd)
{
    if (!phwnd)
        return E_INVALIDARG;
    *phwnd = m_hWnd;
    return S_OK;
}

HRESULT WINAPI CChangeNotifyServer::ContextSensitiveHelp(BOOL fEnterMode)
{
    return E_NOTIMPL;
}

HRESULT CChangeNotifyServer::Initialize()
{
    // This is called by CChangeNotifyServer_CreateInstance right after instantiation.
    HWND hwnd = SHCreateDefaultWorkerWindow();
    if (!hwnd)
        return E_FAIL;
    SubclassWindow(hwnd);
    return S_OK;
}

HRESULT CChangeNotifyServer_CreateInstance(REFIID riid, void **ppv)
{
    return ShellObjectCreatorInit<CChangeNotifyServer>(riid, ppv);
}
