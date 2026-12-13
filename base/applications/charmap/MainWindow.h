#pragma once
#include "Catalog.h"
#include <atlwin.h>

class CCharMapWindow : public ATL::CDialogImpl<CCharMapWindow> {
public:
    enum { IDD=IDD_CHARMAP };
    int Create(HINSTANCE, int);
    BEGIN_MSG_MAP(CCharMapWindow)
        MESSAGE_HANDLER(WM_INITDIALOG, dispatch)
        MESSAGE_HANDLER(WM_COMMAND, dispatch)
        MESSAGE_HANDLER(WM_NOTIFY, dispatch)
        MESSAGE_HANDLER(WM_SIZE, dispatch)
        MESSAGE_HANDLER(WM_GETMINMAXINFO, dispatch)
        MESSAGE_HANDLER(WM_DPICHANGED, dispatch)
        MESSAGE_HANDLER(WM_TIMER, dispatch)
        MESSAGE_HANDLER(WM_CTLCOLORDLG, dispatch)
        MESSAGE_HANDLER(WM_CTLCOLORSTATIC, dispatch)
        MESSAGE_HANDLER(WM_CTLCOLOREDIT, dispatch)
        MESSAGE_HANDLER(WM_CTLCOLORLISTBOX, dispatch)
        MESSAGE_HANDLER(WM_SETTINGCHANGE, dispatch)
        MESSAGE_HANDLER(WM_SYSCOMMAND, dispatch)
        MESSAGE_HANDLER(WM_HELP, dispatch)
        MESSAGE_HANDLER(WM_CLOSE, dispatch)
    END_MSG_MAP()
    ~CCharMapWindow();
private:
    Catalog catalog;
    ATL::CComPtr<IAccPropServices> accessibility;
    ATL::CComPtr<IDWriteFactory> factory;
    ATL::CComPtr<IDWriteFontCollection> fonts;
    ATL::CRegKey settings;
    std::vector<UINT32> all, shown, favorites, recent;
    std::wstring family;
    HFONT glyphFont{}, previewFont{}, uiFont{};
    HBRUSH background{};
    UINT dpi=96;
    DWORD appearance=0;
    bool ready=false, dark=false, rebuilding=false, pendingSearch=false;
    int cmdShow=SW_SHOWNORMAL;
    int hot=-1;
    HWND item(int id) const { return ::GetDlgItem(m_hWnd,id); }
    LRESULT send(int id, UINT msg, WPARAM w=0, LPARAM l=0) const { return ::SendMessageW(item(id),msg,w,l); }
    std::wstring value(int id) const;
    int choice(int id) const { return static_cast<int>(send(id,CB_GETCURSEL)); }
    int add(int id,const std::wstring& text,LPARAM data=0);
    void init();
    void layout();
    void theme();
    void fontChanged();
    void scaleFonts();
    void groups();
    void filter();
    void preview();
    void insert();
    void jump();
    void copy();
    void favorite();
    std::vector<UINT32> readCollection(int kind);
    bool changeCollection(int kind,UINT32 cp,bool add);
    void help();
    int selected() const;
    LRESULT customDraw(LPNMLVCUSTOMDRAW cd);
    void track(int item);
    static LRESULT CALLBACK gridProc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
    LRESULT dispatch(UINT,WPARAM,LPARAM,BOOL&);
};
