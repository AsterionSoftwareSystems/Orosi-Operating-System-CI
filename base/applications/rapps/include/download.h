/*
 * PROJECT:     LiberNT Applications Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Segmented parallel HTTP downloads
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#pragma once

#include <wininet.h>
#include <sha1.h>

#include <bcrypt.h>

/* Running digest of a download: SHA-256 (bcrypt) when the catalog gives a 64-digit hash, SHA-1 (ntdll A_SHA*) for a 40-digit one */
class CDownloadHash
{
    SHA_CTX m_Sha1;
    BCRYPT_ALG_HANDLE m_hAlg = NULL;
    BCRYPT_HASH_HANDLE m_hHash = NULL;
    BOOL m_bSha256 = FALSE;

  public:
    ~CDownloadHash()
    {
        if (m_hHash)
            BCryptDestroyHash(m_hHash);
        if (m_hAlg)
            BCryptCloseAlgorithmProvider(m_hAlg, 0);
    }
    static BOOL IsSha256(LPCWSTR lpHash) { return lpHash && wcslen(lpHash) == 64; }
    BOOL Init(LPCWSTR lpExpectedHash)
    {
        m_bSha256 = IsSha256(lpExpectedHash);
        if (!m_bSha256)
        {
            A_SHAInit(&m_Sha1);
            return TRUE;
        }
        return BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&m_hAlg, BCRYPT_SHA256_ALGORITHM, NULL, 0)) &&
               BCRYPT_SUCCESS(BCryptCreateHash(m_hAlg, &m_hHash, NULL, 0, NULL, 0, 0));
    }
    void Update(const void *Data, ULONG Length)
    {
        if (m_bSha256)
            BCryptHashData(m_hHash, (PUCHAR)Data, Length, 0);
        else
            A_SHAUpdate(&m_Sha1, (const unsigned char *)Data, Length);
    }
    /* TRUE when the digest equals the expected hex string (case-insensitive) */
    BOOL Final(LPCWSTR lpExpectedHash)
    {
        union { ULONG u[8]; UCHAR b[32]; } digest;
        ULONG cb = m_bSha256 ? 32 : 20;
        if (m_bSha256)
        {
            if (!m_hHash || !BCRYPT_SUCCESS(BCryptFinishHash(m_hHash, digest.b, cb, 0)))
                return FALSE;
        }
        else
        {
            A_SHAFinal(&m_Sha1, digest.u);
        }
        WCHAR buf[2 * 32 + 1];
        for (ULONG i = 0; i < cb; i++)
            StringCchPrintfW(buf + 2 * i, 3, L"%02x", digest.b[i]);
        return !_wcsicmp(buf, lpExpectedHash);
    }
};

struct DOWNLOAD_SINK
{
    PVOID Context;
    BOOL (*IsCancelled)(PVOID Context);
    LONGLONG volatile *Received;
};

struct DOWNLOAD_RESOURCE
{
    DWORD Status;
    ULONGLONG Length;
    BOOL AcceptsRanges;
    CStringW Url;
    CStringW Validator;
};

HINTERNET
OpenHttpDownload(HINTERNET hSession, LPCWSTR Url, DWORD Flags, DOWNLOAD_RESOURCE &Resource);

DWORD
DownloadToFile(
    HINTERNET hSession,
    HINTERNET hRequest,
    const DOWNLOAD_RESOURCE &Resource,
    DWORD Flags,
    HANDLE hFile,
    CDownloadHash *Hash,
    const DOWNLOAD_SINK &Sink,
    ULONGLONG &Received);

BOOL
VerifyIntegDigest(LPCWSTR lpHash, CDownloadHash *Context);
