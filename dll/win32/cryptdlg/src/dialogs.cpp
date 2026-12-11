// SPDX-License-Identifier: LGPL-2.1-or-later
// Based on the Wine cryptdlg (dlls/cryptdlg), Copyright 2008 Maarten Lankhorst.
#include "common.hpp"
#include <memory>
#include <vector>
using namespace cd;
HINSTANCE cd::module{};
BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID) {
  if (why == DLL_PROCESS_ATTACH)
    module = h;
  return TRUE;
}
namespace {
class DialogDpi {
  DPI_AWARENESS_CONTEXT previous;

public:
  explicit DialogDpi(HWND owner)
      : previous(SetThreadDpiAwarenessContext(
            owner ? GetWindowDpiAwarenessContext(owner)
                  : DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {}
  ~DialogDpi() {
    if (previous) {
      auto error = GetLastError();
      SetThreadDpiAwarenessContext(previous);
      SetLastError(error);
    }
  }
};
struct SelectUI {
  DWORD size;
  HWND owner;
  DWORD flags;
  const void *title;
  DWORD hide;
  const void *message;
  BOOL(WINAPI *filter)(PCCERT_CONTEXT, BOOL *, void *);
  BOOL(WINAPI *display)(PCCERT_CONTEXT, HWND, void *);
  void *data;
  DWORD count;
  HCERTSTORE *stores;
  DWORD otherCount;
  HCERTSTORE *others;
  DWORD pages;
  const void *page;
  HCERTSTORE selected;
};
static_assert(sizeof(SelectUI) == (sizeof(void *) == 8 ? 128 : 64));
// SelectUI mirrors CRYPTUI_SELECTCERTIFICATE_STRUCTA field for field; the SDK
// declaration of CryptUIDlgSelectCertificateA is used with a pointer cast.
static_assert(sizeof(SelectUI) == sizeof(CRYPTUI_SELECTCERTIFICATE_STRUCTA));
template <class S>
BOOL WINAPI filter(PCCERT_CONTEXT c, BOOL *initial, void *cookie) {
  auto &s = *static_cast<S *>(cookie);
  return boundary([&]() -> BOOL {
    if (s.szPurposeOid) {
      auto ext =
          CertFindExtension(szOID_ENHANCED_KEY_USAGE, c->pCertInfo->cExtension,
                            c->pCertInfo->rgExtension);
      if (ext) {
        auto eku = decode<CERT_ENHKEY_USAGE>(
            X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, ext->Value.pbData,
            ext->Value.cbData);
        bool match = false;
        for (DWORD i = 0; i < eku->cUsageIdentifier; i++)
          if (strcmp(s.szPurposeOid, eku->rgpszUsageIdentifier[i]) == 0)
            match = true;
        if (!match)
          return FALSE;
      }
    }
    if (s.pfnFilter && !s.pfnFilter(c, s.lCustData, 0, 0))
      return FALSE;
    if (initial)
      *initial = s.cCertContext == 1 && s.arrayCertContext[0] &&
                 CertCompareCertificate(X509_ASN_ENCODING, c->pCertInfo,
                                        s.arrayCertContext[0]->pCertInfo);
    return TRUE;
  });
}
template <class S> BOOL WINAPI display(PCCERT_CONTEXT c, HWND h, void *cookie) {
  auto &s = *static_cast<S *>(cookie);
  CRYPTUI_VIEWCERTIFICATE_STRUCTW v{sizeof(v)};
  v.hwndParent = h;
  v.pCertContext = c;
  v.cStores = s.cCertStore;
  v.rghStores = s.arrayCertStore;
  BOOL changed{};
  return CryptUIDlgViewCertificateW(&v, &changed);
}
struct PickerRow {
  cert context;
  std::wstring label;
};
struct Picker {
  CERT_SELECT_STRUCT_W *request;
  std::vector<PickerRow> rows;
  size_t index{};
  DWORD error{};
};
std::wstring certificateName(PCCERT_CONTEXT c, DWORD type, DWORD flags) {
  const auto size = CertGetNameStringW(c, type, flags, nullptr, nullptr, 0);
  checked(size != 0);
  std::wstring name(size, L'\0');
  checked(CertGetNameStringW(c, type, flags, nullptr, name.data(), size) ==
          size);
  name.resize(size - 1);
  return name;
}
INT_PTR CALLBACK pickerProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
  auto *state = reinterpret_cast<Picker *>(GetWindowLongPtrW(h, DWLP_USER));
  if (msg == WM_INITDIALOG) {
    state = reinterpret_cast<Picker *>(l);
    SetWindowLongPtrW(h, DWLP_USER, l);
    if (state->request->szTitle)
      SetWindowTextW(h, state->request->szTitle);
    auto list = GetDlgItem(h, SELCERT_CERTLIST);
    auto details = GetDlgItem(h, SELCERT_PROPERTIES);
    auto count = state->rows.size();
    SendMessageW(list, LB_INITSTORAGE, count, 0);
    HDC dc = GetDC(list);
    auto font = reinterpret_cast<HFONT>(SendMessageW(list, WM_GETFONT, 0, 0));
    HGDIOBJ old = dc && font ? SelectObject(dc, font) : nullptr;
    LONG width = 0;
    for (const auto &row : state->rows) {
      if (SendMessageW(list, LB_ADDSTRING, 0,
                       reinterpret_cast<LPARAM>(row.label.c_str())) < 0) {
        state->error = ERROR_NOT_ENOUGH_MEMORY;
        break;
      }
      SIZE size{};
      if (dc &&
          GetTextExtentPoint32W(dc, row.label.data(),
                                static_cast<int>(row.label.size()), &size))
        width = (std::max)(width, size.cx);
    }
    if (old)
      SelectObject(dc, old);
    if (dc)
      ReleaseDC(list, dc);
    if (state->error) {
      EndDialog(h, IDCANCEL);
      return TRUE;
    }
    SendMessageW(list, LB_SETHORIZONTALEXTENT, width + 8, 0);
    if (count)
      SendMessageW(list, LB_SETCURSEL, state->index, 0);
    EnableWindow(GetDlgItem(h, IDOK), count != 0);
    EnableWindow(details, count != 0);
    if (state->request->dwFlags & CSS_HIDE_PROPERTIES)
      ShowWindow(details, SW_HIDE);
    return TRUE;
  }
  if (!state)
    return FALSE;
  if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
    EndDialog(h, IDCANCEL);
    return TRUE;
  }
  if (msg != WM_COMMAND)
    return FALSE;
  auto id = LOWORD(w);
  if (id != IDOK && id != SELCERT_PROPERTIES &&
      !(id == SELCERT_CERTLIST && HIWORD(w) == LBN_DBLCLK))
    return FALSE;
  auto index = SendDlgItemMessageW(h, SELCERT_CERTLIST, LB_GETCURSEL, 0, 0);
  if (index < 0 || size_t(index) >= state->rows.size())
    return TRUE;
  state->index = static_cast<size_t>(index);
  if (id == SELCERT_PROPERTIES)
    display<CERT_SELECT_STRUCT_W>(state->rows[state->index].context.get(), h,
                                  state->request);
  else
    EndDialog(h, IDOK);
  return TRUE;
}
BOOL selectWide(CERT_SELECT_STRUCT_W *p) {
  return boundary([&]() -> BOOL {
    require(p && p->dwSize >= sizeof(*p) && p->arrayCertContext &&
            (!p->cCertStore || p->arrayCertStore));
    DialogDpi dpi(p->hwndParent);
    Picker state{p};
    store personal;
    auto sources = p->arrayCertStore;
    DWORD count = p->cCertStore;
    HCERTSTORE fallback{};
    if (!count) {
      personal.reset(CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                                   CERT_SYSTEM_STORE_CURRENT_USER |
                                       CERT_STORE_OPEN_EXISTING_FLAG |
                                       CERT_STORE_READONLY_FLAG,
                                   L"MY"));
      if (personal) {
        fallback = personal.get();
        sources = &fallback;
        count = 1;
      } else {
        auto error = GetLastError();
        require(error == ERROR_FILE_NOT_FOUND || error == CRYPT_E_NOT_FOUND,
                error);
      }
    }
    for (DWORD i = 0; i < count; ++i) {
      require(sources[i] != nullptr);
      cert current;
      while ((current.reset(
                  CertEnumCertificatesInStore(sources[i], current.release())),
              current)) {
        BOOL initial = FALSE;
        if (!filter<CERT_SELECT_STRUCT_W>(current.get(), &initial, p))
          continue;
        require(state.rows.size() < 100000, ERROR_FILE_TOO_LARGE);
        if (initial)
          state.index = state.rows.size();
        auto label =
            certificateName(current.get(), CERT_NAME_FRIENDLY_DISPLAY_TYPE, 0);
        auto issuer =
            certificateName(current.get(), CERT_NAME_SIMPLE_DISPLAY_TYPE,
                            CERT_NAME_ISSUER_FLAG);
        if (!issuer.empty())
          label += L"   —   " + issuer;
        state.rows.push_back(
            {cert(CertDuplicateCertificateContext(current.get())),
             std::move(label)});
      }
      auto err = GetLastError();
      require(err == CRYPT_E_NOT_FOUND, err);
    }
    auto result = DialogBoxParamW(module, MAKEINTRESOURCEW(130), p->hwndParent,
                                  pickerProc, reinterpret_cast<LPARAM>(&state));
    if (result == -1)
      return FALSE;
    if (result != IDOK)
      return fail(state.error ? state.error : ERROR_CANCELLED);
    if (p->cCertContext == 1)
      CertFreeCertificateContext(p->arrayCertContext[0]);
    p->arrayCertContext[0] = state.rows[state.index].context.release();
    p->cCertContext = 1;
    return TRUE;
  });
}
BOOL selectCert(PCERT_SELECT_STRUCT_A p) {
  if (!p || p->dwSize < sizeof(*p) || !p->arrayCertContext ||
      (p->cCertStore && !p->arrayCertStore))
    return fail(ERROR_INVALID_PARAMETER);
  DialogDpi dpi(p->hwndParent);
  SelectUI u{sizeof(u)};
  u.owner = p->hwndParent;
  u.title = p->szTitle;
  u.hide = 16;
  u.filter = filter<CERT_SELECT_STRUCT_A>;
  u.display = display<CERT_SELECT_STRUCT_A>;
  u.data = p;
  u.count = p->cCertStore;
  u.stores = p->arrayCertStore;
  auto selected = CryptUIDlgSelectCertificateA(
      reinterpret_cast<PCCRYPTUI_SELECTCERTIFICATE_STRUCTA>(&u));
  if (!selected)
    return FALSE;
  if (p->cCertContext == 1)
    CertFreeCertificateContext(p->arrayCertContext[0]);
  p->arrayCertContext[0] = selected;
  p->cCertContext = 1;
  return TRUE;
}
template <class S> BOOL view(S *p) {
  return boundary([&]() -> BOOL {
    require(p && p->dwSize >= sizeof(S) && p->pCertContext &&
            (!p->cArrayPurposes || p->arrayPurposes) &&
            (!p->cArrayPropSheetPages || p->arrayPropSheetPages));
    require((!p->cRootStores || p->rghstoreRoots) &&
            (!p->cStores || p->rghstoreCAs) &&
            (!p->cTrustStores || p->rghstoreTrust));
    DialogDpi dpi(p->hwndParent);
    using V =
        std::conditional_t<std::is_same_v<S, CERT_VIEWPROPERTIES_STRUCT_W>,
                           CRYPTUI_VIEWCERTIFICATE_STRUCTW,
                           CRYPTUI_VIEWCERTIFICATE_STRUCTA>;
    V v{sizeof(V)};
    v.hwndParent = p->hwndParent;
    v.szTitle = p->szTitle;
    v.pCertContext = p->pCertContext;
    v.cPurposes = p->cArrayPurposes;
    v.rgszPurposes = const_cast<LPCSTR *>(p->arrayPurposes);
    v.nStartPage = p->nStartPage;
    v.cPropSheetPages = p->cArrayPropSheetPages;
    v.rgPropSheetPages =
        reinterpret_cast<decltype(v.rgPropSheetPages)>(p->arrayPropSheetPages);
    v.dwFlags =
        CRYPTUI_DISABLE_ADDTOSTORE |
        ((p->dwFlags & CM_NO_NAMECHANGE) ? CRYPTUI_DISABLE_EDITPROPERTIES
                                         : CRYPTUI_ENABLE_EDITPROPERTIES);
    if (p->dwFlags & CM_HIDE_DETAILPAGE)
      v.dwFlags |= CRYPTUI_HIDE_DETAILPAGE;
    if (p->dwFlags & CM_HIDE_TRUSTPAGE)
      v.dwFlags |= CRYPTUI_HIDE_HIERARCHYPAGE;
    v.cStores = p->cStores;
    v.rghStores = p->rghstoreCAs;
    CERT_VERIFY_CERTIFICATE_TRUST t{sizeof(t)};
    t.pccert = p->pCertContext;
    t.dwFlags = p->dwFlags & CRYTPDLG_FLAGS_MASK;
    t.cRootStores = p->cRootStores;
    t.rghstoreRoots = p->rghstoreRoots;
    t.cStores = p->cStores;
    t.rghstoreCAs = p->rghstoreCAs;
    t.cTrustStores = p->cTrustStores;
    t.rghstoreTrust = p->rghstoreTrust;
    t.hprov = p->hprov;
    WINTRUST_BLOB_INFO b{sizeof(b)};
    b.cbMemObject = sizeof(t);
    b.pbMemObject = reinterpret_cast<BYTE *>(&t);
    GUID action = CERT_CERTIFICATE_ACTION_VERIFY;
    b.gSubject = action;
    WINTRUST_DATA data{sizeof(data)};
    data.dwUIChoice = WTD_UI_NONE;
    data.dwUnionChoice = WTD_CHOICE_BLOB;
    data.pBlob = &b;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    struct State {
      WINTRUST_DATA &d;
      GUID &g;
      ~State() {
        if (d.hWVTStateData) {
          auto e = GetLastError();
          d.dwStateAction = WTD_STATEACTION_CLOSE;
          WinVerifyTrust(nullptr, &g, &d);
          SetLastError(e);
        }
      }
    } state{data, action};
    if (p->cRootStores || p->cTrustStores) {
      auto err = WinVerifyTrust(nullptr, &action, &data);
      if (err && !data.hWVTStateData)
        return fail(err);
      v.hWVTStateData = data.hWVTStateData;
      v.fpCryptProviderDataTrustedUsage = FALSE;
    }
    BOOL changed{};
    if constexpr (std::is_same_v<S, CERT_VIEWPROPERTIES_STRUCT_W>)
      return CryptUIDlgViewCertificateW(&v, &changed);
    else
      return CryptUIDlgViewCertificateA(&v, &changed);
  });
}
template <class Ch> DWORD friendly(PCCERT_CONTEXT c, Ch *out, DWORD cap) {
  DWORD result = 0;
  boundary([&]() -> BOOL {
    require(c);
    auto n = CertGetNameStringW(c, CERT_NAME_FRIENDLY_DISPLAY_TYPE, 0, nullptr,
                                nullptr, 0);
    require(n > 0, GetLastError());
    std::vector<wchar_t> name(n);
    checked(CertGetNameStringW(c, CERT_NAME_FRIENDLY_DISPLAY_TYPE, 0, nullptr,
                               name.data(), n) != 0);
    if constexpr (std::is_same_v<Ch, wchar_t>) {
      if (out) {
        require(cap >= n, ERROR_MORE_DATA);
        memcpy(out, name.data(), n * sizeof(wchar_t));
      }
      result = n;
    } else {
      int bytes = WideCharToMultiByte(CP_ACP, 0, name.data(), -1, nullptr, 0,
                                      nullptr, nullptr);
      checked(bytes > 0);
      if (out) {
        require(cap >= static_cast<DWORD>(bytes), ERROR_MORE_DATA);
        checked(WideCharToMultiByte(CP_ACP, 0, name.data(), -1, out, bytes,
                                    nullptr, nullptr) > 0);
      }
      result = bytes;
    }
    return TRUE;
  });
  return result;
}
} // namespace
extern "C" BOOL WINAPI CertSelectCertificateW(PCERT_SELECT_STRUCT_W p) {
  return selectWide(p);
}
extern "C" BOOL WINAPI CertSelectCertificateA(PCERT_SELECT_STRUCT_A p) {
  return selectCert(p);
}
extern "C" BOOL WINAPI CertViewPropertiesW(PCERT_VIEWPROPERTIES_STRUCT_W p) {
  return view(p);
}
extern "C" BOOL WINAPI CertViewPropertiesA(PCERT_VIEWPROPERTIES_STRUCT_A p) {
  return view(p);
}
extern "C" DWORD WINAPI GetFriendlyNameOfCertA(PCCERT_CONTEXT c, LPSTR s,
                                               DWORD n) {
  return friendly(c, s, n);
}
extern "C" DWORD WINAPI GetFriendlyNameOfCertW(PCCERT_CONTEXT c, LPWSTR s,
                                               DWORD n) {
  return friendly(c, s, n);
}
extern "C" BOOL WINAPI CertConfigureTrustA() { return FALSE; }
extern "C" BOOL WINAPI CertConfigureTrustW() { return FALSE; }
