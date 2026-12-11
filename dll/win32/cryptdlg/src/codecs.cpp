// SPDX-License-Identifier: LGPL-2.1-or-later
#include "common.hpp"
#include "cryptres.h"
#include <memory>
#include <vector>
using namespace cd;
namespace {
using Bytes = std::vector<BYTE>;
Bytes encoded(DWORD enc, LPCSTR type, const void *p) {
  DWORD n = 0;
  checked(CryptEncodeObject(enc, type, p, nullptr, &n));
  Bytes b(n);
  checked(CryptEncodeObject(enc, type, p, b.data(), &n));
  b.resize(n);
  return b;
}
struct Recipient {
  DWORD choice;
  CERT_NAME_BLOB issuer;
  CRYPT_INTEGER_BLOB serial;
};
bool space(void *out, DWORD *size, DWORD need) {
  require(size);
  if (out && *size < need) {
    *size = need;
    throw Failure{ERROR_MORE_DATA};
  }
  *size = need;
  return out != nullptr;
}
DWORD aligned(DWORD n) {
  return narrow((uint64_t(n) + sizeof(void *) - 1) &
                ~uint64_t(sizeof(void *) - 1));
}
template <size_t N> BOOL text(const wchar_t (&s)[N], void *out, DWORD *size) {
  require(size != nullptr);
  auto capacity = out ? *size : 0;
  *size = sizeof(s);
  if (!out)
    return TRUE;
  if (capacity < sizeof(s))
    return FALSE;
  memcpy(out, s, sizeof(s));
  return TRUE;
}
} // namespace
extern "C" BOOL WINAPI EncodeAttrSequence(DWORD enc, LPCSTR, const void *info,
                                          BYTE *out, DWORD *size) {
  return boundary([&]() -> BOOL {
    require(info && size);
    auto &a = *static_cast<const CRYPT_ATTRIBUTES *>(info);
    require(a.cAttr <= 0xfffff && (!a.cAttr || a.rgAttr));
    std::vector<Bytes> buffers(a.cAttr);
    std::vector<CRYPT_DER_BLOB> items(a.cAttr);
    for (DWORD i = 0; i < a.cAttr; i++) {
      auto &v = a.rgAttr[i];
      require(v.pszObjId && (!v.cValue || v.rgValue));
      buffers[i] = encoded(enc, PKCS_ATTRIBUTE, &v);
      items[i] = {narrow(buffers[i].size()), buffers[i].data()};
    }
    CRYPT_SEQUENCE_OF_ANY seq{a.cAttr, items.data()};
    return CryptEncodeObject(enc, X509_SEQUENCE_OF_ANY, &seq, out, size);
  });
}
extern "C" BOOL WINAPI DecodeAttrSequence(DWORD enc, LPCSTR, const BYTE *data,
                                          DWORD len, DWORD flags, void *out,
                                          DWORD *size) {
  return boundary([&]() -> BOOL {
    require(data && len && size);
    auto seq =
        decode<CRYPT_SEQUENCE_OF_ANY>(enc, X509_SEQUENCE_OF_ANY, data, len);
    require(seq->cValue <= 0xfffff, CRYPT_E_ASN1_LARGE);
    size_t header = sizeof(CRYPT_ATTRIBUTES) +
                    sizeof(CRYPT_ATTRIBUTE) * size_t(seq->cValue);
    DWORD needed = sizeof(CRYPT_ATTRIBUTES);
    std::vector<DWORD> sizes(seq->cValue);
    flags &= ~(CRYPT_DECODE_ALLOC_FLAG | CRYPT_DECODE_NOCOPY_FLAG |
               CRYPT_DECODE_SHARE_OID_STRING_FLAG);
    for (DWORD i = 0; i < seq->cValue; i++) {
      auto &v = seq->rgValue[i];
      checked(CryptDecodeObject(enc, PKCS_ATTRIBUTE, v.pbData, v.cbData, flags,
                                nullptr, &sizes[i]));
      needed = narrow(uint64_t(needed) + aligned(sizes[i]));
    }
    if (!space(out, size, needed))
      return TRUE;
    auto a = static_cast<CRYPT_ATTRIBUTES *>(out);
    a->cAttr = seq->cValue;
    a->rgAttr = reinterpret_cast<CRYPT_ATTRIBUTE *>(a + 1);
    auto p = static_cast<BYTE *>(out) + header;
    for (DWORD i = 0; i < a->cAttr; i++) {
      auto &v = seq->rgValue[i];
      auto n = sizes[i];
      std::vector<BYTE> scratch(n);
      checked(CryptDecodeObject(enc, PKCS_ATTRIBUTE, v.pbData, v.cbData,
                                flags & ~CRYPT_DECODE_SHARE_OID_STRING_FLAG,
                                scratch.data(), &n));
      require(n >= sizeof(CRYPT_ATTRIBUTE), ERROR_INVALID_DATA);
      auto &src = *reinterpret_cast<CRYPT_ATTRIBUTE *>(scratch.data());
      auto &dst = a->rgAttr[i];
      dst = src;
      auto body = scratch.data() + sizeof(src);
      memcpy(p, body, n - sizeof(src));
      auto relocate = [&](const void *ptr) -> BYTE * {
        if (!ptr)
          return nullptr;
        auto bytes = static_cast<const BYTE *>(ptr);
        require(bytes >= body && bytes <= scratch.data() + n,
                ERROR_INVALID_DATA);
        return p + (bytes - body);
      };
      dst.pszObjId = reinterpret_cast<LPSTR>(relocate(src.pszObjId));
      dst.rgValue = reinterpret_cast<CRYPT_ATTR_BLOB *>(relocate(src.rgValue));
      for (DWORD j = 0; j < src.cValue; j++)
        dst.rgValue[j].pbData = relocate(src.rgValue[j].pbData);
      p += aligned(sizes[i]) - sizeof(src);
    }
    return TRUE;
  });
}
extern "C" BOOL WINAPI EncodeRecipientID(DWORD enc, LPCSTR, const void *info,
                                         BYTE *out, DWORD *size) {
  return boundary([&]() -> BOOL {
    require(info && size);
    auto &r = *static_cast<const Recipient *>(info);
    require(r.choice == 0 && r.issuer.cbData && r.issuer.pbData &&
            r.serial.cbData && r.serial.pbData);
    auto serial = encoded(enc, X509_MULTI_BYTE_INTEGER, &r.serial);
    CRYPT_DER_BLOB parts[] = {r.issuer, {narrow(serial.size()), serial.data()}};
    CRYPT_SEQUENCE_OF_ANY seq{2, parts};
    return CryptEncodeObject(enc, X509_SEQUENCE_OF_ANY, &seq, out, size);
  });
}
extern "C" BOOL WINAPI DecodeRecipientID(DWORD enc, LPCSTR, const BYTE *data,
                                         DWORD len, DWORD flags, void *out,
                                         DWORD *size) {
  return boundary([&]() -> BOOL {
    require(data && len && size);
    auto seq = decode<CRYPT_SEQUENCE_OF_ANY>(enc, X509_SEQUENCE_OF_ANY, data,
                                             len, flags);
    require(seq->cValue == 2, CRYPT_E_ASN1_BADARGS);
    auto &issuer = seq->rgValue[0];
    auto &sn = seq->rgValue[1];
    auto serial = decode<CRYPT_INTEGER_BLOB>(enc, X509_MULTI_BYTE_INTEGER,
                                             sn.pbData, sn.cbData, flags);
    DWORD n =
        narrow(sizeof(Recipient) + uint64_t(issuer.cbData) + serial->cbData);
    if (!space(out, size, n))
      return TRUE;
    auto r = static_cast<Recipient *>(out);
    auto tail = reinterpret_cast<BYTE *>(r + 1);
    r->choice = 0;
    r->issuer = {issuer.cbData, tail};
    memcpy(tail, issuer.pbData, issuer.cbData);
    tail += issuer.cbData;
    r->serial = {serial->cbData, tail};
    memcpy(tail, serial->pbData, serial->cbData);
    return TRUE;
  });
}
extern "C" BOOL WINAPI FormatPKIXEmailProtection(DWORD, DWORD, DWORD, void *,
                                                 LPCSTR, const BYTE *, DWORD,
                                                 void *out, DWORD *size) {
  return boundary(
      [&] { return text(L"E-Mail Encryption and Authentication", out, size); });
}
// Display text for the certificate policies extension (2.5.29.32). Orosi uses its
// own neutral, localizable wording (string table, IDS_POLICY_STATEMENT): it states
// that policy statements describe the issuer's practices and that trust comes from
// chain validation and local policy. No certification authority's notice text is
// reproduced. Size and fill semantics are those of the Windows formatter: the size
// query reports the byte count including the terminating NUL; a short buffer
// returns FALSE with the required size.
extern "C" BOOL WINAPI FormatVerisignExtension(DWORD, DWORD, DWORD, void *,
                                               LPCSTR, const BYTE *, DWORD,
                                               void *out, DWORD *size) {
  if (!size)
    return fail(ERROR_INVALID_PARAMETER);
  const wchar_t *textPtr = nullptr;
  int chars = LoadStringW(module, IDS_POLICY_STATEMENT,
                          reinterpret_cast<LPWSTR>(&textPtr), 0);
  if (chars <= 0 || !textPtr)
    return fail(ERROR_RESOURCE_DATA_NOT_FOUND);
  DWORD bytes = DWORD(chars + 1) * sizeof(wchar_t);
  DWORD capacity = out ? *size : 0;
  *size = bytes;
  if (!out)
    return TRUE;
  if (capacity < bytes)
    return FALSE;
  memcpy(out, textPtr, bytes - sizeof(wchar_t));
  static_cast<wchar_t *>(out)[chars] = L'\0';
  return TRUE;
}
