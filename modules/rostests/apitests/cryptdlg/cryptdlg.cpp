/*
 * PROJECT:     Orosi API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     cryptdlg contracts, signed trust lists and isolated registration
 * COPYRIGHT:   Ported from the CryptDlg delivery tests (contracts.cpp,
 *              signed_lists.cpp, registration.cpp).
 *
 * The delivery compared the installed Windows DLL with the candidate. In Orosi
 * the system cryptdlg.dll is the module under test, so the comparisons become
 * the contracts measured on Windows 11 26100 (evidence/ in the delivery).
 * Writes go to memory stores only; signing keys are ephemeral CNG keys; the
 * registration test redirects HKLM to a private HKCU key for this process.
 */

#include "../../../../dll/win32/cryptdlg/src/common.hpp"
#include <ncrypt.h>
#include <apitest.h>
#include "fixtures.h"

using namespace cd;

namespace {

HMODULE load_cryptdlg()
{
    wchar_t path[MAX_PATH], loaded[MAX_PATH];
    GetSystemDirectoryW(path, MAX_PATH);
    wcscat(path, L"\\cryptdlg.dll");
    HMODULE h = LoadLibraryW(path);
    ok(h != nullptr, "load %ls: %lu\n", path, GetLastError());
    if (h)
    {
        GetModuleFileNameW(h, loaded, MAX_PATH);
        ok(!_wcsicmp(path, loaded), "loaded %ls\n", loaded);
    }
    return h;
}

cert fixture(const unsigned char *der, DWORD size)
{
    cert c(CertCreateCertificateContext(X509_ASN_ENCODING, der, size));
    ok(c != nullptr, "fixture: %lu\n", GetLastError());
    return c;
}

store memory()
{
    store s(CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, nullptr));
    ok(s != nullptr, "memory store: %lu\n", GetLastError());
    return s;
}

using Enc = BOOL(WINAPI *)(DWORD, LPCSTR, const void *, BYTE *, DWORD *);
using Dec = BOOL(WINAPI *)(DWORD, LPCSTR, const BYTE *, DWORD, DWORD, void *, DWORD *);
using Fmt = BOOL(WINAPI *)(DWORD, DWORD, DWORD, void *, LPCSTR, const BYTE *, DWORD, void *, DWORD *);

const char *const export_names[] = {
    "CertConfigureTrustA", "CertConfigureTrustW", "CertTrustCertPolicy",
    "CertTrustCleanup", "CertTrustFinalPolicy", "CertTrustInit",
    "DecodeAttrSequence", "DecodeRecipientID", "EncodeAttrSequence",
    "EncodeRecipientID", "FormatPKIXEmailProtection", "FormatVerisignExtension",
    "CertModifyCertificatesToTrust", "CertSelectCertificateA",
    "CertSelectCertificateW", "CertViewPropertiesA", "CertViewPropertiesW",
    "DllRegisterServer", "DllUnregisterServer", "GetFriendlyNameOfCertA",
    "GetFriendlyNameOfCertW"};

void test_exports(HMODULE h)
{
    for (unsigned i = 0; i < _countof(export_names); i++)
    {
        FARPROC byName = GetProcAddress(h, export_names[i]);
        FARPROC byOrdinal = GetProcAddress(h, MAKEINTRESOURCEA(i + 1));
        ok(byName && byName == byOrdinal, "%s is ordinal %u\n", export_names[i], i + 1);
    }
    ok(!GetProcAddress(h, MAKEINTRESOURCEA(22)), "21 exports\n");
}

std::wstring format_text(Fmt f, const char *name)
{
    DWORD n = 0;
    ok(!f(1, 0, 0, nullptr, nullptr, nullptr, 0, nullptr, nullptr), "%s: NULL size accepted\n", name);
    ok(f(1, 0, 0, nullptr, nullptr, nullptr, 0, nullptr, &n), "%s: size query failed\n", name);
    ok(n >= 2 * sizeof(wchar_t) && !(n % sizeof(wchar_t)), "%s: size %lu\n", name, n);
    if (n < 2 * sizeof(wchar_t))
        return std::wstring();
    std::vector<wchar_t> b(n / sizeof(wchar_t) + 1, L'#');
    DWORD shortSize = n - sizeof(wchar_t);
    ok(!f(1, 0, 0, nullptr, nullptr, nullptr, 0, b.data(), &shortSize) && shortSize == n,
       "%s: short buffer reports %lu\n", name, shortSize);
    DWORD m = n;
    ok(f(1, 0, 0, nullptr, nullptr, nullptr, 0, b.data(), &m) && m == n, "%s: fill\n", name);
    size_t chars = n / sizeof(wchar_t) - 1;
    ok(b[chars] == L'\0' && wcslen(b.data()) == chars, "%s: NUL-terminated text\n", name);
    return std::wstring(b.data(), chars);
}

void test_formatters(HMODULE h)
{
    auto email = format_text(reinterpret_cast<Fmt>(GetProcAddress(h, "FormatPKIXEmailProtection")),
                             "FormatPKIXEmailProtection");
    ok(email == L"E-Mail Encryption and Authentication", "email text %ls\n", email.c_str());
    /* Owner decision 2026-12-07: neutral Orosi wording, no certification
     * authority notice. Assert the contract, not a string. */
    auto policy = format_text(reinterpret_cast<Fmt>(GetProcAddress(h, "FormatVerisignExtension")),
                              "FormatVerisignExtension");
    std::wstring lower(policy);
    for (auto &ch : lower)
        ch = towlower(ch);
    ok(policy.size() > 16, "policy text length %u\n", (unsigned)policy.size());
    ok(lower.find(L"verisign") == std::wstring::npos, "no certification authority notice\n");
    /* The text comes from the module's string table (IDS_POLICY_STATEMENT = 112),
     * so it is localizable; the formatter returns exactly that resource. */
    const wchar_t *res = nullptr;
    int resChars = LoadStringW(h, 112, reinterpret_cast<LPWSTR>(&res), 0);
    ok(resChars > 0 && res && policy == std::wstring(res, resChars),
       "policy text is the localized resource\n");
}

std::vector<BYTE> encode_with(Enc f, const void *p)
{
    DWORD n = 0;
    if (!f(1, nullptr, p, nullptr, &n) || !n)
        return {};
    std::vector<BYTE> b(n);
    if (!f(1, nullptr, p, b.data(), &n))
        return {};
    b.resize(n);
    return b;
}

struct Recipient
{
    DWORD kind;
    CERT_NAME_BLOB issuer;
    CRYPT_INTEGER_BLOB serial;
};

void round_trip(HMODULE h, const char *en, const char *de, const void *p,
                const std::vector<BYTE> &expected)
{
    auto enc = reinterpret_cast<Enc>(GetProcAddress(h, en));
    auto dec = reinterpret_cast<Dec>(GetProcAddress(h, de));
    auto der = encode_with(enc, p);
    ok(der == expected, "%s: DER bytes (%u)\n", en, (unsigned)der.size());
    DWORD n = 0;
    ok(dec(1, nullptr, expected.data(), (DWORD)expected.size(), 0, nullptr, &n) && n, "%s: size\n", de);
    std::vector<BYTE> out(n + 1);
    DWORD shortSize = n - 1;
    SetLastError(0);
    ok(!dec(1, nullptr, expected.data(), (DWORD)expected.size(), 0, out.data(), &shortSize) &&
       GetLastError() == ERROR_MORE_DATA && shortSize == n, "%s: short buffer\n", de);
    ok(dec(1, nullptr, expected.data(), (DWORD)expected.size(), 0, out.data(), &n), "%s: fill\n", de);
    ok(encode_with(enc, out.data()) == expected, "%s: round trip\n", de);
    BYTE truncated[] = {0x30, 4, 0x30};
    n = 0;
    ok(!dec(1, nullptr, truncated, 3, 0, nullptr, &n), "%s: malformed DER rejected\n", de);
}

void test_codecs(HMODULE h, PCCERT_CONTEXT c)
{
    BYTE value[] = {0x04, 2, 0xa5, 0x5a};
    CRYPT_ATTR_BLOB blob{sizeof(value), value};
    char oid[] = "1.2.3.4";
    CRYPT_ATTRIBUTE attr{oid, 1, &blob};
    CRYPT_ATTRIBUTES attrs{1, &attr};
    /* SEQUENCE { SEQUENCE { OID 1.2.3.4, SET { OCTET STRING a5 5a } } } */
    const std::vector<BYTE> attrDer = {0x30, 0x0d, 0x30, 0x0b, 0x06, 0x03, 0x2a, 0x03,
                                       0x04, 0x31, 0x04, 0x04, 0x02, 0xa5, 0x5a};
    round_trip(h, "EncodeAttrSequence", "DecodeAttrSequence", &attrs, attrDer);

    Recipient r{0, c->pCertInfo->Issuer, c->pCertInfo->SerialNumber};
    DWORD n = 0;
    CryptEncodeObject(1, X509_MULTI_BYTE_INTEGER, &r.serial, nullptr, &n);
    std::vector<BYTE> serial(n);
    ok(CryptEncodeObject(1, X509_MULTI_BYTE_INTEGER, &r.serial, serial.data(), &n), "serial DER\n");
    CRYPT_DER_BLOB parts[] = {r.issuer, {n, serial.data()}};
    CRYPT_SEQUENCE_OF_ANY seq{2, parts};
    n = 0;
    CryptEncodeObject(1, X509_SEQUENCE_OF_ANY, &seq, nullptr, &n);
    std::vector<BYTE> recipientDer(n);
    ok(CryptEncodeObject(1, X509_SEQUENCE_OF_ANY, &seq, recipientDer.data(), &n), "recipient DER\n");
    recipientDer.resize(n);
    round_trip(h, "EncodeRecipientID", "DecodeRecipientID", &r, recipientDer);
}

void test_names(HMODULE h, PCCERT_CONTEXT c)
{
    using Fn = DWORD(WINAPI *)(PCCERT_CONTEXT, void *, DWORD);
    for (int custom = 0; custom < 2; custom++)
    {
        if (custom)
        {
            wchar_t name[] = L"Orosi Prueba";
            CRYPT_DATA_BLOB prop{sizeof(name), reinterpret_cast<BYTE *>(name)};
            ok(CertSetCertificateContextProperty(c, CERT_FRIENDLY_NAME_PROP_ID, 0, &prop),
               "friendly name property\n");
        }
        auto w = reinterpret_cast<Fn>(GetProcAddress(h, "GetFriendlyNameOfCertW"));
        auto a = reinterpret_cast<Fn>(GetProcAddress(h, "GetFriendlyNameOfCertA"));
        DWORD size = w(c, nullptr, 0);
        ok(size > 1, "W size %lu\n", size);
        std::vector<wchar_t> wb(size + 1);
        ok(w(c, wb.data(), size) == size, "W fill\n");
        wchar_t expected[256];
        if (custom)
            wcscpy(expected, L"Orosi Prueba");
        else
            CertGetNameStringW(c, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, expected, 256);
        ok(!wcscmp(wb.data(), expected), "W name %ls, expected %ls\n", wb.data(), expected);
        SetLastError(0);
        ok(!w(c, wb.data(), size - 1) && GetLastError() == ERROR_MORE_DATA, "W short buffer\n");
        DWORD asize = a(c, nullptr, 0);
        ok(asize > 1, "A size %lu\n", asize);
        std::vector<char> ab(asize + 1);
        ok(a(c, ab.data(), asize) == asize, "A fill\n");
        SetLastError(0);
        ok(!a(c, ab.data(), asize - 1) && GetLastError() == ERROR_MORE_DATA, "A short buffer\n");
    }
    CertSetCertificateContextProperty(c, CERT_FRIENDLY_NAME_PROP_ID, 0, nullptr);
}

void test_mutations(HMODULE h, PCCERT_CONTEXT c)
{
    auto f = reinterpret_cast<decltype(&CertModifyCertificatesToTrust)>(
        GetProcAddress(h, "CertModifyCertificatesToTrust"));
    auto s = memory();
    CTL_MODIFY_REQUEST req{c, CTL_MODIFY_REQUEST_ADD_TRUSTED, 0};
    ok(f(1, &req, szOID_PKIX_KP_EMAIL_PROTECTION, nullptr, s.get(), nullptr) == S_OK && !req.dwError,
       "add scoped peer\n");
    cert found(CertFindCertificateInStore(s.get(), 1, 0, CERT_FIND_EXISTING, c, nullptr));
    ok(found != nullptr, "peer present\n");
    if (found)
    {
        DWORD n = 0;
        CertGetEnhancedKeyUsage(found.get(), CERT_FIND_PROP_ONLY_ENHKEY_USAGE_FLAG, nullptr, &n);
        std::vector<BYTE> b(n ? n : 1);
        auto u = reinterpret_cast<CERT_ENHKEY_USAGE *>(b.data());
        ok(n && CertGetEnhancedKeyUsage(found.get(), CERT_FIND_PROP_ONLY_ENHKEY_USAGE_FLAG, u, &n) &&
           u->cUsageIdentifier == 1 && !strcmp(u->rgpszUsageIdentifier[0], szOID_PKIX_KP_EMAIL_PROTECTION),
           "no implicit all-purpose trust\n");
    }
    req.dwOperation = CTL_MODIFY_REQUEST_REMOVE;
    ok(f(1, &req, szOID_PKIX_KP_EMAIL_PROTECTION, nullptr, s.get(), nullptr) == S_OK, "remove\n");
    ok(!CertFindCertificateInStore(s.get(), 1, 0, CERT_FIND_EXISTING, c, nullptr), "removed\n");
    auto denied = memory();
    req.dwOperation = CTL_MODIFY_REQUEST_ADD_NOT_TRUSTED;
    ok(modifyStores(s.get(), denied.get(), 1, &req, nullptr) == S_OK, "isolated distrust\n");
    cert blocked(CertFindCertificateInStore(denied.get(), 1, 0, CERT_FIND_EXISTING, c, nullptr));
    ok(blocked != nullptr, "deny record\n");
    req.dwOperation = CTL_MODIFY_REQUEST_ADD_TRUSTED;
    ok(modifyStores(s.get(), denied.get(), 1, &req, nullptr) == S_OK &&
       !CertFindCertificateInStore(denied.get(), 1, 0, CERT_FIND_EXISTING, c, nullptr),
       "replace deny decision\n");
    req.dwOperation = 99;
    ok(f(1, &req, nullptr, nullptr, s.get(), nullptr) == S_FALSE && req.dwError == (DWORD)E_INVALIDARG,
       "request errors\n");
}

HRESULT verify(HMODULE h, PCCERT_CONTEXT c, DWORD &summary)
{
    DWORD n = 0;
    PCCERT_CONTEXT *path = nullptr;
    DWORD *errors = nullptr;
    CERT_VERIFY_CERTIFICATE_TRUST t{sizeof(t)};
    t.pccert = c;
    t.dwFlags = CRYPTDLG_CACHE_ONLY_URL_RETRIEVAL | CRYPTDLG_DISABLE_AIA;
    t.pdwErrors = &summary;
    t.pcChain = &n;
    t.prgChain = &path;
    t.prgdwErrors = &errors;
    WINTRUST_BLOB_INFO b{sizeof(b)};
    b.cbMemObject = sizeof(t);
    b.pbMemObject = reinterpret_cast<BYTE *>(&t);
    WINTRUST_DATA w{sizeof(w)};
    w.dwUnionChoice = WTD_CHOICE_BLOB;
    w.dwUIChoice = WTD_UI_NONE;
    w.pBlob = &b;
    CRYPT_PROVIDER_DATA p{sizeof(p)};
    p.pWintrustData = &w;
    summary = 0;
    auto final = reinterpret_cast<HRESULT(WINAPI *)(CRYPT_PROVIDER_DATA *)>(
        GetProcAddress(h, "CertTrustFinalPolicy"));
    HRESULT hr = final(&p);
    ok(n && path && errors && p.dwFinalError == (DWORD)hr, "chain outputs (n=%lu)\n", n);
    for (DWORD i = 0; i < n; i++)
        CertFreeCertificateContext(path[i]);
    LocalFree(path);
    LocalFree(errors);
    return hr;
}

void test_trust(HMODULE h, PCCERT_CONTEXT untrusted, PCCERT_CONTEXT expired)
{
    DWORD flags;
    /* Windows 11 26100: S_FALSE with 0x80000000 and 0x80000002. */
    HRESULT hr = verify(h, untrusted, flags);
    ok(hr == S_FALSE && flags == CERT_VALIDITY_NO_TRUST_DATA, "untrusted: hr 0x%lx flags 0x%lx\n", hr, flags);
    hr = verify(h, expired, flags);
    ok(hr == S_FALSE && flags == (CERT_VALIDITY_NO_TRUST_DATA | CERT_VALIDITY_AFTER_END),
       "expired: hr 0x%lx flags 0x%lx\n", hr, flags);
    store anchors(CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                                CERT_SYSTEM_STORE_CURRENT_USER | CERT_STORE_READONLY_FLAG |
                                CERT_STORE_OPEN_EXISTING_FLAG, L"ROOT"));
    ok(anchors != nullptr, "read-only roots\n");
    if (!anchors)
        return;
    PCCERT_CONTEXT candidate = nullptr;
    unsigned tried = 0;
    bool trusted = false;
    while (!trusted && (candidate = CertEnumCertificatesInStore(anchors.get(), candidate)))
    {
        tried++;
        if (verify(h, candidate, flags) == S_OK)
        {
            trusted = true;
            CertFreeCertificateContext(candidate);
        }
    }
    ok(trusted, "no trusted root among %u verified\n", tried);
}

/* Signed trust lists: ephemeral CNG signers, memory stores. */
struct Ephemeral
{
    NCRYPT_PROV_HANDLE prov{};
    NCRYPT_KEY_HANDLE key{};
    cert signer;
    bool init(const wchar_t *dnText)
    {
        if (NCryptOpenStorageProvider(&prov, MS_KEY_STORAGE_PROVIDER, 0) ||
            NCryptCreatePersistedKey(prov, &key, NCRYPT_RSA_ALGORITHM, nullptr, 0, 0) ||
            NCryptFinalizeKey(key, 0))
            return false;
        DWORD n = 0;
        if (!CertStrToNameW(1, dnText, CERT_X500_NAME_STR, nullptr, nullptr, &n, nullptr))
            return false;
        std::vector<BYTE> name(n);
        CertStrToNameW(1, dnText, CERT_X500_NAME_STR, nullptr, name.data(), &n, nullptr);
        CERT_NAME_BLOB dn{n, name.data()};
        CRYPT_ALGORITHM_IDENTIFIER alg{const_cast<char *>(szOID_RSA_SHA256RSA)};
        DWORD pubSize = 0;
        if (!CryptExportPublicKeyInfo(key, CERT_NCRYPT_KEY_SPEC, 1, nullptr, &pubSize))
            return false;
        std::vector<BYTE> pub(pubSize);
        auto p = reinterpret_cast<PCERT_PUBLIC_KEY_INFO>(pub.data());
        if (!CryptExportPublicKeyInfo(key, CERT_NCRYPT_KEY_SPEC, 1, p, &pubSize))
            return false;
        BYTE serial[16];
        BCryptGenRandom(nullptr, serial, sizeof(serial), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        serial[15] &= 0x7f;
        CERT_INFO ci{};
        ci.dwVersion = CERT_V3;
        ci.SerialNumber = {sizeof(serial), serial};
        ci.SignatureAlgorithm = alg;
        ci.Issuer = dn;
        ci.Subject = dn;
        ci.SubjectPublicKeyInfo = *p;
        SYSTEMTIME now{};
        GetSystemTime(&now);
        SystemTimeToFileTime(&now, &ci.NotBefore);
        ++now.wYear;
        SystemTimeToFileTime(&now, &ci.NotAfter);
        DWORD size = 0;
        if (!CryptSignAndEncodeCertificate(key, CERT_NCRYPT_KEY_SPEC, 1, X509_CERT_TO_BE_SIGNED, &ci,
                                           &alg, nullptr, nullptr, &size))
            return false;
        std::vector<BYTE> der(size);
        if (!CryptSignAndEncodeCertificate(key, CERT_NCRYPT_KEY_SPEC, 1, X509_CERT_TO_BE_SIGNED, &ci,
                                           &alg, nullptr, der.data(), &size))
            return false;
        signer.reset(CertCreateCertificateContext(1, der.data(), size));
        CERT_KEY_CONTEXT ctx{sizeof(ctx)};
        ctx.hNCryptKey = key;
        ctx.dwKeySpec = CERT_NCRYPT_KEY_SPEC;
        return signer && CertSetCertificateContextProperty(signer.get(), CERT_KEY_CONTEXT_PROP_ID,
                                                           CERT_STORE_NO_CRYPT_RELEASE_FLAG, &ctx);
    }
    ~Ephemeral()
    {
        signer.reset();
        if (key)
            NCryptFreeObject(key);
        if (prov)
            NCryptFreeObject(prov);
    }
};

struct FreeCtl
{
    void operator()(PCCTL_CONTEXT p) const { CertFreeCTLContext(p); }
};
using Ctl = std::unique_ptr<const CTL_CONTEXT, FreeCtl>;

Ctl find_ctl(HCERTSTORE s, LPCSTR usage, PCCERT_CONTEXT signer)
{
    PCCTL_CONTEXT it = nullptr;
    while ((it = CertEnumCTLsInStore(s, it)))
    {
        auto p = it->pCtlInfo;
        if (p->SubjectUsage.cUsageIdentifier != 1 || strcmp(p->SubjectUsage.rgpszUsageIdentifier[0], usage))
            continue;
        CMSG_CTRL_VERIFY_SIGNATURE_EX_PARA sig{sizeof(sig)};
        sig.dwSignerType = CMSG_VERIFY_SIGNER_CERT;
        sig.pvSigner = const_cast<CERT_CONTEXT *>(signer);
        if (CryptMsgControl(it->hCryptMsg, 0, CMSG_CTRL_VERIFY_SIGNATURE_EX, &sig))
            return Ctl(it);
    }
    return Ctl();
}

} // namespace

START_TEST(contracts)
{
    HMODULE h = load_cryptdlg();
    if (!h)
        return;
    auto untrusted = fixture(untrusted_cer, sizeof(untrusted_cer));
    auto expired = fixture(expired_cer, sizeof(expired_cer));
    if (!untrusted || !expired)
        return;
    test_exports(h);
    test_formatters(h);
    test_codecs(h, untrusted.get());
    test_names(h, untrusted.get());
    test_mutations(h, untrusted.get());
    test_trust(h, untrusted.get(), expired.get());
    FreeLibrary(h);
}

START_TEST(signed_lists)
{
    HMODULE h = load_cryptdlg();
    if (!h)
        return;
    auto modify = reinterpret_cast<decltype(&CertModifyCertificatesToTrust)>(
        GetProcAddress(h, "CertModifyCertificatesToTrust"));
    Ephemeral alice, bob;
    if (!alice.init(L"CN=Orosi isolated CTL signer A") || !bob.init(L"CN=Orosi isolated CTL signer B"))
    {
        /* Missing CNG/Crypt32 contracts are platform gaps (CRYPTO-CONTRACT-GAPS.md). */
        skip("ephemeral CNG signer unavailable: %lu\n", GetLastError());
        FreeLibrary(h);
        return;
    }
    auto s = memory();
    LPCSTR purpose = szOID_PKIX_KP_EMAIL_PROTECTION;
    CTL_MODIFY_REQUEST r{bob.signer.get(), CTL_MODIFY_REQUEST_ADD_TRUSTED, 0};
    auto apply = [&](DWORD op, PCCERT_CONTEXT signer) {
        r.dwOperation = op;
        HRESULT hr = modify(1, &r, purpose, nullptr, s.get(), signer);
        ok(hr == S_OK && r.dwError == 0, "signed mutation %lu: hr 0x%lx error 0x%lx\n", op, hr, r.dwError);
    };
    apply(CTL_MODIFY_REQUEST_ADD_TRUSTED, alice.signer.get());
    auto first = find_ctl(s.get(), purpose, alice.signer.get());
    ok(first && first->pCtlInfo->cCTLEntry == 1, "verified allow signature and entry\n");
    if (!first)
    {
        FreeLibrary(h);
        return;
    }
    auto signers = memory();
    CertAddCertificateContextToStore(signers.get(), alice.signer.get(), CERT_STORE_ADD_NEW, nullptr);
    BYTE digest[32];
    DWORD cbDigest = sizeof(digest);
    ok(CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, nullptr, bob.signer->pbCertEncoded,
                             bob.signer->cbCertEncoded, digest, &cbDigest), "subject digest\n");
    CTL_ANY_SUBJECT_INFO subject{first->pCtlInfo->SubjectAlgorithm, {cbDigest, digest}};
    ok(CertFindSubjectInCTL(0, CTL_ANY_SUBJECT_TYPE, &subject, first.get(), 0) != nullptr,
       "signed subject identifier\n");
    HCERTSTORE lists = s.get(), authorized = signers.get();
    CTL_VERIFY_USAGE_PARA vp{sizeof(vp)};
    vp.cCtlStore = 1;
    vp.rghCtlStore = &lists;
    vp.cSignerStore = 1;
    vp.rghSignerStore = &authorized;
    vp.ListIdentifier = first->pCtlInfo->ListIdentifier;
    CTL_VERIFY_USAGE_STATUS vs{sizeof(vs)};
    ok(CertVerifyCTLUsage(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, CTL_ANY_SUBJECT_TYPE, &subject,
                          &first->pCtlInfo->SubjectUsage,
                          CERT_VERIFY_INHIBIT_CTL_UPDATE_FLAG | CERT_VERIFY_TRUSTED_SIGNERS_FLAG, &vp, &vs),
       "CertVerifyCTLUsage with the isolated signer: %lu\n", GetLastError());
    apply(CTL_MODIFY_REQUEST_ADD_TRUSTED, bob.signer.get());
    ok(find_ctl(s.get(), purpose, bob.signer.get()) != nullptr, "independent signer\n");
    apply(CTL_MODIFY_REQUEST_ADD_NOT_TRUSTED, alice.signer.get());
    auto positive = find_ctl(s.get(), purpose, alice.signer.get());
    auto negative = find_ctl(s.get(), szOID_DISALLOWED_LIST, alice.signer.get());
    ok(positive && !positive->pCtlInfo->cCTLEntry && negative && negative->pCtlInfo->cCTLEntry == 1,
       "signed deny isolated from positive membership\n");
    if (positive)
        ok(positive->pCtlInfo->SequenceNumber.pbData[0] > first->pCtlInfo->SequenceNumber.pbData[0],
           "sequence advances\n");
    auto roots = memory();
    CertAddCertificateContextToStore(roots.get(), alice.signer.get(), CERT_STORE_ADD_NEW, nullptr);
    CERT_CHAIN_ENGINE_CONFIG config{sizeof(config)};
    config.hExclusiveRoot = roots.get();
    HCERTCHAINENGINE engine{};
    ok(CertCreateCertificateChainEngine(&config, &engine), "exclusive-root engine: %lu\n", GetLastError());
    if (engine)
    {
        FILETIME now{};
        GetSystemTimeAsFileTime(&now);
        const DWORD flags = CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL | CERT_CHAIN_DISABLE_AIA;
        ok(signedListDenies(s.get(), engine, bob.signer.get(), purpose, now, flags), "authenticated deny\n");
        ok(!signedListDenies(s.get(), engine, bob.signer.get(), szOID_PKIX_KP_SERVER_AUTH, now, flags),
           "deny purpose isolation\n");
        CERT_CHAIN_PARA cp{sizeof(cp)};
        PCCERT_CHAIN_CONTEXT raw{};
        if (CertGetCertificateChain(engine, bob.signer.get(), &now, roots.get(), &cp, flags, nullptr, &raw))
        {
            CERT_VERIFY_CERTIFICATE_TRUST projection{sizeof(projection)};
            projection.pccert = bob.signer.get();
            projection.pszUsageOid = const_cast<LPSTR>(purpose);
            DWORD count{}, errors{};
            DATA_BLOB *info{};
            projection.pcChain = &count;
            projection.prgpbTrustInfo = &info;
            projection.pdwErrors = &errors;
            CRYPT_PROVIDER_DATA data{sizeof(data)};
            data.sftSystemTime = now;
            HRESULT result = projectChain(data, projection, raw, engine, s.get(), flags);
            static const BYTE denyDER[] = {0x30, 19, 0x30, 17, 6, 10, 0x2b, 6, 1, 4, 1,
                                           0x82, 0x37, 10, 4, 1, 0x31, 3, 2, 1, 2};
            ok(result == TRUST_E_EXPLICIT_DISTRUST && (errors & CERT_VALIDITY_EXPLICITLY_DISTRUSTED) &&
               count && info && info[0].cbData == sizeof(denyDER) &&
               !memcmp(info[0].pbData, denyDER, sizeof(denyDER)),
               "per-certificate distrust evidence: hr 0x%lx errors 0x%lx\n", result, errors);
            if (info)
            {
                for (DWORD i = 0; i < count; i++)
                    if (info[i].cbData && info[i].pbData)
                        LocalFree(info[i].pbData);
                LocalFree(info);
            }
            CertFreeCertificateChain(raw);
        }
        else
            ok(0, "signed deny subject chain: %lu\n", GetLastError());
        CertFreeCertificateChainEngine(engine);
    }
    FreeLibrary(h);
}

namespace {
struct Binding
{
    const char *group, *oid, *function;
};
const Binding bindings[] = {
    {"CryptDllEncodeObject", "1.3.6.1.4.1.311.16.4", "EncodeRecipientID"},
    {"CryptDllDecodeObject", "1.3.6.1.4.1.311.16.4", "DecodeRecipientID"},
    {"CryptDllEncodeObject", "1.3.6.1.4.1.311.16.1.1", "EncodeAttrSequence"},
    {"CryptDllDecodeObject", "1.3.6.1.4.1.311.16.1.1", "DecodeAttrSequence"},
    {"CryptDllFormatObject", "1.3.6.1.5.5.7.3.4", "FormatPKIXEmailProtection"},
    {"CryptDllFormatObject", "2.5.29.32", "FormatVerisignExtension"},
    {"Initialization", nullptr, "CertTrustInit"},
    {"Certificate", nullptr, "WintrustCertificateTrust"},
    {"FinalPolicy", nullptr, "CertTrustFinalPolicy"},
    {"CertCheck", nullptr, "CertTrustCertPolicy"},
    {"Cleanup", nullptr, "CertTrustCleanup"}};

void inspect(HKEY root, bool installed)
{
    for (auto &b : bindings)
    {
        char path[512], value[1024];
        if (b.oid)
            sprintf(path, "SOFTWARE\\Microsoft\\Cryptography\\OID\\EncodingType 1\\%s\\%s", b.group, b.oid);
        else
            sprintf(path, "SOFTWARE\\Microsoft\\Cryptography\\Providers\\Trust\\%s\\"
                          "{7801EBD0-CF4B-11D0-851F-0060979387EA}", b.group);
        DWORD cb = sizeof(value);
        LONG rc = RegGetValueA(root, path, b.oid ? "FuncName" : "$Function", RRF_RT_REG_SZ, nullptr, value, &cb);
        if (!installed)
        {
            ok(rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND, "residual binding %s: %ld\n", path, rc);
            continue;
        }
        ok(rc == ERROR_SUCCESS && !strcmp(value, b.function), "registered function %s: %ld\n", path, rc);
        cb = sizeof(value);
        rc = RegGetValueA(root, path, b.oid ? "Dll" : "$DLL", RRF_RT_REG_SZ, nullptr, value, &cb);
        ok(rc == ERROR_SUCCESS, "registered DLL %s: %ld\n", path, rc);
        if (rc == ERROR_SUCCESS)
        {
            const char *name = strrchr(value, '\\');
            name = name ? name + 1 : value;
            ok(!_stricmp(name, strcmp(b.group, "Certificate") ? "cryptdlg.dll" : "wintrust.dll"),
               "registered module %s for %s\n", value, path);
        }
    }
}
} // namespace

START_TEST(registration)
{
    char path[128];
    sprintf(path, "Software\\Orosi-CryptDlg-registration-%lu-%lu", GetCurrentProcessId(), GetTickCount());
    HKEY root{};
    DWORD disposition{};
    if (RegCreateKeyExA(HKEY_CURRENT_USER, path, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &root,
                        &disposition) != ERROR_SUCCESS || disposition != REG_CREATED_NEW_KEY)
    {
        ok(0, "isolated namespace\n");
        return;
    }
    /* Process-local HKLM view: registration never reaches the machine hive. */
    if (RegOverridePredefKey(HKEY_LOCAL_MACHINE, root) != ERROR_SUCCESS)
    {
        skip("RegOverridePredefKey unavailable\n");
        RegCloseKey(root);
        RegDeleteTreeA(HKEY_CURRENT_USER, path);
        return;
    }
    inspect(root, false);
    HMODULE h = load_cryptdlg();
    if (h)
    {
        using Fn = HRESULT(WINAPI *)();
        auto add = reinterpret_cast<Fn>(GetProcAddress(h, "DllRegisterServer"));
        auto remove = reinterpret_cast<Fn>(GetProcAddress(h, "DllUnregisterServer"));
        HRESULT hr = add();
        ok(hr == S_OK, "DllRegisterServer 0x%lx\n", hr);
        inspect(root, true);
        for (auto &b : bindings)
        {
            if (!b.oid)
                continue;
            HCRYPTOIDFUNCSET set = CryptInitOIDFunctionSet(b.group, 0);
            void *address{};
            HCRYPTOIDFUNCADDR token{};
            BOOL found = set && CryptGetOIDFunctionAddress(set, X509_ASN_ENCODING, b.oid, 0, &address, &token);
            ok(found, "OID dispatch %s %s\n", b.group, b.oid);
            if (!found)
                continue;
            bool matched = address == reinterpret_cast<void *>(GetProcAddress(h, b.function));
            HMODULE resolved{};
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(address), &resolved);
            /* Windows gives its built-in Crypt32 policy formatter precedence for 2.5.29.32. */
            bool builtIn = !matched && !strcmp(b.function, "FormatVerisignExtension") &&
                           resolved == GetModuleHandleW(L"crypt32.dll");
            CryptFreeOIDFunctionAddress(token, 0);
            ok(matched || builtIn, "%s resolves to the module (built-in %d)\n", b.function, builtIn);
            trace("%s -> %s\n", b.function, matched ? "cryptdlg" : builtIn ? "crypt32 built-in" : "other");
        }
        GUID action = CERT_CERTIFICATE_ACTION_VERIFY;
        CRYPT_PROVIDER_FUNCTIONS functions{sizeof(functions)};
        ok(WintrustLoadFunctionPointers(&action, &functions), "WinTrust provider loads\n");
        ok(reinterpret_cast<FARPROC>(functions.pfnInitialize) == GetProcAddress(h, "CertTrustInit") &&
           reinterpret_cast<FARPROC>(functions.pfnFinalPolicy) == GetProcAddress(h, "CertTrustFinalPolicy"),
           "WinTrust callback resolution\n");
        hr = remove();
        ok(hr == S_OK, "DllUnregisterServer 0x%lx\n", hr);
        inspect(root, false);
        FreeLibrary(h);
    }
    RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr);
    RegCloseKey(root);
    RegDeleteTreeA(HKEY_CURRENT_USER, path);
}
