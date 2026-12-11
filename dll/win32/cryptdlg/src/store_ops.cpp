// SPDX-License-Identifier: LGPL-2.1-or-later
#include "common.hpp"
#include <memory>
#include <vector>
using namespace cd;
namespace {
cert find(HCERTSTORE s, PCCERT_CONTEXT c) {
  return cert(CertFindCertificateInStore(s, X509_ASN_ENCODING, 0,
                                         CERT_FIND_EXISTING, c, nullptr));
}
void erase(HCERTSTORE s, PCCERT_CONTEXT c) {
  auto item = find(s, c);
  if (item)
    checked(CertDeleteCertificateFromStore(item.release()));
  else
    require(GetLastError() == CRYPT_E_NOT_FOUND, GetLastError());
}
void usage(HCERTSTORE s, PCCERT_CONTEXT c, LPCSTR oid, bool add) {
  auto item = find(s, c);
  if (!item && !add) {
    require(GetLastError() == CRYPT_E_NOT_FOUND, GetLastError());
    return;
  }
  if (!item) {
    require(GetLastError() == CRYPT_E_NOT_FOUND, GetLastError());
    cert isolated(CertCreateCertificateContext(
        c->dwCertEncodingType, c->pbCertEncoded, c->cbCertEncoded));
    checked(isolated != nullptr);
    LPSTR one = const_cast<LPSTR>(oid);
    CERT_ENHKEY_USAGE u{1, &one};
    checked(CertSetEnhancedKeyUsage(isolated.get(), &u));
    checked(CertAddCertificateContextToStore(s, isolated.get(),
                                             CERT_STORE_ADD_NEW, nullptr));
    return;
  }
  if (add) {
    checked(CertAddEnhancedKeyUsageIdentifier(item.get(), oid));
    return;
  }
  DWORD n = 0;
  if (!CertGetEnhancedKeyUsage(
          item.get(), CERT_FIND_PROP_ONLY_ENHKEY_USAGE_FLAG, nullptr, &n)) {
    if (GetLastError() == CRYPT_E_NOT_FOUND) {
      erase(s, c);
      return;
    }
    checked(FALSE);
  }
  std::vector<BYTE> buf(n);
  auto u = reinterpret_cast<PCERT_ENHKEY_USAGE>(buf.data());
  checked(CertGetEnhancedKeyUsage(
      item.get(), CERT_FIND_PROP_ONLY_ENHKEY_USAGE_FLAG, u, &n));
  bool exists = false;
  for (DWORD j = 0; j < u->cUsageIdentifier; j++)
    if (strcmp(oid, u->rgpszUsageIdentifier[j]) == 0)
      exists = true;
  if (exists) {
    if (u->cUsageIdentifier == 1)
      erase(s, c);
    else
      checked(CertRemoveEnhancedKeyUsageIdentifier(item.get(), oid));
  }
}
} // namespace
HRESULT cd::modifyStores(HCERTSTORE allowed, HCERTSTORE denied, int n,
                         PCTL_MODIFY_REQUEST requests, LPCSTR purpose) {
  auto oid = purpose ? purpose : szOID_PKIX_KP_EMAIL_PROTECTION;
  HRESULT result = S_OK;
  for (int i = 0; i < n; i++) {
    auto &r = requests[i];
    r.dwError = S_OK;
    auto ok = boundary([&]() -> BOOL {
      require(r.pccert && r.pccert->pCertInfo && *oid);
      switch (r.dwOperation) {
      case CTL_MODIFY_REQUEST_ADD_TRUSTED:
        usage(allowed, r.pccert, oid, true);
        if (denied)
          erase(denied, r.pccert);
        break;
      case CTL_MODIFY_REQUEST_ADD_NOT_TRUSTED:
        require(denied != nullptr, ERROR_NOT_SUPPORTED);
        checked(CertAddCertificateContextToStore(
            denied, r.pccert, CERT_STORE_ADD_REPLACE_EXISTING, nullptr));
        usage(allowed, r.pccert, oid, false);
        break;
      case CTL_MODIFY_REQUEST_REMOVE:
        usage(allowed, r.pccert, oid, false);
        if (denied)
          erase(denied, r.pccert);
        break;
      default:
        throw Failure{ERROR_INVALID_PARAMETER};
      }
      return TRUE;
    });
    if (!ok) {
      r.dwError = HRESULT_FROM_WIN32(GetLastError());
      result = S_FALSE;
    }
  }
  return result;
}
