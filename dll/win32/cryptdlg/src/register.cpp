// SPDX-License-Identifier: LGPL-2.1-or-later
// Registration table adapted from the Wine cryptdlg (dlls/cryptdlg), Copyright 2008
// Maarten Lankhorst.
#include "common.hpp"
#include <memory>
#include <vector>
using namespace cd;
namespace {
constexpr char attributes[] = "1.3.6.1.4.1.311.16.1.1",
               recipient[] = "1.3.6.1.4.1.311.16.4";
struct Handler {
  LPCSTR kind, oid, name;
};
constexpr Handler handlers[] = {
    {CRYPT_OID_ENCODE_OBJECT_FUNC, attributes, "EncodeAttrSequence"},
    {CRYPT_OID_ENCODE_OBJECT_FUNC, recipient, "EncodeRecipientID"},
    {CRYPT_OID_DECODE_OBJECT_FUNC, attributes, "DecodeAttrSequence"},
    {CRYPT_OID_DECODE_OBJECT_FUNC, recipient, "DecodeRecipientID"},
    {CRYPT_OID_FORMAT_OBJECT_FUNC, szOID_PKIX_KP_EMAIL_PROTECTION,
     "FormatPKIXEmailProtection"},
    {CRYPT_OID_FORMAT_OBJECT_FUNC, szOID_CERT_POLICIES,
     "FormatVerisignExtension"}};
HRESULT install(bool add) {
  GUID id = CERT_CERTIFICATE_ACTION_VERIFY;
  static wchar_t wt[] = L"wintrust.dll", init[] = L"CertTrustInit",
                 certfn[] = L"WintrustCertificateTrust",
                 policy[] = L"CertTrustCertPolicy",
                 final[] = L"CertTrustFinalPolicy",
                 cleanup[] = L"CertTrustCleanup";
  wchar_t path[32768];
  const DWORD count = GetModuleFileNameW(module, path, _countof(path));
  if (!count || count >= _countof(path))
    return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
  CRYPT_REGISTER_ACTIONID r{sizeof(r)};
  r.sObjectProvider.cbStruct = r.sSignatureProvider.cbStruct =
      r.sTestPolicyProvider.cbStruct = sizeof(CRYPT_TRUST_REG_ENTRY);
  r.sInitProvider = {sizeof(CRYPT_TRUST_REG_ENTRY), path, init};
  r.sCertificateProvider = {sizeof(CRYPT_TRUST_REG_ENTRY), wt, certfn};
  r.sCertificatePolicyProvider = {sizeof(CRYPT_TRUST_REG_ENTRY), path, policy};
  r.sFinalPolicyProvider = {sizeof(CRYPT_TRUST_REG_ENTRY), path, final};
  r.sCleanupProvider = {sizeof(CRYPT_TRUST_REG_ENTRY), path, cleanup};
  HRESULT first = S_OK;
  auto record = [&](BOOL ok) {
    if (!ok && SUCCEEDED(first)) {
      DWORD e = GetLastError();
      if (add || e != ERROR_FILE_NOT_FOUND)
        first = HRESULT_FROM_WIN32(e ? e : ERROR_GEN_FAILURE);
    }
  };
  if (add) {
    const BOOL added =
        WintrustAddActionID(&id, WT_ADD_ACTION_ID_RET_RESULT_FLAG, &r);
    if (!added) {
      const DWORD original = GetLastError();
      if (original != ERROR_INVALID_PARAMETER)
        record(FALSE);
      else {
        // Some builds report an absent optional callback as invalid even after
        // persisting all supplied callbacks. Verify every value before
        // accepting.
        struct Entry {
          LPCWSTR group;
          CRYPT_TRUST_REG_ENTRY *registration;
        };
        const Entry entries[] = {{L"Initialization", &r.sInitProvider},
                                 {L"Certificate", &r.sCertificateProvider},
                                 {L"CertCheck", &r.sCertificatePolicyProvider},
                                 {L"FinalPolicy", &r.sFinalPolicyProvider},
                                 {L"Cleanup", &r.sCleanupProvider}};
        for (auto &entry : entries) {
          wchar_t subkey[256] = {};
          _snwprintf(subkey, _countof(subkey) - 1,
                     L"SOFTWARE\\Microsoft\\Cryptography\\Providers\\Trust\\%"
                     L"s\\{7801EBD0-CF4B-11D0-851F-0060979387EA}",
                     entry.group);
          wchar_t actual[32768];
          DWORD cb = sizeof(actual);
          bool matches = RegGetValueW(HKEY_LOCAL_MACHINE, subkey, L"$Function",
                                      RRF_RT_REG_SZ, nullptr, actual,
                                      &cb) == ERROR_SUCCESS &&
                         !wcscmp(actual, entry.registration->pwszFunctionName);
          cb = sizeof(actual);
          matches =
              matches &&
              RegGetValueW(HKEY_LOCAL_MACHINE, subkey, L"$DLL", RRF_RT_REG_SZ,
                           nullptr, actual, &cb) == ERROR_SUCCESS &&
              !_wcsicmp(actual, entry.registration->pwszDLLName);
          if (!matches) {
            first = HRESULT_FROM_WIN32(original);
            break;
          }
        }
      }
    }
  } else
    record(WintrustRemoveActionID(&id));
  for (auto &h : handlers)
    record(add ? CryptRegisterOIDFunction(X509_ASN_ENCODING, h.kind, h.oid,
                                          path, h.name)
               : CryptUnregisterOIDFunction(X509_ASN_ENCODING, h.kind, h.oid));
  return first;
}
} // namespace
extern "C" HRESULT WINAPI DllRegisterServer() { return install(true); }
extern "C" HRESULT WINAPI DllUnregisterServer() { return install(false); }
extern "C" HRESULT WINAPI CertModifyCertificatesToTrust(
    int n, PCTL_MODIFY_REQUEST requests, LPCSTR purpose, HWND,
    HCERTSTORE supplied, PCCERT_CONTEXT signer) {
  if (n < 0 || (n && !requests))
    return E_INVALIDARG;
  if (!n)
    return S_OK;

  store allowed(supplied ? CertDuplicateStore(supplied)
                         : CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                                         CERT_SYSTEM_STORE_CURRENT_USER,
                                         L"TrustedPeople"));
  if (!allowed)
    return HRESULT_FROM_WIN32(GetLastError());
  if (signer)
    return modifySignedLists(allowed.get(), signer, purpose, n, requests);
  store denied;
  if (!supplied) {
    denied.reset(CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                               CERT_SYSTEM_STORE_CURRENT_USER, L"Disallowed"));
    if (!denied)
      return HRESULT_FROM_WIN32(GetLastError());
  }
  return modifyStores(allowed.get(), denied.get(), n, requests, purpose);
}
