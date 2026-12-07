// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once
#define _CRYPTDLG_
#include <windows.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <cryptdlg.h>
#include <cryptuiapi.h>
#include <memory>
#include <vector>
#include <string>
#include <cstring>
#include <limits>
#include <algorithm>
#include <type_traits>
namespace cd {
inline BOOL fail(DWORD error) {
  SetLastError(error);
  return FALSE;
}
struct Failure {
  DWORD code;
};
inline void require(bool ok, DWORD error = ERROR_INVALID_PARAMETER) {
  if (!ok)
    throw Failure{error};
}
inline void require(bool ok, HRESULT error) {
  require(ok, static_cast<DWORD>(error));
}
inline void require(bool ok, int error) {
  require(ok, static_cast<DWORD>(error));
}
inline void checked(BOOL ok) {
  if (!ok)
    throw Failure{GetLastError()};
}
template <class F> BOOL boundary(F &&f) noexcept {
  try {
    return f();
  } catch (Failure e) {
    return fail(e.code);
  } catch (const std::bad_alloc &) {
    return fail(ERROR_OUTOFMEMORY);
  } catch (...) {
    return fail(ERROR_INVALID_DATA);
  }
}
struct LocalFreeFn {
  void operator()(void *p) const noexcept { LocalFree(p); }
};
template <class T> using local = std::unique_ptr<T, LocalFreeFn>;
template <class T>
local<T> decode(DWORD enc, LPCSTR type, const BYTE *data, DWORD size,
                DWORD flags = 0) {
  T *p = nullptr;
  DWORD n = 0;
  checked(CryptDecodeObjectEx(enc, type, data, size,
                              (flags & ~CRYPT_DECODE_NOCOPY_FLAG) |
                                  CRYPT_DECODE_ALLOC_FLAG,
                              nullptr, &p, &n));
  return local<T>(p);
}
struct CloseStore {
  void operator()(void *p) const noexcept { CertCloseStore(p, 0); }
};
using store = std::unique_ptr<void, CloseStore>;
struct FreeCert {
  void operator()(PCCERT_CONTEXT p) const noexcept {
    CertFreeCertificateContext(p);
  }
};
using cert = std::unique_ptr<const CERT_CONTEXT, FreeCert>;
inline DWORD narrow(unsigned long long v) {
  require(v <= MAXDWORD, ERROR_ARITHMETIC_OVERFLOW);
  return static_cast<DWORD>(v);
}
HRESULT modifyStores(HCERTSTORE allowed, HCERTSTORE denied, int n,
                     PCTL_MODIFY_REQUEST requests, LPCSTR purpose);
HRESULT modifySignedLists(HCERTSTORE, PCCERT_CONTEXT, LPCSTR, int,
                          PCTL_MODIFY_REQUEST);
bool signedListContains(HCERTSTORE lists, HCERTCHAINENGINE engine,
                        PCCERT_CONTEXT subject, LPCSTR purpose, FILETIME time,
                        DWORD chainFlags, bool negative);
inline bool signedListDenies(HCERTSTORE lists, HCERTCHAINENGINE engine,
                             PCCERT_CONTEXT subject, LPCSTR purpose,
                             FILETIME time, DWORD flags) {
  return signedListContains(lists, engine, subject, purpose, time, flags, true);
}
HRESULT projectChain(CRYPT_PROVIDER_DATA &, CERT_VERIFY_CERTIFICATE_TRUST &,
                     PCCERT_CHAIN_CONTEXT, HCERTCHAINENGINE, HCERTSTORE, DWORD);
extern HINSTANCE module;
} // namespace cd
