// SPDX-License-Identifier: LGPL-2.1-or-later
#define CRYPT_OID_INFO_HAS_EXTRA_FIELDS
#include "common.hpp"
#include <memory>
#include <vector>
#include <mutex>

namespace {
using namespace cd;
using Bytes = std::vector<BYTE>;
struct FreeCtl {
  void operator()(PCCTL_CONTEXT p) const { CertFreeCTLContext(p); }
};
using Ctl = std::unique_ptr<const CTL_CONTEXT, FreeCtl>;
struct Key {
  HCRYPTPROV_OR_NCRYPT_KEY_HANDLE handle{};
  DWORD spec{};
  BOOL owned{};
  // The key is acquired with CRYPT_ACQUIRE_CACHE_FLAG, so Crypt32 keeps
  // ownership of a CNG key handle and the caller never frees it. CryptDlg
  // consumes Crypt32 and WinTrust only; it does not call NCrypt itself.
  ~Key() {
    if (owned && spec != CERT_NCRYPT_KEY_SPEC)
      CryptReleaseContext(handle, 0);
  }
};
bool equal(const CRYPT_DATA_BLOB &a, const Bytes &b) {
  return a.cbData == b.size() &&
         (!a.cbData || !memcmp(a.pbData, b.data(), a.cbData));
}
Bytes hash(PCCERT_CONTEXT c, LPCSTR oid) {
  checked(c && c->pCertInfo);
  const auto *alg =
      CryptFindOIDInfo(CRYPT_OID_INFO_OID_KEY, const_cast<char *>(oid),
                       CRYPT_HASH_ALG_OID_GROUP_ID);

  require(alg && alg->pwszCNGAlgid && *alg->pwszCNGAlgid, CRYPT_E_UNKNOWN_ALGO);
  DWORD size = 0;
  checked(CryptHashCertificate2(alg->pwszCNGAlgid, 0, nullptr, c->pbCertEncoded,
                                c->cbCertEncoded, nullptr, &size));
  Bytes value(size);
  checked(CryptHashCertificate2(alg->pwszCNGAlgid, 0, nullptr, c->pbCertEncoded,
                                c->cbCertEncoded, value.data(), &size));
  return value;
}
void verifySignature(PCCTL_CONTEXT list, PCCERT_CONTEXT signer) {
  CMSG_CTRL_VERIFY_SIGNATURE_EX_PARA verify{sizeof(verify)};
  verify.dwSignerType = CMSG_VERIFY_SIGNER_CERT;
  verify.pvSigner = const_cast<CERT_CONTEXT *>(signer);
  checked(CryptMsgControl(list->hCryptMsg, 0, CMSG_CTRL_VERIFY_SIGNATURE_EX,
                          &verify));
}
bool signedBy(PCCTL_CONTEXT list, PCCERT_CONTEXT signer) {
  DWORD count = 0, size = sizeof(count);
  checked(CryptMsgGetParam(list->hCryptMsg, CMSG_SIGNER_COUNT_PARAM, 0, &count,
                           &size));
  if (!count)
    return false;
  size = 0;
  checked(CryptMsgGetParam(list->hCryptMsg, CMSG_SIGNER_CERT_INFO_PARAM, 0,
                           nullptr, &size));
  Bytes buf(size);
  checked(CryptMsgGetParam(list->hCryptMsg, CMSG_SIGNER_CERT_INFO_PARAM, 0,
                           buf.data(), &size));
  auto *info = reinterpret_cast<CERT_INFO *>(buf.data());
  if (!CertCompareCertificate(X509_ASN_ENCODING, info, signer->pCertInfo))
    return false;
  require(count == 1, ERROR_NOT_SUPPORTED);
  verifySignature(list, signer);
  return true;
}
struct List {
  Ctl prior;
  local<CTL_INFO> decoded;
  std::vector<CERT_EXTENSION> extensions;
  DWORD encodeFlags{};
  CTL_INFO info{};
  Bytes id, seq;
  LPSTR purpose;
  std::vector<CTL_ENTRY> entries;
  std::vector<Bytes> additions;
  bool changed{};
  List(HCERTSTORE store, PCCERT_CONTEXT signer, LPCSTR usage,
       const Bytes &identifier, bool deny)
      : id(identifier),
        purpose(const_cast<LPSTR>(deny ? szOID_DISALLOWED_LIST : usage)) {
    Ctl it;
    while ((it.reset(CertEnumCTLsInStore(store, it.release())), it)) {
      auto *p = it->pCtlInfo;
      if (p->SubjectUsage.cUsageIdentifier != 1 ||
          strcmp(p->SubjectUsage.rgpszUsageIdentifier[0], purpose))
        continue;
      if (deny && !equal(p->ListIdentifier, id))
        continue;
      if (!signedBy(it.get(), signer))
        continue;
      require(!prior, CRYPT_E_EXISTS);
      prior.reset(CertDuplicateCTLContext(it.get()));
    }
    require(GetLastError() == CRYPT_E_NOT_FOUND, GetLastError());
    if (prior) {
      decoded = decode<CTL_INFO>(X509_ASN_ENCODING, PKCS_CTL,
                                 prior->pbCtlContext, prior->cbCtlContext);
      info = *decoded;
      require(info.cCTLEntry <= 1000000 && info.SequenceNumber.cbData <= 64,
              ERROR_FILE_TOO_LARGE);
      if (info.cCTLEntry)
        entries.assign(info.rgCTLEntry, info.rgCTLEntry + info.cCTLEntry);
      if (info.SequenceNumber.cbData)
        seq.assign(info.SequenceNumber.pbData,
                   info.SequenceNumber.pbData + info.SequenceNumber.cbData);
      // Sorted indexes contain byte offsets into the prior encoded message.
      for (DWORD i = 0; i < info.cExtension; ++i) {
        auto &ext = info.rgExtension[i];
        if (!strcmp(szOID_SORTED_CTL, ext.pszObjId))
          encodeFlags = CMSG_ENCODE_SORTED_CTL_FLAG |
                        CMSG_ENCODE_HASHED_SUBJECT_IDENTIFIER_FLAG;
        else
          extensions.push_back(ext);
      }
      info.cExtension = narrow(extensions.size());
      info.rgExtension = extensions.data();
    } else {
      info.SubjectUsage = {1, &purpose};
      info.ListIdentifier = {narrow(id.size()), id.data()};
      info.SubjectAlgorithm.pszObjId = const_cast<LPSTR>(szOID_NIST_sha256);
    }
  }
  void set(PCCERT_CONTEXT cert, bool present) {
    auto subject = hash(cert, info.SubjectAlgorithm.pszObjId);
    auto pos = std::find_if(entries.begin(), entries.end(), [&](auto &e) {
      return equal(e.SubjectIdentifier, subject);
    });
    if (present && pos == entries.end()) {
      additions.emplace_back(std::move(subject));
      auto &s = additions.back();
      entries.push_back({{narrow(s.size()), s.data()}, 0, nullptr});
      changed = true;
    } else if (!present && pos != entries.end()) {
      entries.erase(std::remove_if(pos, entries.end(),
                                   [&](auto &e) {
                                     return equal(e.SubjectIdentifier, subject);
                                   }),
                    entries.end());
      changed = true;
    }
  }
  Ctl sign(CMSG_SIGNED_ENCODE_INFO &signing, PCCERT_CONTEXT signer) {
    if (!changed)
      return {};
    size_t i = 0;
    while (i < seq.size() && ++seq[i] == 0)
      ++i;
    if (i == seq.size())
      seq.push_back(1);
    info.SequenceNumber = {narrow(seq.size()), seq.data()};
    GetSystemTimeAsFileTime(&info.ThisUpdate);
    require(
        !(info.NextUpdate.dwHighDateTime || info.NextUpdate.dwLowDateTime) ||
            CompareFileTime(&info.ThisUpdate, &info.NextUpdate) < 0,
        CERT_E_EXPIRED);
    info.cCTLEntry = narrow(entries.size());
    info.rgCTLEntry = entries.data();
    constexpr DWORD enc = PKCS_7_ASN_ENCODING | X509_ASN_ENCODING;
    DWORD size = 0;
    checked(CryptMsgEncodeAndSignCTL(enc, &info, &signing, encodeFlags, nullptr,
                                     &size));
    Bytes der(size);
    checked(CryptMsgEncodeAndSignCTL(enc, &info, &signing, encodeFlags,
                                     der.data(), &size));
    Ctl result(CertCreateCTLContext(enc, der.data(), size));
    checked(result != nullptr);
    verifySignature(result.get(), signer);
    return result;
  }
  void commit(HCERTSTORE store, const Ctl &value) {
    if (value)
      checked(CertAddCTLContextToStore(
          store, value.get(),
          prior ? CERT_STORE_ADD_REPLACE_EXISTING_INHERIT_PROPERTIES
                : CERT_STORE_ADD_NEW,
          nullptr));
  }
};
std::mutex updateLock;
} // namespace
bool cd::signedListContains(HCERTSTORE lists, HCERTCHAINENGINE engine,
                            PCCERT_CONTEXT subject, LPCSTR purpose,
                            FILETIME time, DWORD flags, bool negative) {
  if (!lists || !purpose)
    return false;
  const size_t len = strlen(purpose);
  Ctl it;
  while ((it.reset(CertEnumCTLsInStore(lists, it.release())), it)) {
    const auto &info = *it->pCtlInfo;
    if (info.SubjectUsage.cUsageIdentifier != 1 ||
        strcmp(info.SubjectUsage.rgpszUsageIdentifier[0],
               negative ? szOID_DISALLOWED_LIST : purpose))
      continue;
    if (info.ListIdentifier.cbData != 32 + len ||
        memcmp(info.ListIdentifier.pbData + 32, purpose, len))
      continue;
    auto identifier = hash(subject, info.SubjectAlgorithm.pszObjId);
    CTL_ANY_SUBJECT_INFO query{info.SubjectAlgorithm,
                               {narrow(identifier.size()), identifier.data()}};
    if (!CertFindSubjectInCTL(0, CTL_ANY_SUBJECT_TYPE, &query, it.get(), 0)) {
      require(GetLastError() == CRYPT_E_NOT_FOUND, GetLastError());
      continue;
    }
    require(CompareFileTime(&time, &info.ThisUpdate) >= 0 &&
                (!(info.NextUpdate.dwHighDateTime ||
                   info.NextUpdate.dwLowDateTime) ||
                 CompareFileTime(&time, &info.NextUpdate) <= 0),
            CERT_E_EXPIRED);
    CRYPT_DATA_BLOB blob{it->cbCtlEncoded, it->pbCtlEncoded};
    store embedded(CertOpenStore(CERT_STORE_PROV_PKCS7,
                                 X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, 0,
                                 &blob));
    checked(embedded != nullptr);
    cert signer;
    while ((signer.reset(
                CertEnumCertificatesInStore(embedded.get(), signer.release())),
            signer)) {
      auto fp = hash(signer.get(), szOID_NIST_sha256);
      if (memcmp(fp.data(), info.ListIdentifier.pbData, 32))
        continue;
      require(signedBy(it.get(), signer.get()), TRUST_E_BAD_DIGEST);
      CERT_CHAIN_PARA para{sizeof(para)};
      LPSTR usage = const_cast<LPSTR>(szOID_KP_CTL_USAGE_SIGNING);
      para.RequestedUsage.Usage = {1, &usage};
      para.dwUrlRetrievalTimeout = 15000;
      PCCERT_CHAIN_CONTEXT path = nullptr;
      checked(CertGetCertificateChain(engine, signer.get(), &time,
                                      embedded.get(), &para, flags, nullptr,
                                      &path));
      CERT_CHAIN_POLICY_PARA pp{sizeof(pp)};
      CERT_CHAIN_POLICY_STATUS status{sizeof(status)};
      BOOL ok = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_BASE, path,
                                                 &pp, &status);
      DWORD err = GetLastError();
      auto trustError = path->TrustStatus.dwErrorStatus;
      CertFreeCertificateChain(path);
      require(ok != FALSE, err);
      require(!status.dwError, status.dwError);
      require(!trustError, TRUST_E_SUBJECT_NOT_TRUSTED);
      return true;
    }
    throw Failure{static_cast<DWORD>(CRYPT_E_NO_SIGNER)};
  }
  require(GetLastError() == CRYPT_E_NOT_FOUND, GetLastError());
  return false;
}
HRESULT cd::modifySignedLists(HCERTSTORE store, PCCERT_CONTEXT signer,
                              LPCSTR purpose, int n, PCTL_MODIFY_REQUEST req) {
  HRESULT result = S_OK;
  auto ok = boundary([&]() -> BOOL {
    require(signer && signer->pCertInfo);
    LPCSTR usage = purpose ? purpose : szOID_PKIX_KP_EMAIL_PROTECTION;
    require(*usage && strnlen(usage, 257) <= 256 &&
            strcmp(usage, szOID_DISALLOWED_LIST));
    Key key;
    checked(CryptAcquireCertificatePrivateKey(
        signer,
        CRYPT_ACQUIRE_CACHE_FLAG | CRYPT_ACQUIRE_NO_HEALING |
            CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG |
            CRYPT_ACQUIRE_COMPARE_KEY_FLAG | CRYPT_ACQUIRE_SILENT_FLAG,
        nullptr, &key.handle, &key.spec, &key.owned));
    CMSG_SIGNER_ENCODE_INFO si{sizeof(si)};
    si.pCertInfo = signer->pCertInfo;
    si.hCryptProv = key.handle;
    si.dwKeySpec = key.spec;
    si.HashAlgorithm.pszObjId = const_cast<LPSTR>(szOID_NIST_sha256);
    CERT_BLOB certBlob{signer->cbCertEncoded, signer->pbCertEncoded};
    CMSG_SIGNED_ENCODE_INFO msg{sizeof(msg)};
    msg.cSigners = 1;
    msg.rgSigners = &si;
    msg.cCertEncoded = 1;
    msg.rgCertEncoded = &certBlob;
    auto id = hash(signer, szOID_NIST_sha256);
    id.insert(id.end(), usage, usage + strlen(usage));
    std::lock_guard guard(updateLock);
    List allow(store, signer, usage, id, false),
        deny(store, signer, usage, id, true);
    for (int i = 0; i < n; i++) {
      auto &r = req[i];
      if (!r.pccert || !r.pccert->pCertInfo ||
          r.dwOperation < CTL_MODIFY_REQUEST_ADD_NOT_TRUSTED ||
          r.dwOperation > CTL_MODIFY_REQUEST_ADD_TRUSTED) {
        r.dwError = static_cast<DWORD>(E_INVALIDARG);
        result = S_FALSE;
        continue;
      }
      r.dwError = S_OK;
      allow.set(r.pccert, r.dwOperation == CTL_MODIFY_REQUEST_ADD_TRUSTED);
      deny.set(r.pccert, r.dwOperation == CTL_MODIFY_REQUEST_ADD_NOT_TRUSTED);
    }
    auto a = allow.sign(msg, signer), d = deny.sign(msg, signer);
    // Refuse to leave a new allow decision if publishing distrust fails.
    deny.commit(store, d);
    try {
      allow.commit(store, a);
    } catch (Failure error) {
      if (d) {
        if (deny.prior)
          checked(CertAddCTLContextToStore(store, deny.prior.get(),
                                           CERT_STORE_ADD_REPLACE_EXISTING,
                                           nullptr));
        else {
          Ctl inserted(
              CertFindCTLInStore(store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                                 0, CTL_FIND_EXISTING, d.get(), nullptr));
          checked(inserted != nullptr);
          checked(CertDeleteCTLFromStore(inserted.release()));
        }
      }
      throw error;
    }
    return TRUE;
  });
  if (!ok) {
    auto hr = HRESULT_FROM_WIN32(GetLastError());
    if (hr == S_OK)
      hr = E_FAIL;
    for (int i = 0; i < n; i++)
      req[i].dwError = hr;
    return hr;
  }
  return result;
}
