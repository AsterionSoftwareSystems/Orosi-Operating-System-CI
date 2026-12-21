/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test how a signed message carries and returns a non-data inner content (PKCS #7 v1 vs CMS v3)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <wincrypt.h>

/* Rows measured on Windows 11 26100.1742 with a stand-in TSTInfo SEQUENCE { INTEGER 1, NULL } */
static const BYTE Bare[] = { 0x30, 0x05, 0x02, 0x01, 0x01, 0x05, 0x00 };
static const BYTE Wrapped[] = { 0x04, 0x07, 0x30, 0x05, 0x02, 0x01, 0x01, 0x05, 0x00 };
static const BYTE Doubled[] = { 0x04, 0x09, 0x04, 0x07, 0x30, 0x05, 0x02, 0x01, 0x01, 0x05, 0x00 };
static const char TstInfoOid[] = "1.2.840.113549.1.9.16.1.4";
static const BYTE TstInfoOidDer[] = { 0x06, 0x0b, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x10, 0x01, 0x04 };
static const BYTE SignedDataOidDer[] = { 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x02 };

/* ContentInfo { signedData, [0] { SignedData { version, SET {}, encap { OID, [0] { Content } }, SET {} } } } */
static DWORD
BuildMessage(
    _In_ BYTE Version,
    _In_reads_(ContentSize) const BYTE *Content,
    _In_ DWORD ContentSize,
    _Out_writes_(128) BYTE *Message)
{
    BYTE *p = Message;
    DWORD EncapSize = sizeof(TstInfoOidDer) + 2 + ContentSize;
    DWORD SignedSize = 3 + 2 + 2 + EncapSize + 2;
    DWORD WrapSize = 2 + SignedSize;
    DWORD InfoSize = sizeof(SignedDataOidDer) + 2 + WrapSize;

    *p++ = 0x30; *p++ = (BYTE)InfoSize;
    memcpy(p, SignedDataOidDer, sizeof(SignedDataOidDer)); p += sizeof(SignedDataOidDer);
    *p++ = 0xa0; *p++ = (BYTE)WrapSize;
    *p++ = 0x30; *p++ = (BYTE)SignedSize;
    *p++ = 0x02; *p++ = 0x01; *p++ = Version;
    *p++ = 0x31; *p++ = 0x00;
    *p++ = 0x30; *p++ = (BYTE)EncapSize;
    memcpy(p, TstInfoOidDer, sizeof(TstInfoOidDer)); p += sizeof(TstInfoOidDer);
    *p++ = 0xa0; *p++ = (BYTE)ContentSize;
    memcpy(p, Content, ContentSize); p += ContentSize;
    *p++ = 0x31; *p++ = 0x00;
    return (DWORD)(p - Message);
}

static void
TestDecode(void)
{
    static const struct
    {
        BYTE Version;
        const BYTE *Content;
        DWORD ContentSize;
        BOOL Decodes;
        const BYTE *Expected;
        DWORD ExpectedSize;
    } Cases[] =
    {
        /* PKCS #7 v1: the content is returned as it is */
        { 1, Bare, sizeof(Bare), TRUE, Bare, sizeof(Bare) },
        { 1, Wrapped, sizeof(Wrapped), TRUE, Wrapped, sizeof(Wrapped) },
        { 1, Doubled, sizeof(Doubled), TRUE, Doubled, sizeof(Doubled) },
        /* CMS v3: the content must be an OCTET STRING and exactly one is removed */
        { 3, Bare, sizeof(Bare), FALSE, NULL, 0 },
        { 3, Wrapped, sizeof(Wrapped), TRUE, Bare, sizeof(Bare) },
        { 3, Doubled, sizeof(Doubled), TRUE, Wrapped, sizeof(Wrapped) },
    };
    BYTE Message[128], Content[128];
    char Type[64];
    HCRYPTMSG Msg;
    DWORD i, Size, MessageSize;
    BOOL Ret;

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        winetest_push_context("decode v%u case %lu", Cases[i].Version, i);
        MessageSize = BuildMessage(Cases[i].Version, Cases[i].Content, Cases[i].ContentSize, Message);
        Msg = CryptMsgOpenToDecode(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, 0, 0, NULL, NULL);
        ok(Msg != NULL, "CryptMsgOpenToDecode failed: %lu\n", GetLastError());
        if (Msg != NULL)
        {
            SetLastError(0xdeadbeef);
            Ret = CryptMsgUpdate(Msg, Message, MessageSize, TRUE);
            ok(Ret == Cases[i].Decodes, "CryptMsgUpdate returned %d (%lx)\n", Ret, GetLastError());
            if (!Cases[i].Decodes)
                ok_hex(GetLastError(), CRYPT_E_ASN1_BADTAG);
            if (Ret && Cases[i].Decodes)
            {
                Size = sizeof(Type);
                ok(CryptMsgGetParam(Msg, CMSG_INNER_CONTENT_TYPE_PARAM, 0, Type, &Size) && !strcmp(Type, TstInfoOid),
                   "Inner content type %s (%lu)\n", Type, GetLastError());
                Size = sizeof(Content);
                ok(CryptMsgGetParam(Msg, CMSG_CONTENT_PARAM, 0, Content, &Size),
                   "CMSG_CONTENT_PARAM failed: %lu\n", GetLastError());
                ok(Size == Cases[i].ExpectedSize && !memcmp(Content, Cases[i].Expected, Size),
                   "Content %lu bytes, first %02x, expected %lu bytes\n", Size, Content[0], Cases[i].ExpectedSize);
            }
            CryptMsgClose(Msg);
        }
        winetest_pop_context();
    }
}

static void
TestEncode(void)
{
    static const struct
    {
        DWORD Flags;
        const BYTE *Content;
        DWORD ContentSize;
        DWORD Version;
        const BYTE *Encoded;
        DWORD EncodedSize;
    } Cases[] =
    {
        /* Without the CMS flag the update data goes raw into [0] and the message is v1 */
        { 0, Bare, sizeof(Bare), CMSG_SIGNED_DATA_V1, Bare, sizeof(Bare) },
        { 0, Wrapped, sizeof(Wrapped), CMSG_SIGNED_DATA_V1, Wrapped, sizeof(Wrapped) },
        /* With it the data is encapsulated in an OCTET STRING and the message is v3 */
        { CMSG_CMS_ENCAPSULATED_CONTENT_FLAG, Bare, sizeof(Bare), CMSG_SIGNED_DATA_V3, Wrapped, sizeof(Wrapped) },
        { CMSG_CMS_ENCAPSULATED_CONTENT_FLAG, Wrapped, sizeof(Wrapped), CMSG_SIGNED_DATA_V3, Doubled, sizeof(Doubled) },
    };
    CMSG_SIGNED_ENCODE_INFO Info = { sizeof(Info) };
    BYTE Encoded[128];
    HCRYPTMSG Msg;
    DWORD i, j, Size, Version;
    BOOL Found;

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        winetest_push_context("encode case %lu", i);
        Msg = CryptMsgOpenToEncode(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, Cases[i].Flags, CMSG_SIGNED, &Info,
                                   (LPSTR)TstInfoOid, NULL);
        ok(Msg != NULL, "CryptMsgOpenToEncode failed: %lu\n", GetLastError());
        if (Msg != NULL)
        {
            ok(CryptMsgUpdate(Msg, Cases[i].Content, Cases[i].ContentSize, TRUE), "CryptMsgUpdate failed: %lu\n",
               GetLastError());
            Size = sizeof(Version);
            ok(CryptMsgGetParam(Msg, CMSG_VERSION_PARAM, 0, &Version, &Size), "CMSG_VERSION_PARAM failed: %lu\n",
               GetLastError());
            ok_hex(Version, Cases[i].Version);
            Size = sizeof(Encoded);
            ok(CryptMsgGetParam(Msg, CMSG_BARE_CONTENT_PARAM, 0, Encoded, &Size), "CMSG_BARE_CONTENT_PARAM failed: %lu\n",
               GetLastError());
            /* The encapsulated content follows the eContentType OID as [0] { Encoded } */
            Found = FALSE;
            for (j = 0; j + sizeof(TstInfoOidDer) + 2 + Cases[i].EncodedSize <= Size; j++)
            {
                if (!memcmp(Encoded + j, TstInfoOidDer, sizeof(TstInfoOidDer)))
                {
                    const BYTE *p = Encoded + j + sizeof(TstInfoOidDer);
                    Found = p[0] == 0xa0 && p[1] == Cases[i].EncodedSize &&
                            !memcmp(p + 2, Cases[i].Encoded, Cases[i].EncodedSize);
                    ok(Found, "[0] holds %02x %02x %02x ..., expected %lu bytes starting %02x\n", p[0], p[1], p[2],
                       Cases[i].EncodedSize, Cases[i].Encoded[0]);
                    break;
                }
            }
            ok(Found, "Encapsulated content not found\n");
            CryptMsgClose(Msg);
        }
        winetest_pop_context();
    }
}

START_TEST(SignedContentParam)
{
    TestDecode();
    TestEncode();
}
