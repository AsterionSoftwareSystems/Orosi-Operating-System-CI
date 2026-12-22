/*
 * PROJECT:     Orosi Explorer
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Accessibility (MSAA) for the quick settings panel: one simple element per tile, slider and button
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

/* The STL first: ATL then sees _NEW and skips its own placement new */
#include <new>
#include <string>
#include <vector>
/* libc++ has placement new but no _NEW guard; without it atlcoll.h defines a second one */
#ifndef _NEW
#define _NEW
#endif
/* The STL headers drop the windef.h min/max macros that precomp.h and this file use */
#ifndef max
#define max(a, b) (((a) > (b)) ? (a) : (b))
#endif
#ifndef min
#define min(a, b) (((a) < (b)) ? (a) : (b))
#endif
#include "precomp.h"
#include <oleacc.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include "qspanel.h"

namespace QuickSettings
{

class PanelAccessible final : public IAccessible
{
public:
    explicit PanelAccessible(Panel *pPanel) : m_cRef(1), m_pPanel(pPanel), m_hwnd(pPanel->m_hWnd) {}

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDispatch) || IsEqualIID(riid, IID_IAccessible))
        {
            *ppv = static_cast<IAccessible *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
    STDMETHODIMP_(ULONG) Release() override
    {
        LONG cRef = InterlockedDecrement(&m_cRef);
        if (!cRef)
            delete this;
        return cRef;
    }

    /* IDispatch: names and actions go through IAccessible only */
    STDMETHODIMP GetTypeInfoCount(UINT *pctinfo) override { *pctinfo = 0; return S_OK; }
    STDMETHODIMP GetTypeInfo(UINT, LCID, ITypeInfo **) override { return E_NOTIMPL; }
    STDMETHODIMP GetIDsOfNames(REFIID, LPOLESTR *, UINT, LCID, DISPID *) override { return E_NOTIMPL; }
    STDMETHODIMP Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS *, VARIANT *, EXCEPINFO *, UINT *) override
    {
        return E_NOTIMPL;
    }

    /* IAccessible */
    STDMETHODIMP get_accParent(IDispatch **ppdispParent) override
    {
        if (!Alive())
            return RPC_E_DISCONNECTED;
        return AccessibleObjectFromWindow(m_hwnd, (DWORD)OBJID_WINDOW, IID_IDispatch, (void **)ppdispParent);
    }

    STDMETHODIMP get_accChildCount(long *pcountChildren) override
    {
        if (!Alive())
            return RPC_E_DISCONNECTED;
        *pcountChildren = (long)m_pPanel->ItemCount();
        return S_OK;
    }

    STDMETHODIMP get_accChild(VARIANT varChild, IDispatch **ppdispChild) override
    {
        *ppdispChild = NULL;
        return Child(varChild) >= 0 ? S_FALSE : E_INVALIDARG;
    }

    STDMETHODIMP get_accName(VARIANT varChild, BSTR *pszName) override
    {
        WCHAR szName[160];
        int i = Child(varChild);

        *pszName = NULL;
        if (i == SelfChild)
            String(IDS_TRAYQUICKSETTINGS_TOOLTIP, szName, _countof(szName));
        else if (i >= 0)
            m_pPanel->ItemName((UINT)i, szName, _countof(szName));
        else
            return E_INVALIDARG;
        *pszName = SysAllocString(szName);
        return *pszName ? S_OK : E_OUTOFMEMORY;
    }

    STDMETHODIMP get_accValue(VARIANT varChild, BSTR *pszValue) override
    {
        WCHAR szValue[160];
        int i = Child(varChild);

        *pszValue = NULL;
        if (i < 0)
            return i == SelfChild ? S_FALSE : E_INVALIDARG;
        if (!m_pPanel->ItemValue((UINT)i, szValue, _countof(szValue)))
            return S_FALSE;
        *pszValue = SysAllocString(szValue);
        return *pszValue ? S_OK : E_OUTOFMEMORY;
    }

    STDMETHODIMP get_accDescription(VARIANT, BSTR *pszDescription) override
    {
        *pszDescription = NULL;
        return S_FALSE;
    }

    STDMETHODIMP get_accRole(VARIANT varChild, VARIANT *pvarRole) override
    {
        int i = Child(varChild);

        if (i == NotAChild)
            return E_INVALIDARG;
        pvarRole->vt = VT_I4;
        pvarRole->lVal = i == SelfChild ? ROLE_SYSTEM_PANE : (LONG)m_pPanel->ItemRole((UINT)i);
        return S_OK;
    }

    STDMETHODIMP get_accState(VARIANT varChild, VARIANT *pvarState) override
    {
        int i = Child(varChild);

        if (i == NotAChild)
            return E_INVALIDARG;
        pvarState->vt = VT_I4;
        pvarState->lVal = i == SelfChild ? STATE_SYSTEM_FOCUSABLE : (LONG)m_pPanel->ItemState((UINT)i);
        return S_OK;
    }

    STDMETHODIMP get_accHelp(VARIANT, BSTR *pszHelp) override
    {
        *pszHelp = NULL;
        return S_FALSE;
    }

    STDMETHODIMP get_accHelpTopic(BSTR *pszHelpFile, VARIANT, long *pidTopic) override
    {
        *pszHelpFile = NULL;
        *pidTopic = 0;
        return S_FALSE;
    }

    STDMETHODIMP get_accKeyboardShortcut(VARIANT, BSTR *pszKeyboardShortcut) override
    {
        *pszKeyboardShortcut = NULL;
        return S_FALSE;
    }

    STDMETHODIMP get_accFocus(VARIANT *pvarChild) override
    {
        int i;

        if (!Alive())
            return RPC_E_DISCONNECTED;
        i = m_pPanel->FocusedItem();
        pvarChild->vt = VT_I4;
        pvarChild->lVal = (i >= 0 && (UINT)i < m_pPanel->ItemCount()) ? i + 1 : CHILDID_SELF;
        return S_OK;
    }

    STDMETHODIMP get_accSelection(VARIANT *pvarChildren) override
    {
        pvarChildren->vt = VT_EMPTY;
        return S_FALSE;
    }

    STDMETHODIMP get_accDefaultAction(VARIANT varChild, BSTR *pszDefaultAction) override
    {
        int i = Child(varChild);

        *pszDefaultAction = NULL;
        if (i == NotAChild)
            return E_INVALIDARG;
        if (i == SelfChild || m_pPanel->ItemRole((UINT)i) == ROLE_SYSTEM_SLIDER)
            return S_FALSE;
        *pszDefaultAction = SysAllocString(m_pPanel->ItemRole((UINT)i) == ROLE_SYSTEM_CHECKBUTTON ? L"Toggle" : L"Press");
        return *pszDefaultAction ? S_OK : E_OUTOFMEMORY;
    }

    STDMETHODIMP accSelect(long, VARIANT) override { return S_FALSE; }

    STDMETHODIMP accLocation(long *pxLeft, long *pyTop, long *pcxWidth, long *pcyHeight, VARIANT varChild) override
    {
        RECT rc;
        int i = Child(varChild);

        if (i == NotAChild)
            return E_INVALIDARG;
        if (i == SelfChild)
            ::GetWindowRect(m_hwnd, &rc);
        else
            m_pPanel->ItemScreenRect((UINT)i, &rc);
        *pxLeft = rc.left;
        *pyTop = rc.top;
        *pcxWidth = rc.right - rc.left;
        *pcyHeight = rc.bottom - rc.top;
        return S_OK;
    }

    STDMETHODIMP accNavigate(long navDir, VARIANT varStart, VARIANT *pvarEndUpAt) override
    {
        int i = Child(varStart), n;

        pvarEndUpAt->vt = VT_EMPTY;
        if (i == NotAChild)
            return E_INVALIDARG;
        n = (int)m_pPanel->ItemCount();
        switch (navDir)
        {
            case NAVDIR_FIRSTCHILD: i = i == SelfChild && n ? 0 : NotAChild; break;
            case NAVDIR_LASTCHILD: i = i == SelfChild && n ? n - 1 : NotAChild; break;
            case NAVDIR_NEXT: case NAVDIR_DOWN: case NAVDIR_RIGHT: i = i >= 0 && i + 1 < n ? i + 1 : NotAChild; break;
            case NAVDIR_PREVIOUS: case NAVDIR_UP: case NAVDIR_LEFT: i = i > 0 ? i - 1 : NotAChild; break;
            default: return E_INVALIDARG;
        }
        if (i < 0)
            return S_FALSE;
        pvarEndUpAt->vt = VT_I4;
        pvarEndUpAt->lVal = i + 1;
        return S_OK;
    }

    STDMETHODIMP accHitTest(long xLeft, long yTop, VARIANT *pvarChild) override
    {
        POINT pt = { xLeft, yTop };
        RECT rc;
        int i;

        pvarChild->vt = VT_EMPTY;
        if (!Alive())
            return RPC_E_DISCONNECTED;
        ::GetWindowRect(m_hwnd, &rc);
        if (!PtInRect(&rc, pt))
            return S_FALSE;
        i = m_pPanel->ItemFromScreen(pt);
        pvarChild->vt = VT_I4;
        pvarChild->lVal = i >= 0 ? i + 1 : CHILDID_SELF;
        return S_OK;
    }

    STDMETHODIMP accDoDefaultAction(VARIANT varChild) override
    {
        int i = Child(varChild);

        if (i < 0)
            return i == SelfChild ? DISP_E_MEMBERNOTFOUND : E_INVALIDARG;
        m_pPanel->ItemDefaultAction((UINT)i);
        return S_OK;
    }

    STDMETHODIMP put_accName(VARIANT, BSTR) override { return E_NOTIMPL; }

    STDMETHODIMP put_accValue(VARIANT varChild, BSTR szValue) override
    {
        int i = Child(varChild);

        if (i < 0 || !szValue)
            return E_INVALIDARG;
        return m_pPanel->ItemSetValue((UINT)i, _wtoi(szValue)) ? S_OK : E_NOTIMPL;
    }

private:
    static constexpr int SelfChild = -1;
    static constexpr int NotAChild = -2;

    LONG m_cRef;
    Panel *m_pPanel;
    HWND m_hwnd;

    /* The object can outlive the panel; only the live panel that owns the window is used */
    BOOL Alive() const
    {
        return FromWindow(m_hwnd) == m_pPanel;
    }

    /* Child ids are 1-based item indexes; CHILDID_SELF is the panel */
    int Child(const VARIANT &var) const
    {
        if (!Alive() || var.vt != VT_I4)
            return NotAChild;
        if (var.lVal == CHILDID_SELF)
            return SelfChild;
        if (var.lVal < 1 || (UINT)var.lVal > m_pPanel->ItemCount())
            return NotAChild;
        return (int)var.lVal - 1;
    }
};

LRESULT
AccessibleObject(Panel *pPanel, WPARAM wParam, LPARAM lParam)
{
    PanelAccessible *pAccessible = new PanelAccessible(pPanel);
    LRESULT lResult;

    if (!pAccessible)
        return 0;
    lResult = LresultFromObject(IID_IAccessible, wParam, static_cast<IAccessible *>(pAccessible));
    pAccessible->Release();
    return lResult;
}

}
