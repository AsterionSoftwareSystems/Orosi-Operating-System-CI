// SPDX-License-Identifier: LGPL-2.1-or-later
// Derived from the Wine cryptdlg (dlls/cryptdlg), Copyright 2008 Maarten Lankhorst.
#include "common.hpp"
#include <memory>
#include <vector>
using namespace cd;
namespace {
struct FreeEngine {
  void operator()(void *p) const { CertFreeCertificateChainEngine(p); }
};
struct FreeChain {
  void operator()(PCCERT_CHAIN_CONTEXT p) const { CertFreeCertificateChain(p); }
};
using chain_ptr = std::unique_ptr<const CERT_CHAIN_CONTEXT, FreeChain>;
store collection(DWORD count, HCERTSTORE *stores) {
  if (!count)
    return {};
  require(stores != nullptr);
  store s(CertOpenStore(CERT_STORE_PROV_COLLECTION, 0, 0,
                        CERT_STORE_CREATE_NEW_FLAG, nullptr));
  checked(s != nullptr);
  for (DWORD i = 0; i < count; i++) {
    require(stores[i] != nullptr);
    checked(CertAddStoreToCollection(s.get(), stores[i], 0, 0));
  }
  return s;
}
DWORD validity(DWORD s, PCCERT_CONTEXT c, FILETIME time) {
  DWORD err = 0;
  if (s & CERT_TRUST_IS_NOT_TIME_VALID)
    err |= CertVerifyTimeValidity(&time, c->pCertInfo) < 0
               ? CERT_VALIDITY_BEFORE_START
               : CERT_VALIDITY_AFTER_END;
  struct Mapping {
    DWORD bit, code;
  };
  constexpr Mapping mappings[] = {
      {CERT_TRUST_IS_NOT_SIGNATURE_VALID, CERT_VALIDITY_SIGNATURE_FAILS},
      {CERT_TRUST_IS_REVOKED, CERT_VALIDITY_CERTIFICATE_REVOKED},
      {CERT_TRUST_IS_NOT_VALID_FOR_USAGE, CERT_VALIDITY_EXTENDED_USAGE_FAILURE},
      {CERT_TRUST_IS_UNTRUSTED_ROOT, CERT_VALIDITY_NO_TRUST_DATA},
      {CERT_TRUST_IS_EXPLICIT_DISTRUST, CERT_VALIDITY_EXPLICITLY_DISTRUSTED},
      {CERT_TRUST_REVOCATION_STATUS_UNKNOWN, CERT_VALIDITY_NO_CRL_FOUND},
      {CERT_TRUST_IS_OFFLINE_REVOCATION, CERT_VALIDITY_NO_CRL_FOUND},
      {CERT_TRUST_IS_PARTIAL_CHAIN, CERT_VALIDITY_NO_ISSUER_CERT_FOUND},
      {CERT_TRUST_HAS_NOT_SUPPORTED_CRITICAL_EXT,
       CERT_VALIDITY_UNKNOWN_CRITICAL_EXTENSION},
      {CERT_TRUST_IS_NOT_TIME_NESTED, CERT_VALIDITY_PERIOD_NESTING_FAILURE},
      {CERT_TRUST_INVALID_BASIC_CONSTRAINTS, CERT_VALIDITY_ISSUER_INVALID},
      {CERT_TRUST_INVALID_NAME_CONSTRAINTS,
       CERT_VALIDITY_NAME_CONSTRAINTS_FAILURE}};
  s &= ~CERT_TRUST_IS_NOT_TIME_VALID;
  for (auto m : mappings) {
    if (s & m.bit)
      err |= m.code;
    s &= ~m.bit;
  }
  return err | (s ? CERT_VALIDITY_OTHER_ERROR : 0);
}
template <class T> local<T> array(DWORD n) {
  require(n <= SIZE_MAX / sizeof(T), ERROR_ARITHMETIC_OVERFLOW);
  auto ptr = static_cast<T *>(LocalAlloc(LPTR, size_t(n) * sizeof(T)));
  require(ptr != nullptr, ERROR_OUTOFMEMORY);
  return local<T>(ptr);
}
HRESULT verify(CRYPT_PROVIDER_DATA *d) {
  require(d && d->cbStruct >= sizeof(*d) && d->pWintrustData);
  auto &w = *d->pWintrustData;
  require(w.cbStruct >= offsetof(WINTRUST_DATA, dwProvFlags) +
                            sizeof(w.dwProvFlags) &&
              w.dwUnionChoice == WTD_CHOICE_BLOB && w.pBlob &&
              w.pBlob->cbStruct >= sizeof(WINTRUST_BLOB_INFO) &&
              w.pBlob->cbMemObject >= sizeof(CERT_VERIFY_CERTIFICATE_TRUST) &&
              w.pBlob->pbMemObject,
          TRUST_E_SUBJECT_FORM_UNKNOWN);
  auto &t =
      *reinterpret_cast<CERT_VERIFY_CERTIFICATE_TRUST *>(w.pBlob->pbMemObject);
  require(t.cbSize >= sizeof(t) && t.pccert && t.pccert->pCertInfo);
  require(t.pcChain || (!t.prgChain && !t.prgdwErrors && !t.prgpbTrustInfo));
  if (t.pcChain)
    *t.pcChain = 0;
  if (t.prgChain)
    *t.prgChain = nullptr;
  if (t.prgdwErrors)
    *t.prgdwErrors = nullptr;
  if (t.prgpbTrustInfo)
    *t.prgpbTrustInfo = nullptr;
  if (t.pdwErrors)
    *t.pdwErrors = CERT_VALIDITY_OTHER_ERROR;
  if (d->dwFinalError)
    return static_cast<HRESULT>(d->dwFinalError);
  if (d->padwTrustStepErrors) {
    for (DWORD i = 0; i < (std::min)(d->cdwTrustStepErrors,
                                     DWORD(TRUSTERROR_STEP_FINAL_POLICYPROV));
         ++i)
      if (d->padwTrustStepErrors[i])
        return static_cast<HRESULT>(d->padwTrustStepErrors[i]);
  }
  auto roots = collection(t.cRootStores, t.rghstoreRoots);
  auto trusted = collection(t.cTrustStores, t.rghstoreTrust);
  auto extra = collection(t.cStores, t.rghstoreCAs);
  if (roots) {
    if (!extra) {
      extra.reset(CertOpenStore(CERT_STORE_PROV_COLLECTION, 0, 0, 0, nullptr));
      checked(extra != nullptr);
    }
    checked(CertAddStoreToCollection(extra.get(), roots.get(), 0, 0));
  }
  std::unique_ptr<void, FreeEngine> engine;
  const bool appendStores = (t.dwFlags & CERT_TRUST_ADD_CERT_STORES) != 0;
  if ((roots || trusted) && !appendStores) {
    CERT_CHAIN_ENGINE_CONFIG cfg{sizeof(cfg)};
    // A restricted root store can only contain existing system trust anchors.
    // Keep private issuers available for path construction without promoting
    // them to anchors or falling back to unrestricted system trust.
    store intersection;
    if (roots) {
      store systemRoots(CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                                      CERT_SYSTEM_STORE_CURRENT_USER |
                                          CERT_STORE_OPEN_EXISTING_FLAG |
                                          CERT_STORE_READONLY_FLAG,
                                      L"ROOT"));
      checked(systemRoots != nullptr);
      intersection.reset(
          CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr));
      checked(intersection != nullptr);
      cert c;
      while (
          (c.reset(CertEnumCertificatesInStore(roots.get(), c.release())), c)) {
        cert known(
            CertFindCertificateInStore(systemRoots.get(), X509_ASN_ENCODING, 0,
                                       CERT_FIND_EXISTING, c.get(), nullptr));
        if (known)
          checked(CertAddCertificateContextToStore(
              intersection.get(), known.get(), CERT_STORE_ADD_USE_EXISTING,
              nullptr));
        else
          require(GetLastError() == CRYPT_E_NOT_FOUND, GetLastError());
      }
      require(GetLastError() == CRYPT_E_NOT_FOUND, GetLastError());
    }
    cfg.hRestrictedRoot = intersection.get();
    cfg.hRestrictedTrust = trusted.get();
    HCERTCHAINENGINE e = nullptr;
    checked(CertCreateCertificateChainEngine(&cfg, &e));
    engine.reset(e);
  }
  CERT_CHAIN_PARA para{sizeof(para)};
  para.dwUrlRetrievalTimeout = 15000;
  if (t.pszUsageOid) {
    para.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    para.RequestedUsage.Usage = {1, &t.pszUsageOid};
  }
  auto policy = t.dwFlags;
  // FULL_TRUST includes FULL_SEARCH. Exhaust alternate issuers without
  // authorizing a private root. PERMIT_MISSING_CRLS does not override an
  // explicit revocation policy on the reference system.
  DWORD flags = (policy & CERT_TRUST_DO_FULL_SEARCH)
                    ? CERT_CHAIN_DISABLE_PASS1_QUALITY_FILTERING
                    : 0;
  if (policy & CRYPTDLG_DISABLE_AIA)
    flags |= CERT_CHAIN_DISABLE_AIA;
  if ((policy &
       (CRYPTDLG_CACHE_ONLY_URL_RETRIEVAL | CRYPTDLG_REVOCATION_CACHE)) ||
      (w.dwProvFlags & WTD_CACHE_ONLY_URL_RETRIEVAL))
    flags |= CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL;
  if (!(policy & CRYPTDLG_REVOCATION_NONE)) {
    DWORD defaults = 0, cb = sizeof(defaults);
    if (!(policy & (CRYPTDLG_REVOCATION_ONLINE | CRYPTDLG_REVOCATION_CACHE)))
      RegGetValueW(HKEY_LOCAL_MACHINE,
                   L"Software\\Microsoft\\Cryptography\\{7801ebd0-cf4b-11d0-"
                   L"851f-0060979387ea}",
                   L"PolicyFlags", RRF_RT_REG_DWORD, nullptr, &defaults, &cb);
    if (defaults & ACTION_REVOCATION_DEFAULT_CACHE)
      flags |= CERT_CHAIN_REVOCATION_CHECK_CACHE_ONLY;
    if ((policy & (CRYPTDLG_REVOCATION_ONLINE | CRYPTDLG_REVOCATION_CACHE)) ||
        (defaults & (ACTION_REVOCATION_DEFAULT_CACHE |
                     ACTION_REVOCATION_DEFAULT_ONLINE)) ||
        w.fdwRevocationChecks == WTD_REVOKE_WHOLECHAIN ||
        (w.dwProvFlags & (WTD_REVOCATION_CHECK_CHAIN |
                          WTD_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT)))
      flags |= CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;
    else if (w.dwProvFlags & WTD_REVOCATION_CHECK_END_CERT)
      flags |= CERT_CHAIN_REVOCATION_CHECK_END_CERT;
  }
  if ((policy &
       (CRYPTDLG_REVOCATION_CACHE | CRYPTDLG_CACHE_ONLY_URL_RETRIEVAL)) ||
      (w.dwProvFlags & WTD_CACHE_ONLY_URL_RETRIEVAL))
    flags |= CERT_CHAIN_REVOCATION_CHECK_CACHE_ONLY;
  GetSystemTimeAsFileTime(&d->sftSystemTime);
  PCCERT_CHAIN_CONTEXT raw = nullptr;
  checked(CertGetCertificateChain(engine.get(), t.pccert, &d->sftSystemTime,
                                  extra.get(), &para, flags, nullptr, &raw));
  chain_ptr chain(raw);
  return cd::projectChain(*d, t, raw, engine.get(), trusted.get(), flags);
}
} // namespace
HRESULT cd::projectChain(CRYPT_PROVIDER_DATA &data,
                         CERT_VERIFY_CERTIFICATE_TRUST &t,
                         PCCERT_CHAIN_CONTEXT raw, HCERTCHAINENGINE engine,
                         HCERTSTORE trusted, DWORD flags) {
  auto d = &data;
  CERT_CHAIN_POLICY_PARA pp{sizeof(pp)};
  CERT_CHAIN_POLICY_STATUS status{sizeof(status)};
  checked(CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_BASE, raw, &pp,
                                           &status));
  require(raw->cChain && raw->rgpChain[0]->cElement,
          TRUST_E_SUBJECT_NOT_TRUSTED);
  auto path = raw->rgpChain[0];
  DWORD n = path->cElement;
  auto errors = t.prgdwErrors ? array<DWORD>(n) : local<DWORD>{};
  auto contexts =
      t.prgChain ? array<PCCERT_CONTEXT>(n) : local<PCCERT_CONTEXT>{};
  auto blobs = t.prgpbTrustInfo ? array<DATA_BLOB>(n) : local<DATA_BLOB>{};
  DWORD aggregate = 0, covered = 0;
  store defaultLists;
  if ((!trusted || (t.dwFlags & CERT_TRUST_ADD_CERT_STORES)) && t.pszUsageOid) {
    defaultLists.reset(CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                                     CERT_SYSTEM_STORE_CURRENT_USER |
                                         CERT_STORE_OPEN_EXISTING_FLAG |
                                         CERT_STORE_READONLY_FLAG,
                                     L"TrustedPeople"));
    if (!defaultLists) {
      const DWORD error = GetLastError();
      require(error == ERROR_FILE_NOT_FOUND || error == CRYPT_E_NOT_FOUND,
              error);
    }
  }
  store combined;
  if (trusted && defaultLists) {
    HCERTSTORE handles[] = {trusted, defaultLists.get()};
    combined = collection(2, handles);
    trusted = combined.get();
  }
  std::vector<bool> denied(n);
  for (DWORD i = 0; i < n; i++)
    if ((denied[i] =
             signedListDenies(trusted ? trusted : defaultLists.get(), engine,
                              path->rgpElement[i]->pCertContext, t.pszUsageOid,
                              d->sftSystemTime, flags))) {
      status.dwError = static_cast<DWORD>(TRUST_E_EXPLICIT_DISTRUST);
      aggregate |= CERT_VALIDITY_EXPLICITLY_DISTRUSTED;
    }
  const DWORD trustBits = raw->TrustStatus.dwErrorStatus;
  const bool untrusted =
      (trustBits & (CERT_TRUST_IS_UNTRUSTED_ROOT | CERT_TRUST_IS_PARTIAL_CHAIN |
                    CERT_TRUST_IS_CYCLIC)) != 0;
  const bool peer = (path->rgpElement[0]->TrustStatus.dwInfoStatus |
                     raw->TrustStatus.dwInfoStatus) &
                    CERT_TRUST_IS_PEER_TRUSTED;
  std::vector<local<BYTE>> decisions(blobs ? n : 0);
  for (DWORD i = 0; i < n; ++i) {
    auto element = path->rgpElement[i];
    bool negative = denied[i] || (element->TrustStatus.dwErrorStatus &
                                  CERT_TRUST_IS_EXPLICIT_DISTRUST);
    bool positive =
        !negative &&
        ((i == 0 && peer) ||
         signedListContains(trusted ? trusted : defaultLists.get(), engine,
                            element->pCertContext, t.pszUsageOid,
                            d->sftSystemTime, flags, false));
    if (!blobs || (!negative && !positive))
      continue;
    // DER sequence containing szOID_YESNO_TRUST_ATTR and one INTEGER.
    const BYTE encoded[] = {
        0x30, 19, 0x30, 17, 6,    10,   0x2b,
        6,    1,  4,    1,  0x82, 0x37, 10,
        4,    1,  0x31, 3,  2,    1,    BYTE(negative ? 2 : 1)};
    decisions[i] = array<BYTE>(sizeof(encoded));
    memcpy(decisions[i].get(), encoded, sizeof(encoded));
    blobs.get()[i] = {sizeof(encoded), decisions[i].get()};
  }
  if (blobs && !untrusted && !blobs.get()[n - 1].cbData &&
      (path->rgpElement[n - 1]->TrustStatus.dwInfoStatus &
       CERT_TRUST_IS_SELF_SIGNED))
    blobs.get()[n - 1].pbData = reinterpret_cast<BYTE *>(UINT_PTR{1});
  auto *f = d->psPfns;
  if (f)
    require(f->cbStruct >= sizeof(*f));
  if (f && f->pfnAddSgnr2Chain && f->pfnAddCert2Chain) {
    CRYPT_PROVIDER_SGNR s{sizeof(s)};
    DWORD index = d->csSigners;
    checked(f->pfnAddSgnr2Chain(d, FALSE, index, &s));
    auto signer = WTHelperGetProvSignerFromChain(d, index, FALSE, 0);
    require(signer != nullptr, TRUST_E_SYSTEM_ERROR);
    signer->pChainContext = CertDuplicateCertificateChain(raw);
    signer->dwError = status.dwError;
    for (DWORD i = 0; i < n; i++) {
      auto e = path->rgpElement[i];
      checked(f->pfnAddCert2Chain(d, index, FALSE, 0, e->pCertContext));
      auto pc = WTHelperGetProvCertFromChain(signer, i);
      require(pc != nullptr, TRUST_E_SYSTEM_ERROR);
      pc->pChainElement = e;
      auto bits = e->TrustStatus.dwErrorStatus;
      pc->dwConfidence =
          (bits & CERT_TRUST_IS_NOT_SIGNATURE_VALID ? 0 : CERT_CONFIDENCE_SIG) |
          (bits & CERT_TRUST_IS_NOT_TIME_VALID ? 0 : CERT_CONFIDENCE_TIME) |
          (bits & CERT_TRUST_IS_NOT_TIME_NESTED ? 0 : CERT_CONFIDENCE_TIMENEST);
      pc->fSelfSigned =
          !!(e->TrustStatus.dwInfoStatus & CERT_TRUST_IS_SELF_SIGNED);
      pc->fTrustedRoot = i + 1 == n && pc->fSelfSigned && !untrusted;
      pc->fIsCyclic = !!(bits & CERT_TRUST_IS_CYCLIC);
      pc->dwRevokedReason =
          e->pRevocationInfo ? e->pRevocationInfo->dwRevocationResult : 0;
      DWORD error = 0;
      if (denied[i] || (bits & CERT_TRUST_IS_EXPLICIT_DISTRUST))
        error = DWORD(TRUST_E_EXPLICIT_DISTRUST);
      else if (bits & CERT_TRUST_IS_REVOKED)
        error = DWORD(CERT_E_REVOKED);
      else if (bits & CERT_TRUST_IS_NOT_SIGNATURE_VALID)
        error = DWORD(TRUST_E_CERT_SIGNATURE);
      else if (bits & CERT_TRUST_IS_NOT_TIME_VALID)
        error = DWORD(CERT_E_EXPIRED);
      else if (bits & CERT_TRUST_IS_UNTRUSTED_ROOT)
        error = DWORD(CERT_E_UNTRUSTEDROOT);
      else if (bits & (CERT_TRUST_IS_OFFLINE_REVOCATION |
                       CERT_TRUST_REVOCATION_STATUS_UNKNOWN))
        error = DWORD(CERT_E_REVOCATION_FAILURE);
      else if (bits & CERT_TRUST_IS_NOT_VALID_FOR_USAGE)
        error = DWORD(CERT_E_WRONG_USAGE);
      else if (bits)
        error = status.dwError && status.lChainIndex == 0 &&
                        status.lElementIndex == LONG(i)
                    ? status.dwError
                    : DWORD(TRUST_E_SUBJECT_NOT_TRUSTED);
      pc->dwError = error;
    }
  }
  DWORD unfiltered = aggregate;
  for (DWORD i = 0; i < n; i++) {
    auto e = path->rgpElement[i];
    auto v = validity(e->TrustStatus.dwErrorStatus, e->pCertContext,
                      d->sftSystemTime);
    covered |= e->TrustStatus.dwErrorStatus;
    if (untrusted && i + 1 < n)
      v |= CERT_VALIDITY_ISSUER_DISTRUST;
    if (i + 1 == n && (trustBits & CERT_TRUST_IS_PARTIAL_CHAIN))
      v |= CERT_VALIDITY_NO_TRUST_DATA | CERT_VALIDITY_NO_ISSUER_CERT_FOUND;
    if (denied[i])
      v |= CERT_VALIDITY_EXPLICITLY_DISTRUSTED;
    unfiltered |= v;
    if ((t.dwIgnoreErr & CERT_VALIDITY_NO_TRUST_DATA) &&
        (trustBits & CERT_TRUST_IS_UNTRUSTED_ROOT))
      v &= ~CERT_VALIDITY_ISSUER_DISTRUST;
    v &= ~t.dwIgnoreErr;
    aggregate |= v;
    if (errors)
      errors.get()[i] = v;
    if (contexts)
      contexts.get()[i] = CertDuplicateCertificateContext(e->pCertContext);
  }
  const DWORD remaining =
      validity(trustBits & ~covered, t.pccert, d->sftSystemTime);
  unfiltered |= remaining;
  aggregate = (aggregate | remaining) & ~t.dwIgnoreErr;
  if (t.pdwErrors)
    *t.pdwErrors = aggregate;
  if (t.pcChain)
    *t.pcChain = n;
  if (t.prgdwErrors)
    *t.prgdwErrors = errors.release();
  if (t.prgChain)
    *t.prgChain = contexts.release();
  if (t.prgpbTrustInfo)
    *t.prgpbTrustInfo = blobs.release();
  for (auto &decision : decisions)
    decision.release();
  if (status.dwError == DWORD(TRUST_E_EXPLICIT_DISTRUST))
    return TRUST_E_EXPLICIT_DISTRUST;
  // The legacy mask controls diagnostics. An unsuccessful chain or signed
  // denial still has a failing WinTrust verdict when every bit is hidden.
  return unfiltered || status.dwError ? S_FALSE : S_OK;
}
extern "C" HRESULT WINAPI CertTrustFinalPolicy(CRYPT_PROVIDER_DATA *d) {
  HRESULT hr;
  try {
    hr = verify(d);
  } catch (Failure e) {
    hr = HRESULT_FROM_WIN32(e.code ? e.code : ERROR_INVALID_DATA);
  } catch (...) {
    hr = E_OUTOFMEMORY;
  }
  if (d && d->cbStruct >= sizeof(*d)) {
    d->dwFinalError = hr;
    if (hr != ERROR_SUCCESS && d->padwTrustStepErrors &&
        d->cdwTrustStepErrors > TRUSTERROR_STEP_FINAL_POLICYPROV)
      d->padwTrustStepErrors[TRUSTERROR_STEP_FINAL_POLICYPROV] = hr;
  }
  return hr;
}
extern "C" HRESULT WINAPI CertTrustInit(CRYPT_PROVIDER_DATA *d) {
  if (!d || d->cbStruct < sizeof(*d) || !d->psPfns ||
      d->psPfns->cbStruct < sizeof(CRYPT_PROVIDER_FUNCTIONS))
    return E_INVALIDARG;
  auto &f = *d->psPfns;
  f.pfnObjectTrust = nullptr;
  f.pfnSignatureTrust = nullptr;
  f.pfnCertificateTrust = nullptr;
  f.pfnFinalPolicy = CertTrustFinalPolicy;
  f.pfnCertCheckPolicy = nullptr;
  f.pfnTestFinalPolicy = nullptr;
  f.pfnCleanupPolicy = nullptr;
  return S_OK;
}
extern "C" BOOL WINAPI CertTrustCertPolicy(CRYPT_PROVIDER_DATA *, DWORD, BOOL,
                                           DWORD) {
  return FALSE;
}
extern "C" HRESULT WINAPI CertTrustCleanup(CRYPT_PROVIDER_DATA *) {
  return static_cast<HRESULT>(0x800B010Bu);
}
