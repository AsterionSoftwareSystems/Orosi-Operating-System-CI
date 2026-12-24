/*
 * PROJECT:     Orosi Explorer
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Windows 11 style Start menu host (StartMenuStyle 1)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <commctrl.h>
#include <oleacc.h>
#include <shellframe.h>
#include "appsindex.h"

/* Geometry at 96 dpi, measured on Windows 11 */
enum
{
    SM3_WIDTH = 642,            /* with the 1 px border */
    SM3_HEIGHT = 670,
    SM3_GAP = 12,               /* menu bottom to taskbar top */
    SM3_RADIUS = 8,
    SM3_SEARCH_X = 33,
    SM3_SEARCH_Y = 34,
    SM3_SEARCH_W = 573,
    SM3_SEARCH_H = 30,
    SM3_SEARCH_GLYPH_X = 22,    /* from the pill's left edge */
    SM3_SEARCH_TEXT_X = 43,
    SM3_HEADER_X = 64,
    SM3_PINNED_Y = 111,         /* top of the header text */
    SM3_ALLAPPS_X = 498,
    SM3_ALLAPPS_Y = 106,
    SM3_ALLAPPS_W = 77,
    SM3_ALLAPPS_H = 22,
    SM3_RECOMMENDED_Y = 431,
    SM3_MORE_X = 512,           /* "More >" button on the Recommended header line */
    SM3_MORE_Y = 426,
    SM3_MORE_W = 63,
    SM3_MORE_H = 22,
    SM3_SEPARATOR_Y = 605,
    SM3_BOTTOM_Y = 606,         /* bottom bar, 62 tall, to the border */
    SM3_AVATAR_X = 64,
    SM3_AVATAR_Y = 621,
    SM3_AVATAR_D = 30,
    SM3_NAME_X = 108,
    SM3_POWER_X = 560,          /* 16x16 glyph */
    SM3_POWER_Y = 629,
    SM3_POWER_D = 16,
    SM3_EDGE_MARGIN = 12,
    SM3_PLACE_W = 40,           /* folder buttons left of the power button */

    /* Recommended items: two columns of three */
    SM3_REC_X = 32,
    SM3_REC_Y = 455,
    SM3_REC_W = 289,
    SM3_REC_H = 48,
    SM3_REC_MAX = 6,
    SM3_RECENT_OPEN_MAX = 30,
    SM3_REC_APP_DAYS = 7,
    SM3_MOST_MAX = 6,
    SM3_HOT_PAD = 12,           /* hover rectangle around the bottom bar glyphs */
    SM3_SLIDE = 24,
    SM3_ORIGIN_DIV = 6,
    SM3_ANIM_MS = 200,
    SM3_TIMER_ANIM = 1,
    SM3_IDC_SEARCH = 1000,

    /* Pinned grid: 6 x 3 cells per page, icon above a two-line label */
    SM3_GRID_X = 32,
    SM3_GRID_Y = 141,           /* the icon row of the reference starts 12 px lower */
    SM3_GRID_COLS = 6,
    SM3_GRID_ROWS = 3,
    SM3_CELL_W = 96,
    SM3_CELL_H = 84,
    SM3_CELL_RADIUS = 4,
    SM3_CELL_ICON = 32,
    SM3_CELL_ICON_Y = 12,
    SM3_CELL_LABEL_Y = 52,      /* two lines, 17 px apart, end inside the cell */
    SM3_CELL_LABEL_H = 32,
    SM3_DOTS_X = 623,           /* page dots, a column centred on the grid height */
    SM3_DOT_D = 4,
    SM3_DOT_ACTIVE_D = 6,
    SM3_DOT_GAP = 12,

    /* All apps page: the list fills the grid and Recommended area */
    SM3_LIST_Y = 141,
    SM3_LIST_X = 52,            /* hover fill; icons and headers start 12 px further in */
    SM3_LIST_RIGHT = 590,
    SM3_ROW_H = 36,
    SM3_ROW_ICON = 24,
    SM3_ROW_INDENT = 24,        /* children of an open folder */
    SM3_SCROLL_X = 606,
    SM3_SCROLL_W = 3,
    SM3_JUMP_COLS = 4,
    SM3_JUMP_W = 96,
    SM3_JUMP_H = 56,
    SM3_JUMP_CELLS = 28         /* &, #, A-Z */
};

#define WM_SM3_APPSCHANGED (WM_APP + 0x31)

enum SM3ROWKIND { SM3R_HEADER, SM3R_TITLE, SM3R_APP, SM3R_FOLDER, SM3R_CHILD };

/* One line of the All apps list; pEntry lives as long as the host's snapshot */
struct SM3ROW
{
    int Kind;
    WCHAR Group;
    APPSINDEX_ENTRY *pEntry;
};

static WCHAR
SM3JumpGroup(int iCell)
{
    if (iCell == 0)
        return APPSINDEX_GROUP_SYMBOL;
    if (iCell == 1)
        return APPSINDEX_GROUP_DIGIT;
    return (WCHAR)(L'A' + iCell - 2);
}

enum SM3ANIMPHASE { SM3A_NONE, SM3A_OPEN, SM3A_CLOSE };
enum SM3HOT
{
    SM3H_NONE, SM3H_ALLAPPS, SM3H_MORE, SM3H_POWER, SM3H_USER, SM3H_BACK,
    SM3H_PLACE0 = 20,       /* + shown folder button */
    SM3H_REC0 = 40,         /* + recommended item */
    SM3H_PIN0 = 100,        /* + visible pin index */
    SM3H_JUMP0 = 5000,      /* + jump grid cell */
    SM3H_ROW0 = 10000,      /* + All apps row */
    SM3H_RES0 = 20000       /* + search result index */
};

static inline BOOL SM3IsPlaceHit(int iHit) { return iHit >= SM3H_PLACE0 && iHit < SM3H_REC0; }
static inline BOOL SM3IsRecHit(int iHit) { return iHit >= SM3H_REC0 && iHit < SM3H_PIN0; }
static inline BOOL SM3IsPinHit(int iHit) { return iHit >= SM3H_PIN0 && iHit < SM3H_JUMP0; }
static inline BOOL SM3IsJumpHit(int iHit) { return iHit >= SM3H_JUMP0 && iHit < SM3H_ROW0; }
static inline BOOL SM3IsRowHit(int iHit) { return iHit >= SM3H_ROW0 && iHit < SM3H_RES0; }

/* Search results: at most this many, the best match drawn large on top */
enum { SM3_RESULTS_MAX = 18, SM3_RES_ROW_H = 36, SM3_RES_BEST_H = 64, SM3_RES_HEADER_H = 30 };


/* Keyboard focus zones, in Tab order */
enum SM3FOCUS { SM3F_SEARCH, SM3F_PINS, SM3F_ALLAPPS, SM3F_MORE, SM3F_REC, SM3F_USER, SM3F_PLACES, SM3F_POWER, SM3F_LIST };

/* The pinned list a new profile starts with, in grid order */
static const START_PIN_DEFAULT g_StartPinDefaults[] =
{
    { L"%SystemRoot%\\explorer.exe", IDS_SM3_PIN_EXPLORER },
    { L"%SystemRoot%\\ImmersiveControlPanel\\systemsettings.exe", IDS_SM3_PIN_SETTINGS },
    { L"%SystemRoot%\\system32\\control.exe", IDS_SM3_PIN_CONTROL },
    { L"%SystemRoot%\\system32\\notepad.exe", IDS_SM3_PIN_NOTEPAD },
    { L"%SystemRoot%\\system32\\calc.exe", IDS_SM3_PIN_CALC },
    { L"%SystemRoot%\\system32\\mspaint.exe", IDS_SM3_PIN_PAINT },
    { L"%SystemRoot%\\system32\\wordpad.exe", IDS_SM3_PIN_WORDPAD },
    { L"%SystemRoot%\\system32\\cmd.exe", IDS_SM3_PIN_CMD },
    { L"%SystemRoot%\\system32\\taskmgr.exe", IDS_SM3_PIN_TASKMGR },
    { L"%SystemRoot%\\system32\\orosi_platform\\mplay32.exe", IDS_SM3_PIN_MPLAY },
};

/* One pinned program: its shortcut in the Start pinned list and what the cell shows */
struct SM3PIN
{
    WCHAR szShortcut[MAX_PATH];
    WCHAR szName[MAX_PATH];
    HICON hIcon;
};

/* One Recommended line: a recently added app or a recently opened file */
struct SM3REC
{
    CStringW Path;
    CStringW Name;
    CStringW Detail;
    CStringW IconPath;      /* set for a network target: icon by name, the share is not touched */
    ULONGLONG Time;
    HICON hIcon;
};

struct SM3RECENTFILE
{
    CStringW Name;
    FILETIME Written;
};

struct SM3PLACEINFO
{
    LPCWSTR Glyph;
    UINT idsName;
};

static const SM3PLACEINFO g_SM3Places[SMPLACE_COUNT] =
{
    { L"settings_20_regular", IDS_SM3_PIN_SETTINGS },
    { L"folder_open_20_regular", IDS_SM3_PIN_EXPLORER },
    { L"document_20_regular", IDS_SM3_DOCUMENTS },
    { L"arrow_download_20_regular", IDS_SM3_DOWNLOADS },
    { L"music_note_2_20_regular", IDS_SM3_MUSIC },
    { L"image_20_regular", IDS_SM3_PICTURES },
    { L"video_20_regular", IDS_SM3_VIDEOS },
    { L"globe_20_regular", IDS_SM3_NETWORK },
    { L"person_20_regular", IDS_SM3_PERSONAL },
};

struct SM3PALETTE
{
    COLORREF Border, MenuBg, BottomBg, Sep;
    COLORREF SearchFill, SearchBorder, ButtonFill, ButtonBorder;
    COLORREF Text, Cue, Accent, HotFill, AvatarBg, AvatarFg;
    COLORREF CellHover, CellPressed, Dot;    /* pinned grid */
};

/* Colours from the reference light and dark captures */
static const SM3PALETTE g_SM3PalLight =
{
    RGB(190, 190, 190), RGB(242, 242, 242), RGB(238, 238, 238), RGB(224, 224, 224),
    RGB(255, 255, 255), RGB(228, 228, 228), RGB(255, 255, 255), RGB(228, 228, 228),
    RGB( 26,  26,  26), RGB( 96,  96,  96), RGB(  0, 103, 192), RGB(229, 229, 229),
    RGB(204, 204, 204), RGB(255, 255, 255),
    RGB(251, 251, 251), RGB(249, 249, 249), RGB(134, 134, 134)
};
static const SM3PALETTE g_SM3PalDark =
{
    RGB( 64,  64,  64), RGB( 36,  36,  36), RGB( 28,  28,  28), RGB( 25,  25,  25),
    RGB( 32,  32,  32), RGB( 51,  51,  51), RGB( 49,  49,  49), RGB( 58,  58,  58),
    RGB(255, 255, 255), RGB(160, 160, 160), RGB( 76, 160, 232), RGB( 48,  48,  48),
    RGB( 96,  96,  96), RGB(255, 255, 255),
    RGB( 49,  49,  49), RGB( 45,  45,  45), RGB(155, 155, 155)
};
static SM3PALETTE g_SM3Pal = g_SM3PalLight;
static HBRUSH g_SM3EditBrush = NULL;

static VOID
SM3ClassicPalette(SM3PALETTE *pPal)
{
    pPal->Border = GetSysColor(COLOR_3DDKSHADOW);
    pPal->MenuBg = GetSysColor(COLOR_MENU);
    pPal->BottomBg = GetSysColor(COLOR_3DFACE);
    pPal->Sep = GetSysColor(COLOR_3DSHADOW);
    pPal->SearchFill = GetSysColor(COLOR_WINDOW);
    pPal->SearchBorder = GetSysColor(COLOR_3DSHADOW);
    pPal->ButtonFill = GetSysColor(COLOR_3DFACE);
    pPal->ButtonBorder = GetSysColor(COLOR_3DSHADOW);
    pPal->Text = GetSysColor(COLOR_MENUTEXT);
    pPal->Cue = GetSysColor(COLOR_GRAYTEXT);
    pPal->Accent = GetSysColor(COLOR_HIGHLIGHT);
    pPal->HotFill = GetSysColor(COLOR_3DLIGHT);
    pPal->AvatarBg = GetSysColor(COLOR_3DSHADOW);
    pPal->AvatarFg = GetSysColor(COLOR_3DFACE);
    pPal->CellHover = GetSysColor(COLOR_3DLIGHT);
    pPal->CellPressed = GetSysColor(COLOR_3DSHADOW);
    pPal->Dot = GetSysColor(COLOR_GRAYTEXT);
}

/* Same choice as the Orosi menu: the taskbar material decides, else the colour scheme */
static VOID
SM3SelectPalette(VOID)
{
    COLORREF crTaskbar;
    HIGHCONTRASTW hc = { sizeof(hc) };
    BOOL bHighContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
                         (hc.dwFlags & HCF_HIGHCONTRASTON);

    if (bHighContrast)
    {
        /* High Contrast: only system colours, with text-coloured borders */
        SM3ClassicPalette(&g_SM3Pal);
        g_SM3Pal.Border = g_SM3Pal.Sep = g_SM3Pal.SearchBorder = g_SM3Pal.ButtonBorder = GetSysColor(COLOR_WINDOWTEXT);
        g_SM3Pal.MenuBg = g_SM3Pal.BottomBg = GetSysColor(COLOR_WINDOW);
        g_SM3Pal.Text = g_SM3Pal.Cue = GetSysColor(COLOR_WINDOWTEXT);
    }
    else if (IsAppThemed())
    {
        g_SM3Pal = (DwmSettingsReadColorScheme() == DWM_COLOR_SCHEME_DARK) ? g_SM3PalDark : g_SM3PalLight;
        if (ShellGetTaskbarMaterial(&crTaskbar))
            g_SM3Pal = ShellColorIsLight(crTaskbar) ? g_SM3PalLight : g_SM3PalDark;
    }
    else
    {
        SM3ClassicPalette(&g_SM3Pal);
    }

    if (g_SM3EditBrush)
        DeleteObject(g_SM3EditBrush);
    g_SM3EditBrush = CreateSolidBrush(g_SM3Pal.SearchFill);
}

/* The Start menu animates only while client-area animations are on */
static BOOL
SM3AnimationsOn(VOID)
{
    BOOL bOn = TRUE;
    if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &bOn, 0))
        bOn = TRUE;
    return bOn;
}

static double
SM3EaseOut(double t)
{
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    double u = 1.0 - t;
    return 1.0 - u * u * u;
}

static double
SM3EaseIn(double t)
{
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    return t * t * t;
}


/* oleacc is loaded when a client first asks, so the menu does not depend on it at start */
static HRESULT
SM3AccWindow(HWND hwnd, IAccessible **ppStd)
{
    typedef HRESULT (WINAPI *PFN)(HWND, LONG, REFIID, void **);
    HMODULE hMod = LoadLibraryW(L"oleacc.dll");
    PFN pfn = hMod ? (PFN)GetProcAddress(hMod, "CreateStdAccessibleObject") : NULL;

    return pfn ? pfn(hwnd, OBJID_CLIENT, IID_IAccessible, (void **)ppStd) : E_FAIL;
}

static LRESULT
SM3AccLresult(WPARAM wParam, IAccessible *pAcc)
{
    typedef LRESULT (WINAPI *PFN)(REFIID, WPARAM, LPUNKNOWN);
    HMODULE hMod = LoadLibraryW(L"oleacc.dll");
    PFN pfn = hMod ? (PFN)GetProcAddress(hMod, "LresultFromObject") : NULL;

    return pfn ? pfn(IID_IAccessible, wParam, pAcc) : 0;
}

/* MSAA for the Win11-style menu: its cells are painted, so each visible item is
   exposed as a simple child (1-based) of the client object */
struct SM3ACCITEM
{
    CStringW Name;
    RECT rc;
    LONG Role;
    BOOL bFocus;
    BOOL bHot;
};

static BOOL SM3AccItems(HWND hwnd, CAtlArray<SM3ACCITEM> &Items);
static VOID SM3AccPress(HWND hwnd, const RECT *prc);
static HRESULT SM3AccWindow(HWND hwnd, IAccessible **ppStd);

class CSM3Acc : public IAccessible
{
    LONG m_ref;
    HWND m_hwnd;
    IAccessible *m_pStd;

    BOOL Get(CAtlArray<SM3ACCITEM> &Items, const VARIANT &v, SM3ACCITEM **ppItem, BOOL *pbSelf)
    {
        *ppItem = NULL;
        *pbSelf = FALSE;
        if (v.vt != VT_I4 || !SM3AccItems(m_hwnd, Items))
            return FALSE;
        if (v.lVal == CHILDID_SELF)
        {
            *pbSelf = TRUE;
            return TRUE;
        }
        if (v.lVal < 1 || (SIZE_T)v.lVal > Items.GetCount())
            return FALSE;
        *ppItem = &Items[v.lVal - 1];
        return TRUE;
    }

public:
    CSM3Acc(HWND hwnd, IAccessible *pStd) : m_ref(1), m_hwnd(hwnd), m_pStd(pStd) {}
    virtual ~CSM3Acc() { if (m_pStd) m_pStd->Release(); }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDispatch) || IsEqualIID(riid, IID_IAccessible))
        {
            *ppv = static_cast<IAccessible *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release()
    {
        LONG r = InterlockedDecrement(&m_ref);
        if (!r)
            delete this;
        return r;
    }

    STDMETHODIMP GetTypeInfoCount(UINT *p) { return m_pStd->GetTypeInfoCount(p); }
    STDMETHODIMP GetTypeInfo(UINT i, LCID l, ITypeInfo **pp) { return m_pStd->GetTypeInfo(i, l, pp); }
    STDMETHODIMP GetIDsOfNames(REFIID r, LPOLESTR *n, UINT c, LCID l, DISPID *d) { return m_pStd->GetIDsOfNames(r, n, c, l, d); }
    STDMETHODIMP Invoke(DISPID d, REFIID r, LCID l, WORD f, DISPPARAMS *p, VARIANT *v, EXCEPINFO *e, UINT *a)
    {
        /* The dispatch IDs are IAccessible's own, so the vtable path above answers them */
        return m_pStd->Invoke(d, r, l, f, p, v, e, a);
    }

    STDMETHODIMP get_accParent(IDispatch **pp) { return m_pStd->get_accParent(pp); }
    STDMETHODIMP get_accChildCount(LONG *pc)
    {
        CAtlArray<SM3ACCITEM> Items;
        *pc = SM3AccItems(m_hwnd, Items) ? (LONG)Items.GetCount() : 0;
        return S_OK;
    }
    STDMETHODIMP get_accChild(VARIANT v, IDispatch **pp)
    {
        *pp = NULL;
        return S_FALSE;
    }
    STDMETHODIMP get_accName(VARIANT v, BSTR *pb)
    {
        CAtlArray<SM3ACCITEM> Items;
        SM3ACCITEM *pItem;
        BOOL bSelf;

        *pb = NULL;
        if (!Get(Items, v, &pItem, &bSelf))
            return E_INVALIDARG;
        if (bSelf)
            return m_pStd->get_accName(v, pb);
        *pb = SysAllocString(pItem->Name);
        return *pb ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP get_accValue(VARIANT v, BSTR *pb) { *pb = NULL; return S_FALSE; }
    STDMETHODIMP get_accDescription(VARIANT v, BSTR *pb) { *pb = NULL; return S_FALSE; }
    STDMETHODIMP get_accRole(VARIANT v, VARIANT *pv)
    {
        CAtlArray<SM3ACCITEM> Items;
        SM3ACCITEM *pItem;
        BOOL bSelf;

        VariantInit(pv);
        if (!Get(Items, v, &pItem, &bSelf))
            return E_INVALIDARG;
        if (bSelf)
            return m_pStd->get_accRole(v, pv);
        pv->vt = VT_I4;
        pv->lVal = pItem->Role;
        return S_OK;
    }
    STDMETHODIMP get_accState(VARIANT v, VARIANT *pv)
    {
        CAtlArray<SM3ACCITEM> Items;
        SM3ACCITEM *pItem;
        BOOL bSelf;

        VariantInit(pv);
        if (!Get(Items, v, &pItem, &bSelf))
            return E_INVALIDARG;
        if (bSelf)
            return m_pStd->get_accState(v, pv);
        pv->vt = VT_I4;
        pv->lVal = STATE_SYSTEM_FOCUSABLE | (pItem->bFocus ? STATE_SYSTEM_FOCUSED : 0) |
                   (pItem->bHot ? STATE_SYSTEM_HOTTRACKED : 0);
        return S_OK;
    }
    STDMETHODIMP get_accHelp(VARIANT v, BSTR *pb) { *pb = NULL; return S_FALSE; }
    STDMETHODIMP get_accHelpTopic(BSTR *pf, VARIANT v, LONG *pi) { *pf = NULL; *pi = 0; return S_FALSE; }
    STDMETHODIMP get_accKeyboardShortcut(VARIANT v, BSTR *pb) { *pb = NULL; return S_FALSE; }
    STDMETHODIMP get_accFocus(VARIANT *pv)
    {
        CAtlArray<SM3ACCITEM> Items;

        VariantInit(pv);
        if (SM3AccItems(m_hwnd, Items))
        {
            for (SIZE_T i = 0; i < Items.GetCount(); i++)
            {
                if (Items[i].bFocus)
                {
                    pv->vt = VT_I4;
                    pv->lVal = (LONG)i + 1;
                    return S_OK;
                }
            }
        }
        pv->vt = VT_I4;
        pv->lVal = CHILDID_SELF;
        return S_OK;
    }
    STDMETHODIMP get_accSelection(VARIANT *pv) { VariantInit(pv); return S_FALSE; }
    STDMETHODIMP get_accDefaultAction(VARIANT v, BSTR *pb)
    {
        CAtlArray<SM3ACCITEM> Items;
        SM3ACCITEM *pItem;
        BOOL bSelf;

        *pb = NULL;
        if (!Get(Items, v, &pItem, &bSelf))
            return E_INVALIDARG;
        if (bSelf)
            return S_FALSE;
        *pb = SysAllocString(L"Press");
        return *pb ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP accSelect(LONG f, VARIANT v) { return S_FALSE; }
    STDMETHODIMP accLocation(LONG *px, LONG *py, LONG *pcx, LONG *pcy, VARIANT v)
    {
        CAtlArray<SM3ACCITEM> Items;
        SM3ACCITEM *pItem;
        BOOL bSelf;
        RECT rc;
        POINT pt;

        *px = *py = *pcx = *pcy = 0;
        if (!Get(Items, v, &pItem, &bSelf))
            return E_INVALIDARG;
        if (bSelf)
            return m_pStd->accLocation(px, py, pcx, pcy, v);
        rc = pItem->rc;
        pt.x = rc.left;
        pt.y = rc.top;
        ClientToScreen(m_hwnd, &pt);
        *px = pt.x;
        *py = pt.y;
        *pcx = rc.right - rc.left;
        *pcy = rc.bottom - rc.top;
        return S_OK;
    }
    STDMETHODIMP accNavigate(LONG dir, VARIANT vStart, VARIANT *pv)
    {
        CAtlArray<SM3ACCITEM> Items;
        SM3ACCITEM *pItem;
        BOOL bSelf;
        LONG n, id;

        VariantInit(pv);
        if (!Get(Items, vStart, &pItem, &bSelf))
            return E_INVALIDARG;
        n = (LONG)Items.GetCount();
        id = bSelf ? 0 : vStart.lVal;
        switch (dir)
        {
            case NAVDIR_FIRSTCHILD: id = bSelf ? 1 : 0; break;
            case NAVDIR_LASTCHILD:  id = bSelf ? n : 0; break;
            case NAVDIR_NEXT:       id = bSelf ? 0 : id + 1; break;
            case NAVDIR_PREVIOUS:   id = bSelf ? 0 : id - 1; break;
            default: return S_FALSE;
        }
        if (id < 1 || id > n)
            return S_FALSE;
        pv->vt = VT_I4;
        pv->lVal = id;
        return S_OK;
    }
    STDMETHODIMP accHitTest(LONG x, LONG y, VARIANT *pv)
    {
        CAtlArray<SM3ACCITEM> Items;
        POINT pt = { x, y };
        RECT rc;

        VariantInit(pv);
        ScreenToClient(m_hwnd, &pt);
        GetClientRect(m_hwnd, &rc);
        if (!PtInRect(&rc, pt))
            return S_FALSE;
        pv->vt = VT_I4;
        pv->lVal = CHILDID_SELF;
        if (SM3AccItems(m_hwnd, Items))
        {
            for (SIZE_T i = 0; i < Items.GetCount(); i++)
            {
                if (PtInRect(&Items[i].rc, pt))
                {
                    pv->lVal = (LONG)i + 1;
                    break;
                }
            }
        }
        return S_OK;
    }
    STDMETHODIMP accDoDefaultAction(VARIANT v)
    {
        CAtlArray<SM3ACCITEM> Items;
        SM3ACCITEM *pItem;
        BOOL bSelf;

        if (!Get(Items, v, &pItem, &bSelf) || bSelf)
            return E_INVALIDARG;
        SM3AccPress(m_hwnd, &pItem->rc);
        return S_OK;
    }
    STDMETHODIMP put_accName(VARIANT v, BSTR s) { return E_NOTIMPL; }
    STDMETHODIMP put_accValue(VARIANT v, BSTR s) { return E_NOTIMPL; }
};

typedef CWinTraits<WS_POPUP | WS_CLIPCHILDREN,
                   WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED> CStartMenu3Traits;

class CStartMenu3Wnd;
static VOID StartMenu3DestroyInstance(CStartMenu3Wnd *pMenu);
static VOID StartMenu3FinalRelease(CStartMenu3Wnd *pMenu);

class CStartMenu3Wnd :
    public CWindowImpl<CStartMenu3Wnd, CWindow, CStartMenu3Traits>
{
public:
    DECLARE_WND_CLASS_EX(L"StartMenu3", CS_DROPSHADOW, COLOR_WINDOW)

    ITrayWindow *m_Tray;
    HWND m_hwndTray;
    HWND m_hwndEdit;
    HFONT m_hFontText;      /* search cue, user name */
    HFONT m_hFontHeader;    /* Pinned, Recommended */
    HFONT m_hFontSmall;     /* All apps */
    int m_iDpi;
    SIZE m_size;

    RECT m_rcSearch, m_rcAllApps, m_rcMore, m_rcPower, m_rcUser, m_rcName;
    BOOL m_bClamped;            /* the monitor is too short for the full menu: no Recommended */
    int m_iHot;
    int m_iPressed;
    BOOL m_bTracking;
    BOOL m_bInMenu;
    BOOL m_bDestroyPending;
    BOOL m_bDeleteOnFinal;

    int m_AnimPhase;
    ULONGLONG m_AnimT0;
    ULONGLONG m_LastDismiss;
    POINT m_ptFinal;
    int m_dxSlide, m_dySlide;
    BOOL m_bAnimate;
    UINT m_uPosition;
    WCHAR m_szUser[128];

    CAtlArray<SM3PIN> m_Pins;   /* the Start pinned list, in list order */
    SMSTARTOPTIONS m_Opt;       /* read at each open */
    CAtlArray<SM3REC> m_Rec;
    int m_iRecSel;
    int m_Places[SMPLACE_COUNT];    /* the shown folder buttons, left to right */
    int m_cPlaces;
    int m_iPlaceSel;
    BOOL m_bFrame;              /* shellframe started for the glyphs */
    int m_iPage;
    RECT m_rcGrid;
    int m_iFocus;               /* SM3FOCUS zone the keyboard is in */
    int m_iSel;                 /* visible pin index while the grid has focus */
    CStartMenuSearch m_Search;
    CAtlArray<SIZE_T> m_Results;    /* search item indexes, best match first */
    CAtlArray<RECT> m_ResRects;     /* row of each result that fits the menu */
    BOOL m_bSearch;                 /* the search box has text: results replace the pinned view */
    BOOL m_bIndexFresh;
    int m_iResSel;
    CComPtr<IContextMenu2> m_ContextMenu2;  /* the pin's shell menu while it is up */
    CComPtr<IContextMenu3> m_ContextMenu3;

    /* All apps page (the list comes from the index, built off the UI thread) */
    CAppsIndex m_Apps;
    CAppsSnapshot *m_pApps;     /* backs m_Rows */
    CAtlArray<SM3ROW> m_Rows;
    CAtlArray<CStringW> m_Expanded;     /* open folders, by path */
    BOOL m_bAllApps;
    BOOL m_bJump;
    int m_iScroll;              /* pixels */
    int m_iRowSel;
    int m_iJumpSel;
    RECT m_rcList;
    HIMAGELIST m_himlLarge;

    CStartMenu3Wnd() :
        m_Tray(NULL), m_hwndTray(NULL), m_hwndEdit(NULL),
        m_hFontText(NULL), m_hFontHeader(NULL), m_hFontSmall(NULL),
        m_iDpi(96), m_bClamped(FALSE), m_iHot(SM3H_NONE), m_iPressed(SM3H_NONE),
        m_bTracking(FALSE), m_bInMenu(FALSE), m_bDestroyPending(FALSE), m_bDeleteOnFinal(FALSE),
        m_AnimPhase(SM3A_NONE), m_AnimT0(0), m_LastDismiss(0),
        m_dxSlide(0), m_dySlide(0), m_bAnimate(TRUE), m_uPosition(ABE_BOTTOM),
        m_iRecSel(0), m_cPlaces(0), m_iPlaceSel(0), m_bFrame(FALSE), m_iPage(0),
        m_iFocus(SM3F_SEARCH), m_iSel(-1), m_bSearch(FALSE), m_bIndexFresh(FALSE), m_iResSel(-1),
        m_pApps(NULL), m_bAllApps(FALSE), m_bJump(FALSE), m_iScroll(0), m_iRowSel(-1), m_iJumpSel(0),
        m_himlLarge(NULL)
    {
        ZeroMemory(&m_Opt, sizeof(m_Opt));
        ZeroMemory(&m_rcList, sizeof(m_rcList));
        ZeroMemory(&m_rcGrid, sizeof(m_rcGrid));
        ZeroMemory(&m_size, sizeof(m_size));
        ZeroMemory(&m_ptFinal, sizeof(m_ptFinal));
        ZeroMemory(&m_rcSearch, sizeof(m_rcSearch));
        ZeroMemory(&m_rcAllApps, sizeof(m_rcAllApps));
        ZeroMemory(&m_rcMore, sizeof(m_rcMore));
        ZeroMemory(&m_rcPower, sizeof(m_rcPower));
        ZeroMemory(&m_rcUser, sizeof(m_rcUser));
        ZeroMemory(&m_rcName, sizeof(m_rcName));
        m_szUser[0] = UNICODE_NULL;
    }

    int Sc(int v) const { return MulDiv(v, m_iDpi, 96); }
    int MenuW() const { return Sc(SM3_WIDTH); }
    int MenuH() const { return Sc(SM3_HEIGHT); }

    BOOL Init(ITrayWindow *pTray, HWND hwndTray)
    {
        m_Tray = pTray;
        m_hwndTray = hwndTray;
        return Create(hwndTray, CWindow::rcDefault, NULL) != NULL;
    }

    VOID Term()
    {
        /* OnFinalMessage deletes this object from inside the destroy when no
           frame of the window is on the stack, so the ATL member, which still
           clears m_hWnd afterwards, must not be used: destroy the raw handle
           and touch nothing of the object after the call */
        HWND hwnd = m_hWnd;
        if (hwnd && ::IsWindow(hwnd))
            ::DestroyWindow(hwnd);
    }

    /* A live style switch can tear the host down from inside a popup menu's
       modal loop: end the menu and let the caller finish the destruction */
    BOOL DeferDestroy()
    {
        if (!m_bInMenu)
            return FALSE;
        m_bDestroyPending = TRUE;
        EndMenu();
        return TRUE;
    }

    /* ATL calls this once the outermost message frame of the window has
       unwound, so the object can be freed here and nowhere earlier */
    virtual void OnFinalMessage(HWND) override
    {
        if (m_bDeleteOnFinal)
            StartMenu3FinalRelease(this);
    }

    BOOL IsMenuVisible()
    {
        return IsWindow() && IsWindowVisible() && m_AnimPhase != SM3A_CLOSE;
    }

    VOID BuildFonts()
    {
        NONCLIENTMETRICSW ncm;
        LOGFONTW lf;

        ncm.cbSize = sizeof(ncm);
        ZeroMemory(&lf, sizeof(lf));
        if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
            lf = ncm.lfMenuFont;

        StringCchCopyW(lf.lfFaceName, _countof(lf.lfFaceName), L"Segoe UI");
        lf.lfItalic = FALSE;
        lf.lfQuality = ANTIALIASED_QUALITY;

        lf.lfHeight = -Sc(14);
        lf.lfWeight = FW_NORMAL;
        m_hFontText = CreateFontIndirectW(&lf);

        lf.lfWeight = FW_SEMIBOLD;
        m_hFontHeader = CreateFontIndirectW(&lf);

        lf.lfHeight = -Sc(12);
        lf.lfWeight = FW_NORMAL;
        m_hFontSmall = CreateFontIndirectW(&lf);
    }

    VOID DestroyFonts()
    {
        if (m_hFontText) { DeleteObject(m_hFontText); m_hFontText = NULL; }
        if (m_hFontHeader) { DeleteObject(m_hFontHeader); m_hFontHeader = NULL; }
        if (m_hFontSmall) { DeleteObject(m_hFontSmall); m_hFontSmall = NULL; }
    }

    /* Rounded corners: a layered window with LWA_ALPHA has no per pixel alpha */
    /* The window may be shorter than the design when the monitor is: the bottom
       bar and everything in it keep their distance from the bottom edge */
    int FromBottom(int yDesign) const { return m_size.cy - Sc(SM3_HEIGHT - yDesign); }

    VOID ApplyRegion()
    {
        int w = m_size.cx, h = m_size.cy;
        HRGN hrgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, Sc(SM3_RADIUS) * 2, Sc(SM3_RADIUS) * 2);
        /* The window owns the region only when the call succeeds */
        if (hrgn && !SetWindowRgn(hrgn, IsWindowVisible()))
            DeleteObject(hrgn);
    }

    /* The right edge stays; a longer translation grows the button to the left */
    VOID FitChevronButton(RECT &rc, UINT idsText)
    {
        HDC hdc = ::GetDC(m_hWnd);
        if (!hdc)
            return;
        HGDIOBJ hOld = SelectObject(hdc, m_hFontSmall);
        SM2Str Text(idsText);
        PCWSTR pszText = Text;
        SIZE size;
        if (GetTextExtentPoint32W(hdc, pszText, (int)wcslen(pszText), &size))
            rc.left = min(rc.left, rc.right - size.cx - Sc(34));
        SelectObject(hdc, hOld);
        ::ReleaseDC(m_hWnd, hdc);
    }

    VOID Layout()
    {
        SetRect(&m_rcSearch, Sc(SM3_SEARCH_X), Sc(SM3_SEARCH_Y),
                Sc(SM3_SEARCH_X + SM3_SEARCH_W), Sc(SM3_SEARCH_Y + SM3_SEARCH_H));
        SetRect(&m_rcAllApps, Sc(SM3_ALLAPPS_X), Sc(SM3_ALLAPPS_Y),
                Sc(SM3_ALLAPPS_X + SM3_ALLAPPS_W), Sc(SM3_ALLAPPS_Y + SM3_ALLAPPS_H));
        SetRect(&m_rcMore, Sc(SM3_MORE_X), Sc(SM3_MORE_Y),
                Sc(SM3_MORE_X + SM3_MORE_W), Sc(SM3_MORE_Y + SM3_MORE_H));
        FitChevronButton(m_rcAllApps, IDS_SM3_ALLAPPS);
        FitChevronButton(m_rcMore, IDS_SM3_MORE);
        SetRect(&m_rcPower, Sc(SM3_POWER_X - SM3_HOT_PAD), FromBottom(SM3_POWER_Y - SM3_HOT_PAD),
                Sc(SM3_POWER_X + SM3_POWER_D + SM3_HOT_PAD), FromBottom(SM3_POWER_Y + SM3_POWER_D + SM3_HOT_PAD));
        SetRect(&m_rcUser, Sc(SM3_AVATAR_X), FromBottom(SM3_AVATAR_Y),
                Sc(SM3_AVATAR_X + SM3_AVATAR_D), FromBottom(SM3_AVATAR_Y + SM3_AVATAR_D));
        SetRect(&m_rcName, Sc(SM3_NAME_X), FromBottom(SM3_AVATAR_Y),
                Sc(SM3_POWER_X - SM3_HOT_PAD - m_cPlaces * SM3_PLACE_W), FromBottom(SM3_AVATAR_Y + SM3_AVATAR_D));
        SetRect(&m_rcGrid, Sc(SM3_GRID_X), Sc(SM3_GRID_Y),
                Sc(SM3_GRID_X + SM3_GRID_COLS * SM3_CELL_W), Sc(SM3_GRID_Y + SM3_GRID_ROWS * SM3_CELL_H));
        /* A clamped menu cuts the grid at the bottom bar: nothing under the bar
           is hit or painted as a cell */
        if (m_rcGrid.bottom > FromBottom(SM3_SEPARATOR_Y))
            m_rcGrid.bottom = FromBottom(SM3_SEPARATOR_Y);
        SetRect(&m_rcList, Sc(SM3_LIST_X), Sc(SM3_LIST_Y), Sc(SM3_LIST_RIGHT), FromBottom(SM3_SEPARATOR_Y) - Sc(8));
        if (m_rcList.bottom < m_rcList.top)
            m_rcList.bottom = m_rcList.top;

        if (m_hwndEdit)
        {
            int cy = Sc(20);
            int y = (m_rcSearch.top + m_rcSearch.bottom - cy) / 2;
            ::SetWindowPos(m_hwndEdit, NULL,
                           m_rcSearch.left + Sc(SM3_SEARCH_TEXT_X), y,
                           m_rcSearch.right - Sc(14) - (m_rcSearch.left + Sc(SM3_SEARCH_TEXT_X)), cy,
                           SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    HRESULT Popup(const RECT *prcBtn, UINT uPos)
    {
        if (!IsWindow())
            return E_FAIL;
        if (IsMenuVisible())
            return S_FALSE;

        ULONGLONG now = GetTickCount64();
        if (now - m_LastDismiss < 300)
            return S_FALSE;

        m_uPosition = uPos;
        SM3SelectPalette();
        ReadOptions();

        MONITORINFO mi;
        mi.cbSize = sizeof(mi);
        POINT ptRef = { prcBtn->left, prcBtn->top };
        GetMonitorInfoW(MonitorFromPoint(ptRef, MONITOR_DEFAULTTONEAREST), &mi);

        int gap = Sc(SM3_GAP);

        /* A short monitor clamps the menu between the gap and the taskbar, as the
           reference does; the Recommended section is then left out */
        int w = MenuW(), h = MenuH();
        int hAvail = (uPos == ABE_BOTTOM || uPos == ABE_TOP)
                         ? (uPos == ABE_BOTTOM ? prcBtn->top - mi.rcMonitor.top : mi.rcMonitor.bottom - prcBtn->bottom) - 2 * gap
                         : mi.rcMonitor.bottom - mi.rcMonitor.top - 2 * gap;
        m_bClamped = hAvail < h;
        if (m_bClamped)
        {
            /* Never below the search pill plus the bottom bar */
            int hMin = Sc(SM3_SEARCH_Y + SM3_SEARCH_H + SM3_HEIGHT - SM3_BOTTOM_Y);
            h = hAvail > hMin ? hAvail : hMin;
        }
        m_size.cx = w;
        m_size.cy = h;
        ApplyRegion();
        int x, y;
        m_dxSlide = 0;
        m_dySlide = 0;
        switch (uPos)
        {
            case ABE_TOP:
                x = StartMenu_AnchorX(prcBtn, w, Sc(SM3_EDGE_MARGIN));
                y = prcBtn->bottom + gap;
                m_dySlide = -Sc(SM3_SLIDE);
                break;
            case ABE_LEFT:
                x = prcBtn->right + gap;
                y = prcBtn->top;
                m_dxSlide = -Sc(SM3_SLIDE);
                break;
            case ABE_RIGHT:
                x = prcBtn->left - gap - w;
                y = prcBtn->top;
                m_dxSlide = Sc(SM3_SLIDE);
                break;
            default:
                x = StartMenu_AnchorX(prcBtn, w, Sc(SM3_EDGE_MARGIN));
                y = prcBtn->top - gap - h;
                m_dySlide = Sc(SM3_SLIDE);
                break;
        }

        if (x + w > mi.rcMonitor.right) x = mi.rcMonitor.right - w;
        if (x < mi.rcMonitor.left) x = mi.rcMonitor.left;
        if (y + h > mi.rcMonitor.bottom) y = mi.rcMonitor.bottom - h;
        if (y < mi.rcMonitor.top) y = mi.rcMonitor.top;

        if (m_dySlide)
            m_dxSlide = ((prcBtn->left + prcBtn->right) / 2 - (x + w / 2)) / SM3_ORIGIN_DIV;
        else
            m_dySlide = ((prcBtn->top + prcBtn->bottom) / 2 - (y + h / 2)) / SM3_ORIGIN_DIV;

        m_bAnimate = SM3AnimationsOn();
        if (!m_bAnimate)
        {
            m_dxSlide = 0;
            m_dySlide = 0;
        }

        m_ptFinal.x = x;
        m_ptFinal.y = y;
        m_iHot = SM3H_NONE;
        m_iPressed = SM3H_NONE;
        m_bAllApps = FALSE;
        m_bJump = FALSE;

        Layout();
        m_bIndexFresh = FALSE;
        ::SetWindowTextW(m_hwndEdit, L"");
        ::ShowWindow(m_hwndEdit, SW_SHOW);

        m_AnimPhase = m_bAnimate ? SM3A_OPEN : SM3A_NONE;
        m_AnimT0 = 0;

        SetLayeredWindowAttributes(m_hWnd, 0, m_bAnimate ? 0 : 255, LWA_ALPHA);
        SetWindowPos(HWND_TOPMOST, x + m_dxSlide, y + m_dySlide, w, h,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        ::SetForegroundWindow(m_hWnd);
        ::SetFocus(m_hwndEdit);

        InvalidateRect(NULL, FALSE);
        if (m_bAnimate)
            SetTimer(SM3_TIMER_ANIM, 16, NULL);
        return S_OK;
    }

    VOID Hide()
    {
        if (!IsWindow() || !IsWindowVisible())
            return;
        if (m_AnimPhase == SM3A_CLOSE)
            return;

        Tray_OnStartMenuDismissed(m_Tray);

        if (!m_bAnimate)
        {
            KillTimer(SM3_TIMER_ANIM);
            FinishHide();
            return;
        }

        m_AnimPhase = SM3A_CLOSE;
        m_AnimT0 = GetTickCount64();
        SetTimer(SM3_TIMER_ANIM, 16, NULL);
    }

    VOID FinishHide()
    {
        m_AnimPhase = SM3A_NONE;
        ShowWindow(SW_HIDE);
        ::SetWindowTextW(m_hwndEdit, L"");
        m_iHot = SM3H_NONE;
        m_iPressed = SM3H_NONE;
        m_iFocus = SM3F_SEARCH;
        m_iSel = -1;
        m_bAllApps = FALSE;
        m_bJump = FALSE;
        m_iRowSel = -1;
        EndSearch();
    }

    /* ---- Settings > Personalization > Start -------------------------------------- */

    BOOL ShowRecommended() const
    {
        return !m_bClamped && (m_Opt.bRecentApps || m_Opt.bRecentFiles || m_Opt.bTips);
    }

    VOID ReadOptions()
    {
        StartMenu_ReadOptions(&m_Opt);
        m_cPlaces = 0;
        for (int p = 0; p < SMPLACE_COUNT; p++)
        {
            if (m_Opt.dwPlaces & (1 << p))
                m_Places[m_cPlaces++] = p;
        }
        m_iPlaceSel = 0;
        BuildRecommended();
    }

    RECT PlaceRect(int i) const
    {
        int x = SM3_POWER_X - SM3_HOT_PAD - (m_cPlaces - i) * SM3_PLACE_W;
        RECT rc = { Sc(x), FromBottom(SM3_POWER_Y - SM3_HOT_PAD),
                    Sc(x + SM3_PLACE_W), FromBottom(SM3_POWER_Y + SM3_POWER_D + SM3_HOT_PAD) };
        return rc;
    }

    RECT RecRect(int i) const
    {
        int x = SM3_REC_X + (i % 2) * SM3_REC_W, y = SM3_REC_Y + (i / 2) * SM3_REC_H;
        RECT rc = { Sc(x), Sc(y), Sc(x + SM3_REC_W), Sc(y + SM3_REC_H) };
        return rc;
    }

    int RecCount() const
    {
        return ShowRecommended() ? (int)m_Rec.GetCount() : 0;
    }

    VOID FreeRecommended()
    {
        for (SIZE_T i = 0; i < m_Rec.GetCount(); i++)
        {
            if (m_Rec[i].hIcon)
                DestroyIcon(m_Rec[i].hIcon);
        }
        m_Rec.SetCount(0);
    }

    /* Keeps m_Rec newest first and at most SM3_REC_MAX long */
    static VOID InsertRec(CAtlArray<SM3REC> &List, const SM3REC &Item)
    {
        SIZE_T i = 0;

        while (i < List.GetCount() && List[i].Time >= Item.Time)
            i++;
        if (i >= SM3_REC_MAX)
            return;
        if (List.GetCount() < SM3_REC_MAX)
            List.Add(SM3REC());
        for (SIZE_T j = List.GetCount() - 1; j > i; j--)
            List[j] = List[j - 1];
        List[i] = Item;
    }

    static VOID AddRecentApps(CAtlArray<SM3REC> &List, const CAtlArray<APPSINDEX_ENTRY *> &Entries,
                              ULONGLONG Since)
    {
        for (SIZE_T i = 0; i < Entries.GetCount(); i++)
        {
            const APPSINDEX_ENTRY *p = Entries[i];
            if (p->bFolder)
            {
                AddRecentApps(List, p->Children, Since);
                continue;
            }
            if (p->Created <= Since)
                continue;
            SM3REC Item;
            Item.Path = p->Path;
            Item.Name = p->Name;
            Item.Detail = SM2Str(IDS_SM3_RECENTLYADDED);
            Item.Time = p->Created;
            Item.hIcon = NULL;
            InsertRec(List, Item);
        }
    }

    VOID AddRecentFiles(CAtlArray<SM3REC> &List)
    {
        WCHAR szDir[MAX_PATH], szFind[MAX_PATH];

        if (!SHGetSpecialFolderPathW(NULL, szDir, CSIDL_RECENT, FALSE) ||
            FAILED(StringCchPrintfW(szFind, _countof(szFind), L"%s\\*.lnk", szDir)))
        {
            return;
        }

        /* Names and times first: links are opened newest first, only as many as are shown */
        CAtlArray<SM3RECENTFILE> Files;
        WIN32_FIND_DATAW fd;
        HANDLE hFind = FindFirstFileW(szFind, &fd);
        if (hFind == INVALID_HANDLE_VALUE)
            return;
        do
        {
            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN))
                continue;

            SM3RECENTFILE File;
            File.Name = fd.cFileName;
            File.Written = fd.ftLastWriteTime;
            Files.Add(File);
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);

        if (Files.GetCount())
            qsort(Files.GetData(), Files.GetCount(), sizeof(SM3RECENTFILE), CompareRecentFiles);

        /* Dead links in Recent must not make every open of the menu read all of them */
        for (SIZE_T i = 0; i < Files.GetCount() && i < SM3_RECENT_OPEN_MAX; i++)
        {
            SM3REC Item;
            Item.Time = ((ULONGLONG)Files[i].Written.dwHighDateTime << 32) | Files[i].Written.dwLowDateTime;
            Item.hIcon = NULL;
            Item.Path.Format(L"%s\\%s", szDir, (LPCWSTR)Files[i].Name);
            Item.Name = Files[i].Name;
            Item.Name = Item.Name.Left(Item.Name.GetLength() - 4);

            /* The list is full of newer lines: no older file can get in */
            if (List.GetCount() == SM3_REC_MAX && List[SM3_REC_MAX - 1].Time >= Item.Time)
                break;

            /* A link to a folder is no file: left out, as are links to nothing.
               A share can stall the menu, so its targets are taken on trust */
            WCHAR szTarget[MAX_PATH];
            if (!ResolveLink(Item.Path, szTarget))
                continue;
            if (PathIsNetworkPathW(szTarget))
                Item.IconPath = szTarget;
            else if (!PathFileExistsW(szTarget) || PathIsDirectoryW(szTarget))
                continue;

            SYSTEMTIME stUtc, st;
            WCHAR szDate[64];
            if (FileTimeToSystemTime(&Files[i].Written, &stUtc) &&
                SystemTimeToTzSpecificLocalTime(NULL, &stUtc, &st) &&
                GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &st, NULL, szDate, _countof(szDate)))
            {
                Item.Detail = szDate;
            }
            InsertRec(List, Item);
        }
    }

    static int __cdecl CompareRecentFiles(const void *pA, const void *pB)
    {
        return CompareFileTime(&((const SM3RECENTFILE *)pB)->Written, &((const SM3RECENTFILE *)pA)->Written);
    }

    static BOOL ResolveLink(PCWSTR pszLink, WCHAR (&szTarget)[MAX_PATH], BOOL bPlainOnly = FALSE)
    {
        CComPtr<IShellLinkW> Link;
        CComPtr<IPersistFile> File;

        szTarget[0] = UNICODE_NULL;
        WCHAR szArguments[2] = L"";
        return SUCCEEDED(Link.CoCreateInstance(CLSID_ShellLink)) &&
               SUCCEEDED(Link->QueryInterface(IID_PPV_ARG(IPersistFile, &File))) &&
               SUCCEEDED(File->Load(pszLink, STGM_READ)) &&
               Link->GetPath(szTarget, _countof(szTarget), NULL, 0) == S_OK && szTarget[0] &&
               (!bPlainOnly || (SUCCEEDED(Link->GetArguments(szArguments, _countof(szArguments))) && !szArguments[0]));
    }

    VOID BuildRecommended()
    {
        FreeRecommended();
        m_iRecSel = 0;

        if (m_Opt.bRecentApps)
        {
            /* Programs installed before the first open are not news */
            ULONGLONG Since = StartMenuUsage_GetLastUsed(SM2_KEY, L"RecentlyAddedSince");
            if (!Since)
            {
                StartMenuUsage_SetLastUsed(SM2_KEY, L"RecentlyAddedSince");
                Since = StartMenuUsage_GetLastUsed(SM2_KEY, L"RecentlyAddedSince");
            }
            FILETIME ft;
            GetSystemTimeAsFileTime(&ft);
            ULONGLONG Now = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
            ULONGLONG Window = (ULONGLONG)SM3_REC_APP_DAYS * 24 * 3600 * 10000000;
            if (Now > Window && Since < Now - Window)
                Since = Now - Window;

            CAppsSnapshot *pApps = m_Apps.AcquireSnapshot();
            if (pApps)
            {
                AddRecentApps(m_Rec, pApps->Entries, Since);
                pApps->Release();
            }
        }
        if (m_Opt.bRecentFiles && !SHRestricted(REST_NORECENTDOCSHISTORY))
            AddRecentFiles(m_Rec);

        for (SIZE_T i = 0; i < m_Rec.GetCount(); i++)
        {
            SHFILEINFOW sfi;
            ZeroMemory(&sfi, sizeof(sfi));
            BOOL bByName = !m_Rec[i].IconPath.IsEmpty();
            if (SHGetFileInfoW(bByName ? m_Rec[i].IconPath : m_Rec[i].Path,
                               bByName ? FILE_ATTRIBUTE_NORMAL : 0, &sfi, sizeof(sfi),
                               SHGFI_ICON | SHGFI_LARGEICON | (bByName ? SHGFI_USEFILEATTRIBUTES : 0)))
                m_Rec[i].hIcon = sfi.hIcon;
        }
    }

    VOID LaunchRec(int i)
    {
        if (i < 0 || i >= RecCount())
            return;
        CStringW Path = m_Rec[i].Path;
        Hide();
        ShellExecuteW(NULL, NULL, Path, NULL, NULL, SW_SHOWNORMAL);
    }

    VOID OpenPlace(int i)
    {
        if (i < 0 || i >= m_cPlaces)
            return;

        int Place = m_Places[i];
        Hide();
        if (Place == SMPLACE_SETTINGS)
        {
            ShellExecuteW(NULL, NULL, L"ms-settings:", NULL, NULL, SW_SHOWNORMAL);
            return;
        }

        static const PCWSTR Arguments[SMPLACE_COUNT] =
        {
            NULL, L"shell:MyComputerFolder", L"shell:Personal", L"shell:Downloads", L"shell:My Music", L"shell:My Pictures",
            L"shell:My Video", L"shell:NetworkPlacesFolder", L"shell:Profile"
        };
        ShellExecuteW(NULL, NULL, L"explorer.exe", Arguments[Place], NULL, SW_SHOWNORMAL);
    }

    VOID DrawPlaces(HDC hdc)
    {
        for (int i = 0; i < m_cPlaces; i++)
        {
            RECT rc = PlaceRect(i);
            if (m_iHot == SM3H_PLACE0 + i || (m_iFocus == SM3F_PLACES && m_iPlaceSel == i))
                FillHot(hdc, rc, m_iPressed == SM3H_PLACE0 + i);
            int d = Sc(SM3_POWER_D);
            HICON hIcon = ShellFrame::CreateGlyphIcon(g_SM3Places[m_Places[i]].Glyph, d, g_SM3Pal.Text);
            if (!hIcon)
                continue;
            DrawIconEx(hdc, (rc.left + rc.right - d) / 2, (rc.top + rc.bottom - d) / 2, hIcon, d, d, 0, NULL, DI_NORMAL);
            DestroyIcon(hIcon);
        }
    }

    VOID DrawRecommended(HDC hdc)
    {
        for (int i = 0; i < RecCount(); i++)
        {
            const SM3REC &Item = m_Rec[i];
            RECT rc = RecRect(i);
            if (m_iHot == SM3H_REC0 + i || (m_iFocus == SM3F_REC && m_iRecSel == i))
                FillHot(hdc, rc, m_iPressed == SM3H_REC0 + i);
            int d = Sc(SM3_CELL_ICON);
            if (Item.hIcon)
                DrawIconEx(hdc, rc.left + Sc(12), (rc.top + rc.bottom - d) / 2, Item.hIcon, d, d, 0, NULL, DI_NORMAL);
            RECT rcName = { rc.left + Sc(56), rc.top + Sc(6), rc.right - Sc(8), rc.top + Sc(24) };
            DrawTextAt(hdc, m_hFontText, g_SM3Pal.Text, Item.Name, &rcName, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
            RECT rcDetail = { rcName.left, rcName.bottom, rcName.right, rc.bottom - Sc(4) };
            DrawTextAt(hdc, m_hFontSmall, g_SM3Pal.Cue, Item.Detail, &rcDetail, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        }
    }

    /* The most launched programs, above the alphabetic list */
    VOID AddMostUsed()
    {
        APPSINDEX_ENTRY *Top[SM3_MOST_MAX] = { NULL };
        DWORD Count[SM3_MOST_MAX] = { 0 };

        CountApps(m_pApps->Entries, Top, Count);
        if (!Top[0])
            return;
        AddRow(SM3R_TITLE, 0, NULL);
        for (int i = 0; i < SM3_MOST_MAX && Top[i]; i++)
            AddRow(SM3R_APP, 0, Top[i]);
    }

    static VOID CountApps(const CAtlArray<APPSINDEX_ENTRY *> &Entries, APPSINDEX_ENTRY **Top, DWORD *Count)
    {
        for (SIZE_T i = 0; i < Entries.GetCount(); i++)
        {
            APPSINDEX_ENTRY *p = Entries[i];
            if (p->bFolder)
            {
                CountApps(p->Children, Top, Count);
                continue;
            }

            if (!p->bTargetKnown)
            {
                WCHAR szTarget[MAX_PATH];
                /* A shortcut with arguments is one use of a shared host (explorer, rundll32):
                   the host's windows say nothing about it */
                if (ResolveLink(p->Path, szTarget, TRUE))
                    StartMenuUsage_NormalizePath(szTarget, p->Target);
                p->bTargetKnown = TRUE;
            }
            if (p->Target.IsEmpty())
                continue;
            DWORD c = StartMenuUsage_GetCount(p->Target);
            if (!c)
                continue;

            int at = 0;
            while (at < SM3_MOST_MAX && Count[at] >= c)
                at++;
            if (at == SM3_MOST_MAX)
                continue;
            for (int j = SM3_MOST_MAX - 1; j > at; j--)
            {
                Top[j] = Top[j - 1];
                Count[j] = Count[j - 1];
            }
            Top[at] = p;
            Count[at] = c;
        }
    }

    /* ---- All apps page ---------------------------------------------------------- */

    VOID ReleaseApps()
    {
        m_Rows.SetCount(0);
        if (m_pApps)
        {
            m_pApps->Release();
            m_pApps = NULL;
        }
    }

    BOOL IsExpanded(const APPSINDEX_ENTRY *pFolder) const
    {
        for (SIZE_T i = 0; i < m_Expanded.GetCount(); i++)
        {
            if (m_Expanded[i].CompareNoCase(pFolder->Path) == 0)
                return TRUE;
        }
        return FALSE;
    }

    VOID AddRow(int Kind, WCHAR Group, APPSINDEX_ENTRY *pEntry)
    {
        SM3ROW Row = { Kind, Group, pEntry };
        m_Rows.Add(Row);
    }

    /* Takes the newest build and lays out the rows: a header per group, then its
       apps and folders, with the children of open folders under them */
    VOID RefreshRows()
    {
        CStringW SelPath;
        if (m_iRowSel >= 0 && (SIZE_T)m_iRowSel < m_Rows.GetCount() && m_Rows[m_iRowSel].pEntry)
            SelPath = m_Rows[m_iRowSel].pEntry->Path;

        CAppsSnapshot *pNew = m_Apps.AcquireSnapshot();
        ReleaseApps();
        m_pApps = pNew;
        m_iRowSel = -1;
        if (!m_pApps)
            return;

        if (m_Opt.bMostUsed)
            AddMostUsed();

        WCHAR LastGroup = 0;
        for (SIZE_T i = 0; i < m_pApps->Entries.GetCount(); i++)
        {
            APPSINDEX_ENTRY *p = m_pApps->Entries[i];
            if (p->Group != LastGroup)
            {
                AddRow(SM3R_HEADER, p->Group, NULL);
                LastGroup = p->Group;
            }
            AddRow(p->bFolder ? SM3R_FOLDER : SM3R_APP, p->Group, p);
            if (p->bFolder && IsExpanded(p))
            {
                for (SIZE_T j = 0; j < p->Children.GetCount(); j++)
                    AddRow(SM3R_CHILD, p->Group, p->Children[j]);
            }
        }

        for (SIZE_T i = 0; !SelPath.IsEmpty() && i < m_Rows.GetCount(); i++)
        {
            if (m_Rows[i].pEntry && SelPath.CompareNoCase(m_Rows[i].pEntry->Path) == 0)
            {
                m_iRowSel = (int)i;
                break;
            }
        }
        ClampScroll();
    }

    int RowH() const { return Sc(SM3_ROW_H); }
    int ListH() const { return m_rcList.bottom - m_rcList.top; }
    int ContentH() const { return (int)m_Rows.GetCount() * RowH(); }

    VOID ClampScroll()
    {
        int iMax = ContentH() - ListH();
        if (m_iScroll > iMax)
            m_iScroll = iMax;
        if (m_iScroll < 0)
            m_iScroll = 0;
    }

    RECT RowRect(int iRow) const
    {
        RECT rc = m_rcList;
        rc.top = m_rcList.top + iRow * RowH() - m_iScroll;
        rc.bottom = rc.top + RowH();
        return rc;
    }

    VOID EnsureRowVisible(int iRow)
    {
        int yTop = iRow * RowH();
        if (yTop < m_iScroll)
            m_iScroll = yTop;
        else if (yTop + RowH() > m_iScroll + ListH())
            m_iScroll = yTop + RowH() - ListH();
        ClampScroll();
    }

    VOID ShowAllApps(BOOL bKeyboard)
    {
        m_bAllApps = TRUE;
        m_bJump = FALSE;
        m_iScroll = 0;
        m_iRowSel = -1;
        m_iHot = SM3H_NONE;
        RefreshRows();
        if (bKeyboard && m_Rows.GetCount())
        {
            m_iFocus = SM3F_LIST;
            /* the Most used title does nothing on Enter: the first program under it */
            m_iRowSel = (m_Rows[0].Kind == SM3R_TITLE && m_Rows.GetCount() > 1) ? 1 : 0;
        }
        else
        {
            m_iFocus = SM3F_SEARCH;
            ::SetFocus(m_hwndEdit);
        }
        InvalidateRect(NULL, FALSE);
    }

    VOID ShowMain()
    {
        m_bAllApps = FALSE;
        m_bJump = FALSE;
        m_iRowSel = -1;
        m_iHot = SM3H_NONE;
        m_iFocus = SM3F_SEARCH;
        ::SetFocus(m_hwndEdit);
        InvalidateRect(NULL, FALSE);
    }

    BOOL GroupPresent(WCHAR Group) const
    {
        return m_pApps && m_pApps->FindGroup(Group) != (UINT)-1;
    }

    VOID OpenJump()
    {
        m_bJump = TRUE;
        m_iJumpSel = 0;
        for (int i = 0; i < SM3_JUMP_CELLS; i++)
        {
            if (m_iRowSel >= 0 && (SIZE_T)m_iRowSel < m_Rows.GetCount() &&
                SM3JumpGroup(i) == m_Rows[m_iRowSel].Group)
            {
                m_iJumpSel = i;
                break;
            }
        }
        InvalidateRect(NULL, FALSE);
    }

    /* The chosen letter's header goes to the top of the list */
    VOID JumpTo(int iCell)
    {
        WCHAR Group = SM3JumpGroup(iCell);
        if (!GroupPresent(Group))
            return;
        m_bJump = FALSE;
        for (SIZE_T i = 0; i < m_Rows.GetCount(); i++)
        {
            if (m_Rows[i].Kind == SM3R_HEADER && m_Rows[i].Group == Group)
            {
                m_iScroll = (int)i * RowH();
                ClampScroll();
                if (m_iFocus == SM3F_LIST)
                    m_iRowSel = (int)i;
                break;
            }
        }
        InvalidateRect(NULL, FALSE);
    }

    RECT JumpRect(int iCell) const
    {
        int cRows = (SM3_JUMP_CELLS + SM3_JUMP_COLS - 1) / SM3_JUMP_COLS;
        int x0 = (m_rcList.left + m_rcList.right - Sc(SM3_JUMP_COLS * SM3_JUMP_W)) / 2;
        int y0 = m_rcList.top + (ListH() - Sc(cRows * SM3_JUMP_H)) / 2;
        if (y0 < m_rcList.top)
            y0 = m_rcList.top;
        RECT rc;
        rc.left = x0 + Sc((iCell % SM3_JUMP_COLS) * SM3_JUMP_W);
        rc.top = y0 + Sc((iCell / SM3_JUMP_COLS) * SM3_JUMP_H);
        rc.right = rc.left + Sc(SM3_JUMP_W);
        rc.bottom = rc.top + Sc(SM3_JUMP_H);
        return rc;
    }

    VOID ToggleFolder(int iRow)
    {
        CStringW Path = m_Rows[iRow].pEntry->Path;
        BOOL bFound = FALSE;
        for (SIZE_T i = 0; i < m_Expanded.GetCount(); i++)
        {
            if (m_Expanded[i].CompareNoCase(Path) == 0)
            {
                for (SIZE_T j = i + 1; j < m_Expanded.GetCount(); j++)
                    m_Expanded[j - 1] = m_Expanded[j];
                m_Expanded.SetCount(m_Expanded.GetCount() - 1);
                bFound = TRUE;
                break;
            }
        }
        if (!bFound)
            m_Expanded.Add(Path);
        m_iRowSel = iRow;
        RefreshRows();
        if (m_iRowSel < 0)
            m_iRowSel = iRow < (int)m_Rows.GetCount() ? iRow : (int)m_Rows.GetCount() - 1;
        InvalidateRect(NULL, FALSE);
    }

    VOID ActivateRow(int iRow)
    {
        if (iRow < 0 || (SIZE_T)iRow >= m_Rows.GetCount())
            return;
        const SM3ROW &Row = m_Rows[iRow];
        if (Row.Kind == SM3R_TITLE)
            return;
        if (Row.Kind == SM3R_HEADER)
        {
            OpenJump();
            return;
        }
        if (Row.Kind == SM3R_FOLDER)
        {
            ToggleFolder(iRow);
            return;
        }

        WCHAR szPath[MAX_PATH];
        StringCchCopyW(szPath, _countof(szPath), Row.pEntry->Path);
        Hide();
        if ((INT_PTR)ShellExecuteW(NULL, NULL, szPath, NULL, NULL, SW_SHOWNORMAL) > 32)
            StartMenuUsage_SetLastUsed(SM2_RECENT_LINK_KEY, szPath);
    }

    VOID ScrollBy(int dy)
    {
        POINT pt;

        m_iScroll += dy;
        ClampScroll();
        /* The row under a still cursor changes with the scroll */
        if (m_bTracking && GetCursorPos(&pt) && ScreenToClient(&pt))
            m_iHot = HitTest(pt);
        InvalidateRect(NULL, FALSE);
    }

    /* Keys while the list or the jump grid has the focus; TRUE when taken */
    BOOL OnListKey(UINT vk)
    {
        if (m_bJump)
        {
            switch (vk)
            {
                case VK_LEFT:  if (m_iJumpSel > 0) m_iJumpSel--; break;
                case VK_RIGHT: if (m_iJumpSel + 1 < SM3_JUMP_CELLS) m_iJumpSel++; break;
                case VK_UP:    if (m_iJumpSel >= SM3_JUMP_COLS) m_iJumpSel -= SM3_JUMP_COLS; break;
                case VK_DOWN:  if (m_iJumpSel + SM3_JUMP_COLS < SM3_JUMP_CELLS) m_iJumpSel += SM3_JUMP_COLS; break;
                case VK_RETURN:
                case VK_SPACE:
                    JumpTo(m_iJumpSel);
                    break;
                default:
                    return FALSE;
            }
            InvalidateRect(NULL, FALSE);
            AccNotifyFocus();
            return TRUE;
        }

        int cRows = (int)m_Rows.GetCount();
        int cPage = ListH() / RowH();
        if (cPage < 1)
            cPage = 1;
        if (cRows == 0)
            return FALSE;
        if (m_iRowSel < 0 || m_iRowSel >= cRows)
            m_iRowSel = 0;

        switch (vk)
        {
            case VK_UP:
                if (m_iRowSel == 0)
                {
                    SetFocusZone(SM3F_SEARCH);
                    ::SetFocus(m_hwndEdit);
                    return TRUE;
                }
                m_iRowSel--;
                break;
            case VK_DOWN:
                if (m_iRowSel + 1 < cRows)
                    m_iRowSel++;
                break;
            case VK_PRIOR:
                m_iRowSel = m_iRowSel > cPage ? m_iRowSel - cPage : 0;
                break;
            case VK_NEXT:
                m_iRowSel = m_iRowSel + cPage < cRows ? m_iRowSel + cPage : cRows - 1;
                break;
            case VK_HOME:
                m_iRowSel = 0;
                break;
            case VK_END:
                m_iRowSel = cRows - 1;
                break;
            case VK_RIGHT:
                if (m_Rows[m_iRowSel].Kind == SM3R_FOLDER && !IsExpanded(m_Rows[m_iRowSel].pEntry))
                    ToggleFolder(m_iRowSel);
                break;
            case VK_LEFT:
                while (m_iRowSel > 0 && m_Rows[m_iRowSel].Kind == SM3R_CHILD)
                    m_iRowSel--;
                if (m_Rows[m_iRowSel].Kind == SM3R_FOLDER && IsExpanded(m_Rows[m_iRowSel].pEntry))
                    ToggleFolder(m_iRowSel);
                break;
            case VK_RETURN:
            case VK_SPACE:
                ActivateRow(m_iRowSel);
                return TRUE;
            default:
                return FALSE;
        }
        EnsureRowVisible(m_iRowSel);
        InvalidateRect(NULL, FALSE);
        AccNotifyFocus();
        return TRUE;
    }

    VOID DrawRowIcon(HDC hdc, APPSINDEX_ENTRY *pEntry, int x, int y)
    {
        int iIcon = CAppsIndex::GetIconIndex(pEntry, TRUE);
        if (iIcon < 0 || !m_himlLarge)
            return;
        /* The system list holds 32 px icons; the row shows them at 24 px */
        HICON hIcon = ImageList_GetIcon(m_himlLarge, iIcon, ILD_NORMAL);
        if (hIcon)
        {
            DrawIconEx(hdc, x, y, hIcon, Sc(SM3_ROW_ICON), Sc(SM3_ROW_ICON), 0, NULL, DI_NORMAL);
            DestroyIcon(hIcon);
        }
    }

    VOID FillHot(HDC hdc, const RECT &rc, BOOL bPressed)
    {
        HBRUSH hbr = CreateSolidBrush(bPressed ? g_SM3Pal.CellPressed : g_SM3Pal.CellHover);
        HGDIOBJ hbrOld = SelectObject(hdc, hbr);
        HGDIOBJ hPenOld = SelectObject(hdc, GetStockObject(NULL_PEN));
        RoundRect(hdc, rc.left, rc.top, rc.right + 1, rc.bottom + 1, Sc(SM3_CELL_RADIUS) * 2, Sc(SM3_CELL_RADIUS) * 2);
        SelectObject(hdc, hPenOld);
        SelectObject(hdc, hbrOld);
        DeleteObject(hbr);
    }

    VOID DrawFolderChevron(HDC hdc, const RECT &rc, BOOL bOpen)
    {
        int x = rc.right - Sc(24), cy = (rc.top + rc.bottom) / 2;
        HPEN hPen = CreatePen(PS_SOLID, 1, g_SM3Pal.Text);
        HGDIOBJ hPenOld = SelectObject(hdc, hPen);
        if (bOpen)
        {
            MoveToEx(hdc, x - Sc(4), cy + Sc(2), NULL);
            LineTo(hdc, x, cy - Sc(2));
            LineTo(hdc, x + Sc(5), cy + Sc(3));
        }
        else
        {
            MoveToEx(hdc, x - Sc(4), cy - Sc(2), NULL);
            LineTo(hdc, x, cy + Sc(2));
            LineTo(hdc, x + Sc(5), cy - Sc(3));
        }
        SelectObject(hdc, hPenOld);
        DeleteObject(hPen);
    }

    VOID DrawAllApps(HDC hdc)
    {
        int iSaved = SaveDC(hdc);
        IntersectClipRect(hdc, m_rcList.left, m_rcList.top, m_rcList.right, m_rcList.bottom);

        if (m_bJump)
        {
            for (int i = 0; i < SM3_JUMP_CELLS; i++)
            {
                RECT rc = JumpRect(i);
                BOOL bPresent = GroupPresent(SM3JumpGroup(i));
                if (bPresent && (m_iHot == SM3H_JUMP0 + i || (m_iFocus == SM3F_LIST && m_iJumpSel == i)))
                    FillHot(hdc, rc, m_iPressed == SM3H_JUMP0 + i);
                WCHAR sz[2] = { SM3JumpGroup(i), 0 };
                DrawTextAt(hdc, m_hFontHeader, bPresent ? g_SM3Pal.Text : g_SM3Pal.Cue, sz, &rc, DT_CENTER | DT_VCENTER);
            }
            RestoreDC(hdc, iSaved);
            return;
        }

        int iFirst = m_iScroll / RowH();
        int iLast = (m_iScroll + ListH()) / RowH();
        for (int i = iFirst; i <= iLast && (SIZE_T)i < m_Rows.GetCount(); i++)
        {
            const SM3ROW &Row = m_Rows[i];
            RECT rc = RowRect(i);
            if (m_iHot == SM3H_ROW0 + i || (m_iFocus == SM3F_LIST && m_iRowSel == i))
                FillHot(hdc, rc, m_iPressed == SM3H_ROW0 + i);

            int x = rc.left + Sc(12);
            if (Row.Kind == SM3R_TITLE)
            {
                RECT rcText = { x, rc.top, rc.right, rc.bottom };
                DrawTextAt(hdc, m_hFontHeader, g_SM3Pal.Text, SM2Str(IDS_SM3_MOSTUSED), &rcText, DT_LEFT | DT_VCENTER);
                continue;
            }
            if (Row.Kind == SM3R_HEADER)
            {
                WCHAR sz[2] = { Row.Group, 0 };
                RECT rcText = { x, rc.top, rc.right, rc.bottom };
                DrawTextAt(hdc, m_hFontHeader, g_SM3Pal.Text, sz, &rcText, DT_LEFT | DT_VCENTER);
                continue;
            }

            if (Row.Kind == SM3R_CHILD)
                x += Sc(SM3_ROW_INDENT);
            DrawRowIcon(hdc, Row.pEntry, x, rc.top + (RowH() - Sc(SM3_ROW_ICON)) / 2);
            RECT rcText = { x + Sc(SM3_ROW_ICON + 12), rc.top, rc.right - Sc(36), rc.bottom };
            DrawTextAt(hdc, m_hFontText, g_SM3Pal.Text, Row.pEntry->Name, &rcText,
                       DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
            if (Row.Kind == SM3R_FOLDER)
                DrawFolderChevron(hdc, rc, IsExpanded(Row.pEntry));
        }
        RestoreDC(hdc, iSaved);

        /* A thin scroll thumb while the list is longer than the page */
        int cy = ContentH();
        if (cy > ListH() && ListH() > 0)
        {
            int hThumb = MulDiv(ListH(), ListH(), cy);
            if (hThumb < Sc(24))
                hThumb = Sc(24);
            int yThumb = m_rcList.top + MulDiv(m_iScroll, ListH() - hThumb, cy - ListH());
            RECT rcThumb = { Sc(SM3_SCROLL_X), yThumb, Sc(SM3_SCROLL_X + SM3_SCROLL_W), yThumb + hThumb };
            HBRUSH hbr = CreateSolidBrush(g_SM3Pal.Dot);
            HGDIOBJ hbrOld = SelectObject(hdc, hbr);
            HGDIOBJ hPenOld = SelectObject(hdc, GetStockObject(NULL_PEN));
            RoundRect(hdc, rcThumb.left, rcThumb.top, rcThumb.right + 1, rcThumb.bottom + 1, Sc(3), Sc(3));
            SelectObject(hdc, hPenOld);
            SelectObject(hdc, hbrOld);
            DeleteObject(hbr);
        }
    }

    /* ---- Search results --------------------------------------------------------- */

    VOID EndSearch()
    {
        m_bSearch = FALSE;
        m_Results.SetCount(0);
        m_ResRects.SetCount(0);
        m_iResSel = -1;
    }

    static int ResultGroup(SMSEARCHKIND Kind)
    {
        return Kind == SMSK_APP ? IDS_SMS_APPS : (Kind == SMSK_SETTING ? IDS_SMS_SETTINGS : IDS_SMS_DOCUMENTS);
    }

    /* Rows top-down: Best match, then each kind under its own header; rows that do not fit are left out */
    VOID LayoutResults()
    {
        int x0 = Sc(SM3_HEADER_X), x1 = m_size.cx - Sc(SM3_HEADER_X);
        int y = m_rcSearch.bottom + Sc(16) + Sc(SM3_RES_HEADER_H);
        int yMax = FromBottom(SM3_SEPARATOR_Y) - Sc(8);
        SMSEARCHKIND LastKind = SMSK_COUNT;

        m_ResRects.SetCount(0);
        for (SIZE_T i = 0; i < m_Results.GetCount(); i++)
        {
            SMSEARCHKIND Kind = m_Search.Item(m_Results[i])->Kind;
            int h = Sc(i == 0 ? SM3_RES_BEST_H : SM3_RES_ROW_H);

            if (i > 0 && (i == 1 || Kind != LastKind))
                y += Sc(8) + Sc(SM3_RES_HEADER_H);
            if (y + h > yMax)
                break;
            RECT rc = { x0, y, x1, y + h };
            m_ResRects.Add(rc);
            y += h;
            LastKind = Kind;
        }
        if (m_iResSel >= (int)m_ResRects.GetCount())
            m_iResSel = (int)m_ResRects.GetCount() - 1;
    }

    VOID UpdateSearch()
    {
        WCHAR szText[256];

        ::GetWindowTextW(m_hwndEdit, szText, _countof(szText));
        if (!szText[0])
        {
            EndSearch();
            InvalidateRect(NULL, FALSE);
            return;
        }
        if (!m_bIndexFresh)
        {
            m_Search.Refresh();
            m_bIndexFresh = TRUE;
        }
        m_Search.Query(szText, m_Results, SM3_RESULTS_MAX);

        CAtlArray<SIZE_T> Ordered;
        if (m_Results.GetCount())
            Ordered.Add(m_Results[0]);
        for (int k = SMSK_APP; k < SMSK_COUNT; k++)
        {
            for (SIZE_T i = 1; i < m_Results.GetCount(); i++)
            {
                if (m_Search.Item(m_Results[i])->Kind == k)
                    Ordered.Add(m_Results[i]);
            }
        }
        m_Results.SetCount(0);
        for (SIZE_T i = 0; i < Ordered.GetCount(); i++)
            m_Results.Add(Ordered[i]);

        m_bSearch = TRUE;
        m_bAllApps = FALSE;
        m_bJump = FALSE;
        m_iRowSel = -1;
        m_iResSel = m_Results.GetCount() ? 0 : -1;
        m_iFocus = SM3F_SEARCH;
        m_iHot = SM3H_NONE;
        LayoutResults();
        InvalidateRect(NULL, FALSE);
    }

    VOID LaunchResult(int iRow)
    {
        if (iRow < 0 || iRow >= (int)m_ResRects.GetCount())
            return;
        SIZE_T idx = m_Results[iRow];
        Hide();
        m_Search.Launch(NULL, idx);
    }

    VOID MoveResult(int delta)
    {
        int c = (int)m_ResRects.GetCount();
        if (!c)
            return;
        m_iResSel = (m_iResSel + delta + c) % c;
        InvalidateRect(NULL, FALSE);
        AccNotifyFocus();
    }

    VOID DrawResults(HDC hdc)
    {
        RECT rcText;
        SMSEARCHKIND LastKind = SMSK_COUNT;

        if (!m_ResRects.GetCount())
        {
            WCHAR szText[256], szLine[320];
            ::GetWindowTextW(m_hwndEdit, szText, _countof(szText));
            StringCchPrintfW(szLine, _countof(szLine), SM2Str(IDS_SMS_NORESULTS), szText);
            SetRect(&rcText, Sc(SM3_HEADER_X), m_rcSearch.bottom + Sc(24), m_size.cx - Sc(SM3_HEADER_X),
                    m_rcSearch.bottom + Sc(60));
            DrawTextAt(hdc, m_hFontText, g_SM3Pal.Cue, szLine, &rcText, DT_LEFT | DT_TOP | DT_END_ELLIPSIS);
            return;
        }

        for (SIZE_T i = 0; i < m_ResRects.GetCount(); i++)
        {
            SMSEARCHITEM *pItem = m_Search.Item(m_Results[i]);
            RECT rc = m_ResRects[i];

            if (i == 0 || i == 1 || pItem->Kind != LastKind)
            {
                SetRect(&rcText, rc.left, rc.top - Sc(SM3_RES_HEADER_H), rc.right, rc.top - Sc(6));
                DrawTextAt(hdc, m_hFontHeader, g_SM3Pal.Text,
                           SM2Str(i == 0 ? IDS_SMS_BESTMATCH : ResultGroup(pItem->Kind)), &rcText,
                           DT_LEFT | DT_BOTTOM | DT_SINGLELINE);
            }
            LastKind = pItem->Kind;

            if (m_iHot == SM3H_RES0 + (int)i || m_iResSel == (int)i)
            {
                HBRUSH hbr = CreateSolidBrush(m_iPressed == SM3H_RES0 + (int)i ? g_SM3Pal.CellPressed : g_SM3Pal.CellHover);
                HGDIOBJ hbrOld = SelectObject(hdc, hbr);
                HGDIOBJ hPenOld = SelectObject(hdc, GetStockObject(NULL_PEN));
                RoundRect(hdc, rc.left, rc.top, rc.right + 1, rc.bottom + 1,
                          Sc(SM3_CELL_RADIUS) * 2, Sc(SM3_CELL_RADIUS) * 2);
                SelectObject(hdc, hPenOld);
                SelectObject(hdc, hbrOld);
                DeleteObject(hbr);
            }

            int cx = Sc(i == 0 ? 32 : 16);
            HICON hIcon = (i == 0) ? m_Search.LargeIcon(m_Results[i]) : m_Search.SmallIcon(m_Results[i]);
            int xText = rc.left + Sc(12) + cx + Sc(12);
            if (hIcon)
                DrawIconEx(hdc, rc.left + Sc(12), (rc.top + rc.bottom - cx) / 2, hIcon, cx, cx, 0, NULL, DI_NORMAL);

            if (i == 0)
            {
                static const UINT KindIds[] = { IDS_SMS_KIND_APP, IDS_SMS_KIND_SETTING, IDS_SMS_KIND_FILE };
                SetRect(&rcText, xText, rc.top + Sc(10), rc.right - Sc(12), (rc.top + rc.bottom) / 2 + Sc(2));
                DrawTextAt(hdc, m_hFontText, g_SM3Pal.Text, pItem->Name, &rcText,
                           DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_END_ELLIPSIS);
                SetRect(&rcText, xText, (rc.top + rc.bottom) / 2 + Sc(2), rc.right - Sc(12), rc.bottom - Sc(8));
                DrawTextAt(hdc, m_hFontSmall, g_SM3Pal.Cue, SM2Str(KindIds[pItem->Kind]), &rcText,
                           DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
            else
            {
                SetRect(&rcText, xText, rc.top, rc.right - Sc(12), rc.bottom);
                DrawTextAt(hdc, m_hFontText, g_SM3Pal.Text, pItem->Name, &rcText,
                           DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
        }
    }

    /* ---- Pinned grid ------------------------------------------------------------ */

    int PerPage() const { return SM3_GRID_COLS * SM3_GRID_ROWS; }

    int PageCount() const
    {
        return (int)((m_Pins.GetCount() + PerPage() - 1) / PerPage());
    }

    int VisibleCount() const
    {
        int cLeft = (int)m_Pins.GetCount() - m_iPage * PerPage();
        return cLeft < 0 ? 0 : (cLeft > PerPage() ? PerPage() : cLeft);
    }

    RECT CellRect(int iVisible) const
    {
        RECT rc;
        int col = iVisible % SM3_GRID_COLS, row = iVisible / SM3_GRID_COLS;
        rc.left = Sc(SM3_GRID_X + col * SM3_CELL_W);
        rc.top = Sc(SM3_GRID_Y + row * SM3_CELL_H);
        rc.right = Sc(SM3_GRID_X + (col + 1) * SM3_CELL_W);
        rc.bottom = Sc(SM3_GRID_Y + (row + 1) * SM3_CELL_H);
        return rc;
    }

    static BOOL CALLBACK AddPinCallback(PCWSTR pszShortcut, PCWSTR pszTarget, PCWSTR pszAppId,
                                        const FILETIME *pCreationTime, LPARAM lParam)
    {
        CAtlArray<SM3PIN> *pPins = (CAtlArray<SM3PIN> *)lParam;
        SM3PIN Pin;
        SHFILEINFOW sfi;

        ZeroMemory(&Pin, sizeof(Pin));
        if (FAILED(StringCchCopyW(Pin.szShortcut, _countof(Pin.szShortcut), pszShortcut)))
            return TRUE;
        StringCchCopyW(Pin.szName, _countof(Pin.szName), PathFindFileNameW(pszShortcut));
        PathRemoveExtensionW(Pin.szName);

        ZeroMemory(&sfi, sizeof(sfi));
        if (SHGetFileInfoW(pszShortcut, 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON))
            Pin.hIcon = sfi.hIcon;
        pPins->Add(Pin);
        return TRUE;
    }

    VOID FreePins()
    {
        for (SIZE_T i = 0; i < m_Pins.GetCount(); i++)
        {
            if (m_Pins[i].hIcon)
                DestroyIcon(m_Pins[i].hIcon);
        }
        m_Pins.SetCount(0);
    }

    VOID ReloadPins()
    {
        FreePins();
        /* The policy that hides Pin to Start also hides the pinned section */
        if (!StartPin_IsDisabled())
        {
            StartPin_SeedDefaults(g_StartPinDefaults, _countof(g_StartPinDefaults));
            StartPin_Enum(AddPinCallback, (LPARAM)&m_Pins);
        }
        if (m_iPage >= PageCount())
            m_iPage = PageCount() ? PageCount() - 1 : 0;
        if (IsWindow())
            InvalidateRect(NULL, FALSE);
    }

    VOID LaunchPin(int iVisible)
    {
        int idx = m_iPage * PerPage() + iVisible;
        WCHAR szPath[MAX_PATH];

        if (idx < 0 || (SIZE_T)idx >= m_Pins.GetCount())
            return;
        StringCchCopyW(szPath, _countof(szPath), m_Pins[idx].szShortcut);
        Hide();
        if ((INT_PTR)ShellExecuteW(NULL, NULL, szPath, NULL, NULL, SW_SHOWNORMAL) > 32)
            StartMenuUsage_SetLastUsed(SM2_RECENT_LINK_KEY, szPath);
    }

    /* The shortcut's own shell menu; Unpin from Start and Pin to Taskbar come from shell32 */
    VOID ShowPinContextMenu(int iVisible, POINT ptScreen)
    {
        int idx = m_iPage * PerPage() + iVisible;
        if (idx < 0 || (SIZE_T)idx >= m_Pins.GetCount())
            return;
        WCHAR szPath[MAX_PATH];
        StringCchCopyW(szPath, _countof(szPath), m_Pins[idx].szShortcut);
        ShowItemContextMenu(szPath, ptScreen);
    }

    /* The shell menu of a pinned or listed item: Pin to Start, Pin to taskbar,
       Open file location and the rest come from shell32 */
    VOID ShowItemContextMenu(LPCWSTR pszPath, POINT ptScreen)
    {
        CComHeapPtr<ITEMIDLIST> pidl;
        if (FAILED(SHParseDisplayName(pszPath, NULL, &pidl, 0, NULL)))
            return;
        CComPtr<IShellFolder> Parent;
        PCUITEMID_CHILD pidlChild;
        if (FAILED(SHBindToParent(pidl, IID_PPV_ARG(IShellFolder, &Parent), &pidlChild)))
            return;
        CComPtr<IContextMenu> Menu;
        if (FAILED(Parent->GetUIObjectOf(m_hWnd, 1, &pidlChild, IID_IContextMenu, NULL, (void **)&Menu)))
            return;

        HMENU hMenu = CreatePopupMenu();
        if (!hMenu)
            return;
        const UINT idFirst = 1, idLast = 0x7fff;
        if (FAILED(Menu->QueryContextMenu(hMenu, 0, idFirst, idLast, CMF_NORMAL)) || GetMenuItemCount(hMenu) == 0)
        {
            DestroyMenu(hMenu);
            return;
        }

        /* Owner-drawn and dynamic submenus (Send to) need the menu messages forwarded */
        m_ContextMenu2.Release();
        m_ContextMenu3.Release();
        Menu->QueryInterface(IID_PPV_ARG(IContextMenu3, &m_ContextMenu3));
        if (!m_ContextMenu3)
            Menu->QueryInterface(IID_PPV_ARG(IContextMenu2, &m_ContextMenu2));

        m_bInMenu = TRUE;
        UINT idCmd = TrackPopupMenuEx(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, ptScreen.x, ptScreen.y, m_hWnd, NULL);
        m_bInMenu = FALSE;
        m_ContextMenu3.Release();
        m_ContextMenu2.Release();
        DestroyMenu(hMenu);

        if (m_bDestroyPending)
        {
            StartMenu3DestroyInstance(this);
            return;
        }
        if (idCmd < idFirst)
            return;

        WCHAR szVerb[64] = L"";
        Menu->GetCommandString(idCmd - idFirst, GCS_VERBW, NULL, (LPSTR)szVerb, _countof(szVerb));
        if (lstrcmpiW(szVerb, L"startpin") && lstrcmpiW(szVerb, L"startunpin") &&
            lstrcmpiW(szVerb, L"taskbarpin") && lstrcmpiW(szVerb, L"taskbarunpin"))
            Hide();

        CMINVOKECOMMANDINFOEX Info = { sizeof(Info) };
        Info.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
        Info.hwnd = m_hWnd;
        Info.lpVerb = MAKEINTRESOURCEA(idCmd - idFirst);
        Info.lpVerbW = MAKEINTRESOURCEW(idCmd - idFirst);
        Info.nShow = SW_SHOWNORMAL;
        Info.ptInvoke = ptScreen;
        Menu->InvokeCommand((LPCMINVOKECOMMANDINFO)&Info);
        /* A pin change comes back through StartMenu3_PinsChanged */
    }

    VOID DrawPins(HDC hdc)
    {
        int cVisible = VisibleCount();

        /* Cells end at the grid rectangle, which a clamped menu cuts at the bottom bar */
        int iSaved = SaveDC(hdc);
        IntersectClipRect(hdc, m_rcGrid.left, m_rcGrid.top, m_rcGrid.right, m_rcGrid.bottom);

        for (int i = 0; i < cVisible; i++)
        {
            const SM3PIN &Pin = m_Pins[m_iPage * PerPage() + i];
            RECT rc = CellRect(i);

            if (m_iHot == SM3H_PIN0 + i || (m_iFocus == SM3F_PINS && m_iSel == i))
            {
                HBRUSH hbr = CreateSolidBrush(m_iPressed == SM3H_PIN0 + i ? g_SM3Pal.CellPressed : g_SM3Pal.CellHover);
                HGDIOBJ hbrOld = SelectObject(hdc, hbr);
                HGDIOBJ hPenOld = SelectObject(hdc, GetStockObject(NULL_PEN));
                RoundRect(hdc, rc.left, rc.top, rc.right + 1, rc.bottom + 1,
                          Sc(SM3_CELL_RADIUS) * 2, Sc(SM3_CELL_RADIUS) * 2);
                SelectObject(hdc, hPenOld);
                SelectObject(hdc, hbrOld);
                DeleteObject(hbr);
            }

            int cx = Sc(SM3_CELL_ICON);
            if (Pin.hIcon)
                DrawIconEx(hdc, (rc.left + rc.right - cx) / 2, rc.top + Sc(SM3_CELL_ICON_Y), Pin.hIcon, cx, cx, 0, NULL, DI_NORMAL);

            RECT rcLabel = { rc.left + Sc(4), rc.top + Sc(SM3_CELL_LABEL_Y),
                             rc.right - Sc(4), rc.top + Sc(SM3_CELL_LABEL_Y + SM3_CELL_LABEL_H) };
            HGDIOBJ hOld = SelectObject(hdc, m_hFontSmall);
            SetTextColor(hdc, g_SM3Pal.Text);
            /* Two centred lines, wrapped on words, clipped like the reference */
            DrawTextW(hdc, Pin.szName, -1, &rcLabel, DT_CENTER | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
            SelectObject(hdc, hOld);
        }

        RestoreDC(hdc, iSaved);

        /* Page dots: one colour, the current page's dot is the larger one */
        int cPages = PageCount();
        if (cPages > 1)
        {
            int yFirst = (m_rcGrid.top + m_rcGrid.bottom) / 2 - (cPages - 1) * Sc(SM3_DOT_GAP) / 2;
            HBRUSH hbr = CreateSolidBrush(g_SM3Pal.Dot);
            HGDIOBJ hbrOld = SelectObject(hdc, hbr);
            HGDIOBJ hPenOld = SelectObject(hdc, GetStockObject(NULL_PEN));
            for (int p = 0; p < cPages; p++)
            {
                int d = Sc(p == m_iPage ? SM3_DOT_ACTIVE_D : SM3_DOT_D);
                int x = Sc(SM3_DOTS_X) - d / 2, y = yFirst + p * Sc(SM3_DOT_GAP) - d / 2;
                Ellipse(hdc, x, y, x + d + 1, y + d + 1);
            }
            SelectObject(hdc, hPenOld);
            SelectObject(hdc, hbrOld);
            DeleteObject(hbr);
        }
    }

    /* ---- Keyboard --------------------------------------------------------------- */

    /* Next zone in the reference's Tab order (search, grid, All apps, account);
       the grid is skipped while it has nothing to show, the power button is
       reached with Right from the account */
    int NextFocusZone(int iZone, int dir) const
    {
        static const int MainOrder[] = { SM3F_SEARCH, SM3F_PINS, SM3F_ALLAPPS, SM3F_MORE, SM3F_REC, SM3F_USER };
        static const int AppsOrder[] = { SM3F_SEARCH, SM3F_LIST, SM3F_ALLAPPS, SM3F_USER };
        const int *Order = m_bAllApps ? AppsOrder : MainOrder;
        if (iZone == SM3F_POWER || iZone == SM3F_PLACES)
            iZone = SM3F_USER;
        const int cZones = m_bAllApps ? (int)_countof(AppsOrder) : (int)_countof(MainOrder);
        int i = 0;

        while (i < cZones && Order[i] != iZone)
            i++;
        for (int n = 0; n < cZones; n++)
        {
            i = (i + dir + cZones) % cZones;
            if (Order[i] == SM3F_PINS && VisibleCount() == 0)
                continue;
            if (Order[i] == SM3F_LIST && m_Rows.GetCount() == 0)
                continue;
            if (Order[i] == SM3F_MORE && !ShowRecommended())
                continue;
            if (Order[i] == SM3F_REC && RecCount() == 0)
                continue;
            return Order[i];
        }
        return SM3F_SEARCH;
    }

    VOID SetFocusZone(int iZone)
    {
        m_iFocus = iZone;
        if (iZone == SM3F_PINS)
        {
            if (m_iSel < 0 || m_iSel >= VisibleCount())
                m_iSel = 0;
        }
        else
        {
            m_iSel = -1;
        }
        if (iZone == SM3F_LIST && m_Rows.GetCount())
        {
            if (m_iRowSel < 0 || (SIZE_T)m_iRowSel >= m_Rows.GetCount())
                m_iRowSel = m_iScroll / RowH();
            if ((SIZE_T)m_iRowSel >= m_Rows.GetCount())
                m_iRowSel = (int)m_Rows.GetCount() - 1;
            EnsureRowVisible(m_iRowSel);
        }
        InvalidateRect(NULL, FALSE);
        AccNotifyFocus();
    }

    VOID TurnPage(int dir)
    {
        int iPage = m_iPage + dir;

        if (iPage < 0 || iPage >= PageCount())
            return;
        m_iPage = iPage;
        m_iHot = SM3H_NONE;
        if (m_iSel >= VisibleCount())
            m_iSel = VisibleCount() - 1;
        InvalidateRect(NULL, FALSE);
        AccNotifyFocus();
    }

    /* An arrow inside the grid, as the reference moves: Up past the first row goes
       to the search box, Down past the last row turns the page in the same column,
       Left and Right run through the cells in reading order and across pages */
    VOID MoveSel(int dx, int dy)
    {
        int cVisible = VisibleCount();
        if (cVisible == 0 || m_iSel < 0)
            return;

        int col = m_iSel % SM3_GRID_COLS, row = m_iSel / SM3_GRID_COLS;
        int cRows = (cVisible + SM3_GRID_COLS - 1) / SM3_GRID_COLS;

        if (dy < 0 && row == 0)
        {
            SetFocusZone(SM3F_SEARCH);
            return;
        }
        if (dy > 0 && (row == cRows - 1 || m_iSel + SM3_GRID_COLS >= cVisible))
        {
            if (m_iPage + 1 < PageCount())
            {
                TurnPage(1);
                m_iSel = col < VisibleCount() ? col : VisibleCount() - 1;
                InvalidateRect(NULL, FALSE);
            }
            return;
        }
        if (dx > 0 && m_iSel == cVisible - 1)
        {
            if (m_iPage + 1 < PageCount())
            {
                TurnPage(1);
                m_iSel = 0;
                InvalidateRect(NULL, FALSE);
            }
            return;
        }
        if (dx < 0 && m_iSel == 0)
        {
            if (m_iPage > 0)
            {
                TurnPage(-1);
                m_iSel = VisibleCount() - 1;
                InvalidateRect(NULL, FALSE);
            }
            return;
        }

        int iNew = m_iSel + dx + dy * SM3_GRID_COLS;
        if (iNew < 0)
            iNew = 0;
        if (iNew >= cVisible)
            iNew = cVisible - 1;
        m_iSel = iNew;
        InvalidateRect(NULL, FALSE);
        AccNotifyFocus();
    }

    VOID MoveZone(int &iSel, int d)
    {
        iSel += d;
        InvalidateRect(NULL, FALSE);
        AccNotifyFocus();
    }

    /* Keys the search box hands over; TRUE when the menu took the key */
    BOOL OnEditKey(UINT vk)
    {
        BOOL bShift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

        switch (vk)
        {
            case VK_ESCAPE:
                if (m_bJump)
                {
                    m_bJump = FALSE;
                    InvalidateRect(NULL, FALSE);
                }
                else if (m_bAllApps)
                {
                    ShowMain();
                }
                else
                {
                    Hide();
                }
                return TRUE;
            case VK_TAB:
                if (m_bSearch)
                    SetFocusZone(m_iFocus == SM3F_SEARCH ? SM3F_USER : SM3F_SEARCH);
                else
                    SetFocusZone(NextFocusZone(m_iFocus, bShift ? -1 : 1));
                return TRUE;
            case VK_F10:
                if (!bShift)
                    return FALSE;
                /* fall through */
            case VK_APPS:
                if (m_iFocus == SM3F_LIST && !m_bJump && m_iRowSel >= 0 && (SIZE_T)m_iRowSel < m_Rows.GetCount() &&
                    m_Rows[m_iRowSel].pEntry && m_Rows[m_iRowSel].Kind != SM3R_FOLDER)
                {
                    RECT rc = RowRect(m_iRowSel);
                    POINT pt = { rc.left + Sc(SM3_ROW_ICON + 24), (rc.top + rc.bottom) / 2 };
                    ClientToScreen(&pt);
                    CStringW Path = m_Rows[m_iRowSel].pEntry->Path;
                    ShowItemContextMenu(Path, pt);
                }
                else if (m_iFocus == SM3F_PINS && m_iSel >= 0 && m_iSel < VisibleCount())
                {
                    RECT rc = CellRect(m_iSel);
                    POINT pt = { (rc.left + rc.right) / 2, rc.top + Sc(SM3_CELL_LABEL_Y) };
                    ClientToScreen(&pt);
                    ShowPinContextMenu(m_iSel, pt);
                }
                return TRUE;
        }

        if (m_iFocus == SM3F_SEARCH && m_bSearch)
        {
            /* While searching the caret stays in the box: arrows walk the results, Enter opens */
            switch (vk)
            {
                case VK_DOWN:
                    MoveResult(1);
                    return TRUE;
                case VK_UP:
                    MoveResult(-1);
                    return TRUE;
                case VK_RETURN:
                    LaunchResult(m_iResSel);
                    return TRUE;
            }
            return FALSE;
        }

        if (m_iFocus == SM3F_SEARCH)
        {
            /* The edit keeps its caret keys; Down leaves it */
            if (vk == VK_DOWN)
            {
                SetFocusZone(NextFocusZone(SM3F_SEARCH, 1));
                return TRUE;
            }
            return FALSE;
        }

        if (m_iFocus == SM3F_LIST)
            return OnListKey(vk);

        BOOL bPins = (m_iFocus == SM3F_PINS);
        switch (vk)
        {
            case VK_LEFT:
                if (bPins) MoveSel(-1, 0);
                else if (m_iFocus == SM3F_REC && m_iRecSel > 0) MoveZone(m_iRecSel, -1);
                else if (m_iFocus == SM3F_PLACES && m_iPlaceSel > 0) MoveZone(m_iPlaceSel, -1);
                else if (m_iFocus == SM3F_PLACES) SetFocusZone(SM3F_USER);
                else if (m_iFocus == SM3F_POWER && m_cPlaces)
                {
                    m_iPlaceSel = m_cPlaces - 1;
                    SetFocusZone(SM3F_PLACES);
                }
                else if (m_iFocus == SM3F_POWER) SetFocusZone(SM3F_USER);
                else SetFocusZone(NextFocusZone(m_iFocus, -1));
                return TRUE;
            case VK_RIGHT:
                if (bPins) MoveSel(1, 0);
                else if (m_iFocus == SM3F_REC && m_iRecSel + 1 < RecCount()) MoveZone(m_iRecSel, 1);
                else if (m_iFocus == SM3F_USER && m_cPlaces)
                {
                    m_iPlaceSel = 0;
                    SetFocusZone(SM3F_PLACES);
                }
                else if (m_iFocus == SM3F_PLACES && m_iPlaceSel + 1 < m_cPlaces) MoveZone(m_iPlaceSel, 1);
                else if (m_iFocus == SM3F_USER || m_iFocus == SM3F_PLACES) SetFocusZone(SM3F_POWER);
                else SetFocusZone(NextFocusZone(m_iFocus, 1));
                return TRUE;
            case VK_UP:
                if (bPins) MoveSel(0, -1);
                else if (m_iFocus == SM3F_REC && m_iRecSel >= 2) MoveZone(m_iRecSel, -2);
                else SetFocusZone(NextFocusZone(m_iFocus, -1));
                return TRUE;
            case VK_DOWN:
                if (bPins) MoveSel(0, 1);
                else if (m_iFocus == SM3F_REC && m_iRecSel + 2 < RecCount()) MoveZone(m_iRecSel, 2);
                else SetFocusZone(NextFocusZone(m_iFocus, 1));
                return TRUE;
            case VK_PRIOR:
                if (bPins) TurnPage(-1);
                return TRUE;
            case VK_NEXT:
                if (bPins) TurnPage(1);
                return TRUE;
            case VK_HOME:
                if (bPins) { m_iSel = 0; InvalidateRect(NULL, FALSE); AccNotifyFocus(); }
                return TRUE;
            case VK_END:
                if (bPins) { m_iSel = VisibleCount() - 1; InvalidateRect(NULL, FALSE); AccNotifyFocus(); }
                return TRUE;
            case VK_RETURN:
            case VK_SPACE:
                if (bPins)
                    LaunchPin(m_iSel);
                else if (m_iFocus == SM3F_POWER)
                    ShowPowerMenu();
                else if (m_iFocus == SM3F_ALLAPPS && m_bAllApps)
                    ShowMain();
                else if (m_iFocus == SM3F_ALLAPPS)
                    ShowAllApps(TRUE);
                else if (m_iFocus == SM3F_USER)
                    ShowUserMenu();
                else if (m_iFocus == SM3F_REC)
                    LaunchRec(m_iRecSel);
                else if (m_iFocus == SM3F_PLACES)
                    OpenPlace(m_iPlaceSel);
                return TRUE;
        }
        return FALSE;
    }

    VOID DrawFocus(HDC hdc)
    {
        RECT rc;

        switch (m_iFocus)
        {
            case SM3F_PINS:
                if (m_bSearch || m_iSel < 0 || m_iSel >= VisibleCount())
                    return;
                rc = CellRect(m_iSel);
                break;
            case SM3F_LIST:
                if (m_bJump)
                {
                    rc = JumpRect(m_iJumpSel);
                    break;
                }
                if (m_iRowSel < 0 || (SIZE_T)m_iRowSel >= m_Rows.GetCount())
                    return;
                rc = RowRect(m_iRowSel);
                if (rc.top < m_rcList.top || rc.bottom > m_rcList.bottom)
                    return;
                break;
            case SM3F_ALLAPPS:
                rc = m_rcAllApps;
                InflateRect(&rc, Sc(4), Sc(4));
                break;
            case SM3F_MORE:
                rc = m_rcMore;
                InflateRect(&rc, Sc(4), Sc(4));
                break;
            case SM3F_USER:
                rc = m_rcUser;
                rc.right = m_rcName.right;
                InflateRect(&rc, Sc(6), Sc(6));
                break;
            case SM3F_POWER:
                rc = m_rcPower;
                break;
            case SM3F_REC:
                if (m_bSearch || m_iRecSel >= RecCount())
                    return;
                rc = RecRect(m_iRecSel);
                break;
            case SM3F_PLACES:
                if (m_iPlaceSel >= m_cPlaces)
                    return;
                rc = PlaceRect(m_iPlaceSel);
                break;
            default:
                return;
        }

        /* The reference ring is the text colour, 2 px, on the cell edge */
        HPEN hPen = CreatePen(PS_SOLID, Sc(2), g_SM3Pal.Text);
        HGDIOBJ hPenOld = SelectObject(hdc, hPen);
        HGDIOBJ hbrOld = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, Sc(SM3_CELL_RADIUS) * 2, Sc(SM3_CELL_RADIUS) * 2);
        SelectObject(hdc, hbrOld);
        SelectObject(hdc, hPenOld);
        DeleteObject(hPen);
    }

    int HitTest(POINT pt)
    {
        for (int i = 0; i < m_cPlaces; i++)
        {
            RECT rc = PlaceRect(i);
            if (PtInRect(&rc, pt))
                return SM3H_PLACE0 + i;
        }
        if (m_bSearch)
        {
            for (SIZE_T i = 0; i < m_ResRects.GetCount(); i++)
            {
                if (PtInRect(&m_ResRects[i], pt))
                    return SM3H_RES0 + (int)i;
            }
            if (PtInRect(&m_rcPower, pt))
                return SM3H_POWER;
            if (PtInRect(&m_rcUser, pt) || PtInRect(&m_rcName, pt))
                return SM3H_USER;
            return SM3H_NONE;
        }
        if (m_bAllApps)
        {
            if (PtInRect(&m_rcAllApps, pt))
                return SM3H_BACK;
            if (PtInRect(&m_rcList, pt))
            {
                if (m_bJump)
                {
                    for (int i = 0; i < SM3_JUMP_CELLS; i++)
                    {
                        RECT rc = JumpRect(i);
                        if (PtInRect(&rc, pt))
                            return GroupPresent(SM3JumpGroup(i)) ? SM3H_JUMP0 + i : SM3H_NONE;
                    }
                    return SM3H_NONE;
                }
                int iRow = (pt.y - m_rcList.top + m_iScroll) / RowH();
                if (iRow >= 0 && (SIZE_T)iRow < m_Rows.GetCount())
                    return SM3H_ROW0 + iRow;
                return SM3H_NONE;
            }
            if (PtInRect(&m_rcPower, pt))
                return SM3H_POWER;
            if (PtInRect(&m_rcUser, pt) || PtInRect(&m_rcName, pt))
                return SM3H_USER;
            return SM3H_NONE;
        }
        if (PtInRect(&m_rcGrid, pt))
        {
            int col = (pt.x - m_rcGrid.left) / Sc(SM3_CELL_W);
            int row = (pt.y - m_rcGrid.top) / Sc(SM3_CELL_H);
            int i = row * SM3_GRID_COLS + col;
            if (col < SM3_GRID_COLS && i < VisibleCount())
                return SM3H_PIN0 + i;
            return SM3H_NONE;
        }
        if (PtInRect(&m_rcAllApps, pt))
            return SM3H_ALLAPPS;
        if (ShowRecommended() && PtInRect(&m_rcMore, pt))
            return SM3H_MORE;
        for (int i = 0; i < RecCount(); i++)
        {
            RECT rc = RecRect(i);
            if (PtInRect(&rc, pt))
                return SM3H_REC0 + i;
        }
        if (PtInRect(&m_rcPower, pt))
            return SM3H_POWER;
        if (PtInRect(&m_rcUser, pt) || PtInRect(&m_rcName, pt))
            return SM3H_USER;
        return SM3H_NONE;
    }

    VOID ShowPowerMenu()
    {
        HMENU hMenu = CreatePopupMenu();
        if (!hMenu)
            return;

        if (StartMenuPower_IsCommandAllowed(SM2F_SLEEP))
            AppendMenuW(hMenu, MF_STRING, SM2F_SLEEP, SM2Str(IDS_SM2_SLEEP));
        if (StartMenuPower_IsCommandAllowed(SM2F_HIBERNATE))
            AppendMenuW(hMenu, MF_STRING, SM2F_HIBERNATE, SM2Str(IDS_SM2_HIBERNATE));
        if (StartMenuPower_IsCommandAllowed(SM2F_SHUTDOWN))
            AppendMenuW(hMenu, MF_STRING, SM2F_SHUTDOWN, SM2Str(IDS_SM2_SHUTDOWN));
        if (StartMenuPower_IsCommandAllowed(SM2F_RESTART))
            AppendMenuW(hMenu, MF_STRING, SM2F_RESTART, SM2Str(IDS_SM2_RESTART));

        POINT pt = { m_rcPower.right, m_rcPower.top };
        ClientToScreen(&pt);

        m_bInMenu = TRUE;
        int nCmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_NONOTIFY,
                                  pt.x, pt.y, 0, m_hWnd, NULL);
        m_bInMenu = FALSE;
        DestroyMenu(hMenu);

        if (m_bDestroyPending)
        {
            StartMenu3DestroyInstance(this);
            return;
        }

        if (nCmd)
        {
            Hide();
            StartMenuPower_DoCommand(m_hwndTray, nCmd);
        }
        else if (::GetForegroundWindow() != m_hWnd)
        {
            Hide();
        }
    }

    /* The account flyout: account settings, then lock and sign out */
    VOID ShowUserMenu()
    {
        enum { SM3U_ACCOUNT = 0x100 };
        HMENU hMenu = CreatePopupMenu();
        if (!hMenu)
            return;

        AppendMenuW(hMenu, MF_STRING, SM3U_ACCOUNT, SM2Str(IDS_SM3_ACCOUNTSETTINGS));
        AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
        if (StartMenuPower_IsCommandAllowed(SM2F_LOCK))
            AppendMenuW(hMenu, MF_STRING, SM2F_LOCK, SM2Str(IDS_SM2_LOCK));
        if (StartMenuPower_IsCommandAllowed(SM2F_LOGOFF))
            AppendMenuW(hMenu, MF_STRING, SM2F_LOGOFF, SM2Str(IDS_SM3_SIGNOUT));

        POINT pt = { m_rcUser.left, m_rcUser.top };
        ClientToScreen(&pt);

        m_bInMenu = TRUE;
        int nCmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_NONOTIFY,
                                  pt.x, pt.y, 0, m_hWnd, NULL);
        m_bInMenu = FALSE;
        DestroyMenu(hMenu);

        if (m_bDestroyPending)
        {
            StartMenu3DestroyInstance(this);
            return;
        }

        if (nCmd == SM3U_ACCOUNT)
        {
            Hide();
            ShellExecuteW(NULL, NULL, L"ms-settings:yourinfo", NULL, NULL, SW_SHOWNORMAL);
        }
        else if (nCmd)
        {
            Hide();
            StartMenuPower_DoCommand(m_hwndTray, nCmd);
        }
        else if (::GetForegroundWindow() != m_hWnd)
        {
            Hide();
        }
    }

    /* Painting */

    VOID DrawTextAt(HDC hdc, HFONT hFont, COLORREF cr, LPCWSTR psz, const RECT *prc, UINT uFmt)
    {
        HGDIOBJ hOld = SelectObject(hdc, hFont);
        RECT rc = *prc;
        SetTextColor(hdc, cr);
        DrawTextW(hdc, psz, -1, &rc, uFmt | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(hdc, hOld);
    }

    VOID DrawSearchPill(HDC hdc)
    {
        HPEN hPen = CreatePen(PS_SOLID, 1, g_SM3Pal.SearchBorder);
        HBRUSH hbr = CreateSolidBrush(g_SM3Pal.SearchFill);
        HGDIOBJ hPenOld = SelectObject(hdc, hPen);
        HGDIOBJ hbrOld = SelectObject(hdc, hbr);
        int r = m_rcSearch.bottom - m_rcSearch.top;
        RoundRect(hdc, m_rcSearch.left, m_rcSearch.top, m_rcSearch.right, m_rcSearch.bottom, r, r);
        SelectObject(hdc, hbrOld);
        SelectObject(hdc, hPenOld);
        DeleteObject(hbr);
        DeleteObject(hPen);

        /* Magnifier: a ring and a handle towards the bottom right */
        int cx = m_rcSearch.left + Sc(SM3_SEARCH_GLYPH_X);
        int cy = (m_rcSearch.top + m_rcSearch.bottom) / 2 - Sc(1);
        int rad = Sc(5);
        hPen = CreatePen(PS_SOLID, Sc(2), g_SM3Pal.Accent);
        hPenOld = SelectObject(hdc, hPen);
        hbrOld = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Ellipse(hdc, cx - rad, cy - rad, cx + rad + 1, cy + rad + 1);
        MoveToEx(hdc, cx + rad - Sc(1), cy + rad - Sc(1), NULL);
        LineTo(hdc, cx + rad + Sc(4), cy + rad + Sc(4));
        SelectObject(hdc, hbrOld);
        SelectObject(hdc, hPenOld);
        DeleteObject(hPen);
    }

    /* The small "text >" buttons on the section header lines (All apps, More) */
    VOID DrawChevronButton(HDC hdc, const RECT &rcButton, UINT idsText, BOOL bHot, BOOL bBack = FALSE)
    {
        HPEN hPen = CreatePen(PS_SOLID, 1, g_SM3Pal.ButtonBorder);
        HBRUSH hbr = CreateSolidBrush(bHot ? g_SM3Pal.HotFill : g_SM3Pal.ButtonFill);
        HGDIOBJ hPenOld = SelectObject(hdc, hPen);
        HGDIOBJ hbrOld = SelectObject(hdc, hbr);
        RoundRect(hdc, rcButton.left, rcButton.top, rcButton.right, rcButton.bottom, Sc(8), Sc(8));
        SelectObject(hdc, hbrOld);
        SelectObject(hdc, hPenOld);
        DeleteObject(hbr);
        DeleteObject(hPen);

        RECT rc = rcButton;
        rc.left += Sc(bBack ? 24 : 12);
        rc.right -= Sc(bBack ? 8 : 20);
        DrawTextAt(hdc, m_hFontSmall, g_SM3Pal.Text, SM2Str(idsText), &rc, DT_LEFT | DT_VCENTER);

        /* Chevron: after the text, or before it on Back */
        int cy = (rcButton.top + rcButton.bottom) / 2;
        hPen = CreatePen(PS_SOLID, 1, g_SM3Pal.Text);
        hPenOld = SelectObject(hdc, hPen);
        if (bBack)
        {
            int x = rcButton.left + Sc(14);
            MoveToEx(hdc, x, cy - Sc(4), NULL);
            LineTo(hdc, x - Sc(4), cy);
            LineTo(hdc, x + 1, cy + Sc(5));
        }
        else
        {
            int x = rcButton.right - Sc(14);
            MoveToEx(hdc, x, cy - Sc(4), NULL);
            LineTo(hdc, x + Sc(4), cy);
            LineTo(hdc, x - 1, cy + Sc(5));
        }
        SelectObject(hdc, hPenOld);
        DeleteObject(hPen);
    }

    VOID DrawAvatar(HDC hdc)
    {
        HBRUSH hbr = CreateSolidBrush(g_SM3Pal.AvatarBg);
        HGDIOBJ hbrOld = SelectObject(hdc, hbr);
        HGDIOBJ hPenOld = SelectObject(hdc, GetStockObject(NULL_PEN));
        Ellipse(hdc, m_rcUser.left, m_rcUser.top, m_rcUser.right + 1, m_rcUser.bottom + 1);
        SelectObject(hdc, hbrOld);
        DeleteObject(hbr);

        /* Head and shoulders, clipped to the circle */
        HRGN hrgn = CreateEllipticRgn(m_rcUser.left, m_rcUser.top, m_rcUser.right + 1, m_rcUser.bottom + 1);
        SaveDC(hdc);
        SelectClipRgn(hdc, hrgn);
        hbr = CreateSolidBrush(g_SM3Pal.AvatarFg);
        hbrOld = SelectObject(hdc, hbr);
        int d = m_rcUser.right - m_rcUser.left;
        int cx = (m_rcUser.left + m_rcUser.right) / 2;
        int headR = d * 17 / 100;
        int headCy = m_rcUser.top + d * 38 / 100;
        Ellipse(hdc, cx - headR, headCy - headR, cx + headR + 1, headCy + headR + 1);
        int bodyR = d * 32 / 100;
        int bodyTop = headCy + headR + Sc(2);
        Ellipse(hdc, cx - bodyR, bodyTop, cx + bodyR + 1, bodyTop + bodyR * 2);
        SelectObject(hdc, hbrOld);
        DeleteObject(hbr);
        RestoreDC(hdc, -1);
        DeleteObject(hrgn);
        SelectObject(hdc, hPenOld);
    }

    VOID DrawPowerButton(HDC hdc)
    {
        if (m_iHot == SM3H_POWER)
        {
            HBRUSH hbr = CreateSolidBrush(g_SM3Pal.HotFill);
            HGDIOBJ hbrOld = SelectObject(hdc, hbr);
            HGDIOBJ hPenOld = SelectObject(hdc, GetStockObject(NULL_PEN));
            RoundRect(hdc, m_rcPower.left, m_rcPower.top, m_rcPower.right + 1, m_rcPower.bottom + 1, Sc(8), Sc(8));
            SelectObject(hdc, hPenOld);
            SelectObject(hdc, hbrOld);
            DeleteObject(hbr);
        }

        /* Power glyph: an open ring with the stem through the gap at the top */
        int x0 = Sc(SM3_POWER_X), y0 = FromBottom(SM3_POWER_Y), d = Sc(SM3_POWER_D);
        int cx = x0 + d / 2, cy = y0 + d / 2;
        HPEN hPen = CreatePen(PS_SOLID, Sc(2), g_SM3Pal.Text);
        HGDIOBJ hPenOld = SelectObject(hdc, hPen);
        HGDIOBJ hbrOld = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        SetArcDirection(hdc, AD_CLOCKWISE);
        Arc(hdc, x0 + 1, y0 + 1, x0 + d, y0 + d,
            cx + d * 3 / 10, y0, cx - d * 3 / 10, y0);
        MoveToEx(hdc, cx, y0 - 1, NULL);
        LineTo(hdc, cx, cy);
        SelectObject(hdc, hbrOld);
        SelectObject(hdc, hPenOld);
        DeleteObject(hPen);
    }

    LRESULT OnPaint(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(&ps);
        RECT rc;
        GetClientRect(&rc);

        HDC hdcMem = CreateCompatibleDC(hdc);
        HBITMAP hbm = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
        HGDIOBJ hbmOld = SelectObject(hdcMem, hbm);
        SetBkMode(hdcMem, TRANSPARENT);

        HBRUSH hbr = CreateSolidBrush(g_SM3Pal.MenuBg);
        FillRect(hdcMem, &rc, hbr);
        DeleteObject(hbr);

        RECT rcBottom = { 0, FromBottom(SM3_BOTTOM_Y), rc.right, rc.bottom };
        hbr = CreateSolidBrush(g_SM3Pal.BottomBg);
        FillRect(hdcMem, &rcBottom, hbr);
        DeleteObject(hbr);

        RECT rcSep = { 1, FromBottom(SM3_SEPARATOR_Y), rc.right - 1, FromBottom(SM3_SEPARATOR_Y) + 1 };
        hbr = CreateSolidBrush(g_SM3Pal.Sep);
        FillRect(hdcMem, &rcSep, hbr);
        DeleteObject(hbr);

        DrawSearchPill(hdcMem);

        if (m_bSearch)
            DrawResults(hdcMem);
        else
            DrawHome(hdcMem);
        DrawAvatar(hdcMem);
        DrawTextAt(hdcMem, m_hFontText, g_SM3Pal.Text, m_szUser, &m_rcName, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        DrawPowerButton(hdcMem);
        DrawPlaces(hdcMem);
        DrawFocus(hdcMem);

        /* Border, inside the rounded region */
        HPEN hPen = CreatePen(PS_SOLID, 1, g_SM3Pal.Border);
        HGDIOBJ hPenOld = SelectObject(hdcMem, hPen);
        HGDIOBJ hbrOld = SelectObject(hdcMem, GetStockObject(NULL_BRUSH));
        RoundRect(hdcMem, 0, 0, rc.right, rc.bottom, Sc(SM3_RADIUS) * 2, Sc(SM3_RADIUS) * 2);
        SelectObject(hdcMem, hbrOld);
        SelectObject(hdcMem, hPenOld);
        DeleteObject(hPen);

        BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcMem, 0, 0, SRCCOPY);
        SelectObject(hdcMem, hbmOld);
        DeleteObject(hbm);
        DeleteDC(hdcMem);
        EndPaint(&ps);
        if (m_AnimPhase == SM3A_OPEN && m_AnimT0 == 0)
            m_AnimT0 = GetTickCount64();
        return 0;
    }

    /* The pinned view: Pinned, Recommended and All apps */
    VOID DrawHome(HDC hdcMem)
    {
        RECT rcText;
        SetRect(&rcText, Sc(SM3_HEADER_X), Sc(SM3_PINNED_Y) - Sc(4), m_rcAllApps.left, Sc(SM3_PINNED_Y) + Sc(18));
        if (m_bAllApps)
        {
            DrawTextAt(hdcMem, m_hFontHeader, g_SM3Pal.Text, SM2Str(IDS_SM3_ALLAPPS), &rcText, DT_LEFT | DT_TOP);
            DrawChevronButton(hdcMem, m_rcAllApps, IDS_SM3_BACK, m_iHot == SM3H_BACK, TRUE);
            DrawAllApps(hdcMem);
            return;
        }

        DrawTextAt(hdcMem, m_hFontHeader, g_SM3Pal.Text, SM2Str(IDS_SM3_PINNED), &rcText, DT_LEFT | DT_TOP);

        /* Recommended: left out when its three switches are off or the monitor clamps
           the menu; with nothing to list it is header and More button, as on a new profile */
        if (ShowRecommended())
        {
            SetRect(&rcText, Sc(SM3_HEADER_X), Sc(SM3_RECOMMENDED_Y) - Sc(4), m_rcMore.left, Sc(SM3_RECOMMENDED_Y) + Sc(18));
            DrawTextAt(hdcMem, m_hFontHeader, g_SM3Pal.Text, SM2Str(IDS_SM3_RECOMMENDED), &rcText, DT_LEFT | DT_TOP);
            DrawChevronButton(hdcMem, m_rcMore, IDS_SM3_MORE, m_iHot == SM3H_MORE);
            DrawRecommended(hdcMem);
        }

        DrawPins(hdcMem);
        DrawChevronButton(hdcMem, m_rcAllApps, IDS_SM3_ALLAPPS, m_iHot == SM3H_ALLAPPS);
    }

    LRESULT OnEraseBkgnd(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        return 1;
    }

    /* The search box: cue text while empty, Esc closes the menu */
    static LRESULT CALLBACK EditSubclassProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
                                             UINT_PTR uIdSubclass, DWORD_PTR dwRefData)
    {
        CStartMenu3Wnd *pThis = (CStartMenu3Wnd *)dwRefData;

        switch (uMsg)
        {
            case WM_KEYDOWN:
                if (pThis->OnEditKey((UINT)wParam))
                    return 0;
                break;

            case WM_PAINT:
            {
                LRESULT lRet = DefSubclassProc(hwnd, uMsg, wParam, lParam);
                if (::GetWindowTextLengthW(hwnd) == 0)
                {
                    HDC hdc = ::GetDC(hwnd);
                    if (hdc)
                    {
                        RECT rc;
                        ::GetClientRect(hwnd, &rc);
                        SetBkMode(hdc, TRANSPARENT);
                        pThis->DrawTextAt(hdc, pThis->m_hFontText, g_SM3Pal.Cue,
                                          SM2Str(IDS_SM3_SEARCH), &rc, DT_LEFT | DT_VCENTER);
                        ::ReleaseDC(hwnd, hdc);
                    }
                }
                return lRet;
            }

            case WM_CHAR:
                if (wParam == L'\t' || wParam == L'\r')
                    return 0;   /* taken as keys above; keep the edit quiet */
                if (pThis->m_iFocus != SM3F_SEARCH)
                {
                    if (wParam == L' ')
                        return 0;   /* Space acted on the focused element */
                    if (wParam >= L' ')
                        pThis->SetFocusZone(SM3F_SEARCH);   /* typing goes to the search box */
                }
                /* fall through */
            case WM_KEYUP:
                if (::GetWindowTextLengthW(hwnd) <= 1)
                    ::InvalidateRect(hwnd, NULL, TRUE);
                break;
        }
        return DefSubclassProc(hwnd, uMsg, wParam, lParam);
    }

    LRESULT OnCreate(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        m_iDpi = (int)ShellGetDpiForWindow(m_hWnd);
        if (m_iDpi <= 0)
            m_iDpi = 96;
        m_size.cx = MenuW();
        m_size.cy = MenuH();

        BuildFonts();
        SM3SelectPalette();
        m_bFrame = ShellFrame::Startup();

        if (!GetCurrentLoggedOnUserName(m_szUser, _countof(m_szUser)))
            StringCchCopyW(m_szUser, _countof(m_szUser), L"User");

        m_hwndEdit = CreateWindowExW(0, L"EDIT", L"",
                                     WS_CHILD | ES_AUTOHSCROLL | ES_LEFT,
                                     0, 0, 10, 10,
                                     m_hWnd, (HMENU)(INT_PTR)SM3_IDC_SEARCH,
                                     hExplorerInstance, NULL);
        if (m_hwndEdit)
        {
            ::SendMessageW(m_hwndEdit, WM_SETFONT, (WPARAM)m_hFontText, FALSE);
            SetWindowSubclass(m_hwndEdit, EditSubclassProc, 1, (DWORD_PTR)this);
        }

        Layout();
        ApplyRegion();
        ReloadPins();

        SHFILEINFOW sfi = { 0 };
        WCHAR szWindows[MAX_PATH];
        if (!GetWindowsDirectoryW(szWindows, _countof(szWindows)))
            StringCchCopyW(szWindows, _countof(szWindows), L"C:\\");
        m_himlLarge = (HIMAGELIST)SHGetFileInfoW(szWindows, 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_LARGEICON);
        m_Apps.Initialize(m_hWnd, WM_SM3_APPSCHANGED);
        return 0;
    }

    /* A newer build of the index: the open page takes it, a hidden one waits */
    LRESULT OnAppsChanged(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        if (m_bAllApps)
        {
            RefreshRows();
            InvalidateRect(NULL, FALSE);
        }
        else
        {
            ReleaseApps();
            if (IsMenuVisible())
            {
                BuildRecommended();
                InvalidateRect(NULL, FALSE);
            }
        }
        return 0;
    }

    LRESULT OnDestroy(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        KillTimer(SM3_TIMER_ANIM);
        if (m_hwndEdit)
        {
            RemoveWindowSubclass(m_hwndEdit, EditSubclassProc, 1);
            m_hwndEdit = NULL;
        }
        DestroyFonts();
        FreePins();
        FreeRecommended();
        if (m_bFrame)
        {
            ShellFrame::Shutdown();
            m_bFrame = FALSE;
        }
        ReleaseApps();
        m_Apps.Shutdown();
        return 0;
    }

    LRESULT OnThemeChanged(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        SM3SelectPalette();
        InvalidateRect(NULL, TRUE);
        return 0;
    }

    /* Monitor DPI or display layout changed: rebuild the scaled resources */
    LRESULT OnDpiChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        bHandled = FALSE;

        int iNewDpi = (int)ShellGetDpiForWindow(m_hWnd);
        if (iNewDpi <= 0 || iNewDpi == m_iDpi)
            return 0;

        m_iDpi = iNewDpi;
        DestroyFonts();
        BuildFonts();
        if (m_hwndEdit)
            ::SendMessageW(m_hwndEdit, WM_SETFONT, (WPARAM)m_hFontText, TRUE);
        /* Full design size until the next Popup clamps it to the monitor again */
        m_size.cx = MenuW();
        m_size.cy = MenuH();
        m_bClamped = FALSE;
        Layout();
        if (m_bSearch)
            LayoutResults();
        ApplyRegion();
        if (IsWindowVisible())
            SetWindowPos(NULL, 0, 0, m_size.cx, m_size.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(NULL, TRUE);
        return 0;
    }

    LRESULT OnTimer(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        if (wParam != SM3_TIMER_ANIM)
            return 0;

        if (m_AnimPhase == SM3A_OPEN && m_AnimT0 == 0)
            return 0;

        ULONGLONG now = GetTickCount64();
        double t = (double)(now - m_AnimT0) / (double)SM3_ANIM_MS;

        if (m_AnimPhase == SM3A_OPEN)
        {
            double p = SM3EaseOut(t);
            SetLayeredWindowAttributes(m_hWnd, 0, (BYTE)(255.0 * p), LWA_ALPHA);
            SetWindowPos(NULL, m_ptFinal.x + (int)(m_dxSlide * (1.0 - p)),
                         m_ptFinal.y + (int)(m_dySlide * (1.0 - p)), 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            if (t >= 1.0)
            {
                m_AnimPhase = SM3A_NONE;
                KillTimer(SM3_TIMER_ANIM);
            }
        }
        else if (m_AnimPhase == SM3A_CLOSE)
        {
            double p = SM3EaseIn(t);
            SetLayeredWindowAttributes(m_hWnd, 0, (BYTE)(255.0 * (1.0 - p)), LWA_ALPHA);
            SetWindowPos(NULL, m_ptFinal.x + (int)(m_dxSlide * p),
                         m_ptFinal.y + (int)(m_dySlide * p), 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            if (t >= 1.0)
            {
                KillTimer(SM3_TIMER_ANIM);
                FinishHide();
            }
        }
        else
        {
            KillTimer(SM3_TIMER_ANIM);
        }
        return 0;
    }

    LRESULT OnMouseMove(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        int iHot = HitTest(pt);

        if (!m_bTracking)
        {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, m_hWnd, 0 };
            TrackMouseEvent(&tme);
            m_bTracking = TRUE;
        }
        if (iHot != m_iHot)
        {
            m_iHot = iHot;
            InvalidateRect(NULL, FALSE);
        }
        return 0;
    }

    LRESULT OnMouseLeave(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        m_bTracking = FALSE;
        if (m_iHot != SM3H_NONE)
        {
            m_iHot = SM3H_NONE;
            InvalidateRect(NULL, FALSE);
        }
        return 0;
    }

    LRESULT OnLButtonDown(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        m_iPressed = HitTest(pt);
        if (m_iPressed == SM3H_NONE)
            ::SetFocus(m_hwndEdit);
        else if (SM3IsPlaceHit(m_iPressed) || SM3IsRecHit(m_iPressed))
            ;
        else if (m_iPressed >= SM3H_RES0)
        {
            m_iResSel = m_iPressed - SM3H_RES0;
            InvalidateRect(NULL, FALSE);
        }
        else if (SM3IsPinHit(m_iPressed))
        {
            m_iFocus = SM3F_PINS;
            m_iSel = m_iPressed - SM3H_PIN0;
        }
        else if (SM3IsRowHit(m_iPressed))
        {
            m_iFocus = SM3F_LIST;
            m_iRowSel = m_iPressed - SM3H_ROW0;
        }
        if (m_iPressed != SM3H_NONE)
            InvalidateRect(NULL, FALSE);
        return 0;
    }

    LRESULT OnLButtonUp(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        int iHit = HitTest(pt);
        int iPressed = m_iPressed;
        m_iPressed = SM3H_NONE;

        if (iHit != iPressed)
            return 0;

        if (iHit >= SM3H_RES0)
            LaunchResult(iHit - SM3H_RES0);
        else if (SM3IsPinHit(iHit))
            LaunchPin(iHit - SM3H_PIN0);
        else if (SM3IsRowHit(iHit))
            ActivateRow(iHit - SM3H_ROW0);
        else if (SM3IsJumpHit(iHit))
            JumpTo(iHit - SM3H_JUMP0);
        else if (iHit == SM3H_ALLAPPS)
            ShowAllApps(FALSE);
        else if (iHit == SM3H_BACK)
            ShowMain();
        else if (iHit == SM3H_POWER)
            ShowPowerMenu();
        else if (iHit == SM3H_USER)
            ShowUserMenu();
        else if (SM3IsPlaceHit(iHit))
            OpenPlace(iHit - SM3H_PLACE0);
        else if (SM3IsRecHit(iHit))
            LaunchRec(iHit - SM3H_REC0);
        else
            InvalidateRect(NULL, FALSE);
        return 0;
    }

    LRESULT OnRButtonUp(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        int iHit = HitTest(pt);

        if (SM3IsPinHit(iHit))
        {
            ClientToScreen(&pt);
            ShowPinContextMenu(iHit - SM3H_PIN0, pt);
        }
        else if (SM3IsRowHit(iHit))
        {
            const SM3ROW &Row = m_Rows[iHit - SM3H_ROW0];
            if (Row.pEntry && Row.Kind != SM3R_FOLDER)
            {
                /* The menu can rebuild the rows (a pin change), so it gets its own copy */
                CStringW Path = Row.pEntry->Path;
                ClientToScreen(&pt);
                ShowItemContextMenu(Path, pt);
            }
        }
        return 0;
    }

    LRESULT OnMouseWheel(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        if (m_bSearch)
            return 0;
        if (m_bAllApps)
        {
            if (!m_bJump)
                ScrollBy(-MulDiv(GET_WHEEL_DELTA_WPARAM(wParam), 3 * RowH(), WHEEL_DELTA));
            return 0;
        }
        TurnPage(GET_WHEEL_DELTA_WPARAM(wParam) < 0 ? 1 : -1);
        return 0;
    }

    LRESULT OnKeyDown(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        OnEditKey((UINT)wParam);
        return 0;
    }

    LRESULT OnContextMenuMessage(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        return StartMenuShellMenu_HandleMessage(m_ContextMenu2, m_ContextMenu3, uMsg, wParam, lParam, bHandled);
    }

    LRESULT OnActivate(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        if (LOWORD(wParam) == WA_INACTIVE && !m_bInMenu && IsMenuVisible())
        {
            m_LastDismiss = GetTickCount64();
            Hide();
        }
        return 0;
    }

    BOOL AccFocusRole(const RECT *prc, BOOL bFocus, BOOL bHot, LONG Role, LPCWSTR pszName, CAtlArray<SM3ACCITEM> &Items)
    {
        SM3ACCITEM Item;

        Item.Name = pszName;
        Item.rc = *prc;
        Item.Role = Role;
        Item.bFocus = bFocus;
        Item.bHot = bHot;
        Items.Add(Item);
        return TRUE;
    }

    /* What is on screen now, in reading order: search, content, user, power */
    VOID BuildAccItems(CAtlArray<SM3ACCITEM> &Items)
    {
        AccFocusRole(&m_rcSearch, m_iFocus == SM3F_SEARCH, FALSE, ROLE_SYSTEM_TEXT, SM2Str(IDS_SM3_SEARCH), Items);
        if (m_bSearch)
        {
            for (SIZE_T i = 0; i < m_ResRects.GetCount() && i < m_Results.GetCount(); i++)
                AccFocusRole(&m_ResRects[i], m_iFocus == SM3F_SEARCH && m_iResSel == (int)i,
                             m_iHot == SM3H_RES0 + (int)i, ROLE_SYSTEM_PUSHBUTTON, m_Search.Item(m_Results[i])->Name, Items);
        }
        else if (m_bAllApps)
        {
            AccFocusRole(&m_rcAllApps, m_iFocus == SM3F_ALLAPPS, m_iHot == SM3H_BACK, ROLE_SYSTEM_PUSHBUTTON,
                         SM2Str(IDS_SM3_BACK), Items);
            if (!m_bJump)
            {
                for (SIZE_T i = 0; i < m_Rows.GetCount(); i++)
                {
                    RECT rc = RowRect((int)i);
                    if (rc.top < m_rcList.top || rc.bottom > m_rcList.bottom || !m_Rows[i].pEntry)
                        continue;
                    AccFocusRole(&rc, m_iFocus == SM3F_LIST && m_iRowSel == (int)i, m_iHot == SM3H_ROW0 + (int)i,
                                 ROLE_SYSTEM_LISTITEM, m_Rows[i].pEntry->Name, Items);
                }
            }
        }
        else
        {
            for (int i = 0; i < VisibleCount(); i++)
            {
                RECT rc = CellRect(i);
                AccFocusRole(&rc, m_iFocus == SM3F_PINS && m_iSel == i, m_iHot == SM3H_PIN0 + i,
                             ROLE_SYSTEM_PUSHBUTTON, m_Pins[m_iPage * PerPage() + i].szName, Items);
            }
            if (ShowRecommended())
                AccFocusRole(&m_rcMore, m_iFocus == SM3F_MORE, m_iHot == SM3H_MORE, ROLE_SYSTEM_PUSHBUTTON,
                             SM2Str(IDS_SM3_MORE), Items);
            AccFocusRole(&m_rcAllApps, m_iFocus == SM3F_ALLAPPS, m_iHot == SM3H_ALLAPPS, ROLE_SYSTEM_PUSHBUTTON,
                         SM2Str(IDS_SM3_ALLAPPS), Items);
            for (int i = 0; i < RecCount(); i++)
            {
                RECT rc = RecRect(i);
                AccFocusRole(&rc, m_iFocus == SM3F_REC && m_iRecSel == i, m_iHot == SM3H_REC0 + i,
                             ROLE_SYSTEM_PUSHBUTTON, m_Rec[i].Name, Items);
            }
        }
        AccFocusRole(&m_rcUser, m_iFocus == SM3F_USER, m_iHot == SM3H_USER, ROLE_SYSTEM_PUSHBUTTON, m_szUser, Items);
        for (int i = 0; i < m_cPlaces; i++)
        {
            RECT rc = PlaceRect(i);
            AccFocusRole(&rc, m_iFocus == SM3F_PLACES && m_iPlaceSel == i, m_iHot == SM3H_PLACE0 + i,
                         ROLE_SYSTEM_PUSHBUTTON, SM2Str(g_SM3Places[m_Places[i]].idsName), Items);
        }
        AccFocusRole(&m_rcPower, m_iFocus == SM3F_POWER, m_iHot == SM3H_POWER, ROLE_SYSTEM_PUSHBUTTON,
                     SM2Str(IDS_SM2_SHUTDOWN), Items);
    }

    /* The focused item moved: tell clients (screen readers) which one */
    VOID AccNotifyFocus()
    {
        CAtlArray<SM3ACCITEM> Items;

        if (!m_hWnd || !IsWindowVisible())
            return;
        BuildAccItems(Items);
        for (SIZE_T i = 0; i < Items.GetCount(); i++)
        {
            if (Items[i].bFocus)
            {
                NotifyWinEvent(EVENT_OBJECT_FOCUS, m_hWnd, OBJID_CLIENT, (LONG)i + 1);
                return;
            }
        }
    }

    LRESULT OnGetObject(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        IAccessible *pStd = NULL;
        IAccessible *pAcc;
        LRESULT lr;

        if ((LONG)lParam != OBJID_CLIENT || FAILED(SM3AccWindow(m_hWnd, &pStd)))
        {
            bHandled = FALSE;
            return 0;
        }
        pAcc = new CSM3Acc(m_hWnd, pStd);       /* owns pStd */
        if (!pAcc)
        {
            pStd->Release();
            bHandled = FALSE;
            return 0;
        }
        lr = SM3AccLresult(wParam, pAcc);
        pAcc->Release();
        return lr;
    }

    LRESULT OnSetFocus(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        if (m_hwndEdit)
            ::SetFocus(m_hwndEdit);
        return 0;
    }

    LRESULT OnCtlColorEdit(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        HDC hdc = (HDC)wParam;
        if (!g_SM3EditBrush)
            SM3SelectPalette();
        SetTextColor(hdc, g_SM3Pal.Text);
        SetBkColor(hdc, g_SM3Pal.SearchFill);
        return (LRESULT)g_SM3EditBrush;
    }

    LRESULT OnSearchChange(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL &bHandled)
    {
        UpdateSearch();
        return 0;
    }

    LRESULT OnClose(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
    {
        Hide();
        return 0;
    }

    BEGIN_MSG_MAP(CStartMenu3Wnd)
        MESSAGE_HANDLER(WM_CREATE, OnCreate)
        MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
        MESSAGE_HANDLER(WM_THEMECHANGED, OnThemeChanged)
        MESSAGE_HANDLER(WM_SETTINGCHANGE, OnDpiChange)
        MESSAGE_HANDLER(WM_DISPLAYCHANGE, OnDpiChange)
        MESSAGE_HANDLER(WM_PAINT, OnPaint)
        MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
        MESSAGE_HANDLER(WM_TIMER, OnTimer)
        MESSAGE_HANDLER(WM_MOUSEMOVE, OnMouseMove)
        MESSAGE_HANDLER(WM_MOUSELEAVE, OnMouseLeave)
        MESSAGE_HANDLER(WM_LBUTTONDOWN, OnLButtonDown)
        MESSAGE_HANDLER(WM_LBUTTONUP, OnLButtonUp)
        MESSAGE_HANDLER(WM_RBUTTONUP, OnRButtonUp)
        MESSAGE_HANDLER(WM_MOUSEWHEEL, OnMouseWheel)
        MESSAGE_HANDLER(WM_KEYDOWN, OnKeyDown)
        MESSAGE_HANDLER(WM_INITMENUPOPUP, OnContextMenuMessage)
        MESSAGE_HANDLER(WM_DRAWITEM, OnContextMenuMessage)
        MESSAGE_HANDLER(WM_MEASUREITEM, OnContextMenuMessage)
        MESSAGE_HANDLER(WM_MENUCHAR, OnContextMenuMessage)
        MESSAGE_HANDLER(WM_ACTIVATE, OnActivate)
        MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
        MESSAGE_HANDLER(WM_GETOBJECT, OnGetObject)
        MESSAGE_HANDLER(WM_CTLCOLOREDIT, OnCtlColorEdit)
        COMMAND_HANDLER(SM3_IDC_SEARCH, EN_CHANGE, OnSearchChange)
        MESSAGE_HANDLER(WM_CLOSE, OnClose)
        MESSAGE_HANDLER(WM_SM3_APPSCHANGED, OnAppsChanged)
    END_MSG_MAP()
};

static CStartMenu3Wnd *g_pStartMenu3 = NULL;

static BOOL
SM3AccItems(HWND hwnd, CAtlArray<SM3ACCITEM> &Items)
{
    if (!g_pStartMenu3 || g_pStartMenu3->m_hWnd != hwnd)
        return FALSE;
    g_pStartMenu3->BuildAccItems(Items);
    return TRUE;
}

static VOID
SM3AccPress(HWND hwnd, const RECT *prc)
{
    LPARAM lp = MAKELPARAM((prc->left + prc->right) / 2, (prc->top + prc->bottom) / 2);

    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, lp);
    SendMessageW(hwnd, WM_LBUTTONUP, 0, lp);
}

HRESULT StartMenu3_Create(IN ITrayWindow *Tray, IN HWND hwndTray)
{
    if (g_pStartMenu3)
        return S_FALSE;

    CStartMenu3Wnd *pMenu = new CStartMenu3Wnd();
    if (!pMenu)
        return E_OUTOFMEMORY;

    if (!pMenu->Init(Tray, hwndTray))
    {
        delete pMenu;
        return E_FAIL;
    }

    g_pStartMenu3 = pMenu;
    return S_OK;
}

HRESULT StartMenu3_Popup(IN const RECT *prcStartBtn, IN UINT uPosition)
{
    if (!g_pStartMenu3)
        return E_FAIL;
    return g_pStartMenu3->Popup(prcStartBtn, uPosition);
}

VOID StartMenu3_Hide(VOID)
{
    if (g_pStartMenu3)
        g_pStartMenu3->Hide();
}

BOOL StartMenu3_IsVisible(VOID)
{
    return g_pStartMenu3 && g_pStartMenu3->IsMenuVisible();
}

VOID StartMenu3_PinsChanged(VOID)
{
    if (g_pStartMenu3)
        g_pStartMenu3->ReloadPins();
}

static VOID StartMenu3FinalRelease(CStartMenu3Wnd *pMenu)
{
    delete pMenu;

    /* The edit brush is shared: a host created meanwhile keeps it */
    if (!g_pStartMenu3 && g_SM3EditBrush)
    {
        DeleteObject(g_SM3EditBrush);
        g_SM3EditBrush = NULL;
    }
}

static VOID StartMenu3DestroyInstance(CStartMenu3Wnd *pMenu)
{
    if (pMenu->IsWindow())
    {
        /* Deleted from OnFinalMessage: inside DestroyWindow when no frame of
           the window is on the stack, else when the outermost one unwinds */
        pMenu->m_bDeleteOnFinal = TRUE;
        pMenu->Term();
    }
    else
    {
        StartMenu3FinalRelease(pMenu);
    }
}

VOID StartMenu3_Destroy(VOID)
{
    CStartMenu3Wnd *pMenu = g_pStartMenu3;

    g_pStartMenu3 = NULL;
    if (pMenu && !pMenu->DeferDestroy())
        StartMenu3DestroyInstance(pMenu);
}
