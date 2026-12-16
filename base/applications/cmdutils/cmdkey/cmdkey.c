/*
 * PROJECT:     Orosi Credential Key Utility
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Create, list and delete stored credentials
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdio.h>
#include <wchar.h>
#include <windows.h>
#include <wincred.h>
#include <wincrypt.h>
#include <strsafe.h>
#include <conutils.h>

#include "resource.h"

#define PREFIX_GENERIC L"LegacyGeneric:target="
#define PREFIX_DOMAIN  L"Domain:target="
#define RAS_TARGET     L"*Session"

#ifndef CRED_TYPE_DOMAIN_EXTENDED
#define CRED_TYPE_DOMAIN_EXTENDED 6
#endif

enum CMDKEY_ACTION { ACT_NONE, ACT_ADD, ACT_GENERIC, ACT_DELETE, ACT_LIST };
enum TARGET_KIND { KIND_ANY, KIND_GENERIC, KIND_DOMAIN };

static const DWORD kDomainTypes[] =
{
    CRED_TYPE_DOMAIN_PASSWORD,
    CRED_TYPE_DOMAIN_CERTIFICATE,
    CRED_TYPE_DOMAIN_VISIBLE_PASSWORD,
    CRED_TYPE_DOMAIN_EXTENDED,
};

static LPCWSTR
SwitchValue(LPCWSTR arg, LPCWSTR name)
{
    size_t len = wcslen(name);

    if (arg[0] != L'/' && arg[0] != L'-')
        return NULL;
    if (_wcsnicmp(arg + 1, name, len) != 0)
        return NULL;
    if (arg[1 + len] == L'\0')
        return arg + 1 + len;
    if (arg[1 + len] == L':')
        return arg + 2 + len;
    return NULL;
}

static void
PrintError(DWORD error)
{
    ConPuts(StdOut, L"\nCMDKEY: ");
    ConMsgPuts(StdOut, FORMAT_MESSAGE_FROM_SYSTEM, NULL, error, LANG_USER_DEFAULT);
}

static LPCWSTR
SplitTarget(LPCWSTR target, enum TARGET_KIND *kind)
{
    size_t lenGeneric = wcslen(PREFIX_GENERIC);
    size_t lenDomain = wcslen(PREFIX_DOMAIN);

    if (_wcsnicmp(target, PREFIX_GENERIC, lenGeneric) == 0)
    {
        *kind = KIND_GENERIC;
        return target + lenGeneric;
    }
    if (_wcsnicmp(target, PREFIX_DOMAIN, lenDomain) == 0)
    {
        *kind = KIND_DOMAIN;
        return target + lenDomain;
    }
    *kind = KIND_ANY;
    return target;
}

static BOOL
IsGenericType(DWORD type)
{
    return type == CRED_TYPE_GENERIC || type == CRED_TYPE_GENERIC_CERTIFICATE;
}

static UINT
TypeStringId(DWORD type)
{
    switch (type)
    {
        case CRED_TYPE_GENERIC:                 return IDS_TYPE_GENERIC;
        case CRED_TYPE_DOMAIN_PASSWORD:         return IDS_TYPE_DOMAIN_PASSWORD;
        case CRED_TYPE_DOMAIN_CERTIFICATE:      return IDS_TYPE_DOMAIN_CERTIFICATE;
        case CRED_TYPE_DOMAIN_VISIBLE_PASSWORD: return IDS_TYPE_DOMAIN_VISIBLE;
        case CRED_TYPE_GENERIC_CERTIFICATE:     return IDS_TYPE_GENERIC_CERTIFICATE;
        case CRED_TYPE_DOMAIN_EXTENDED:         return IDS_TYPE_DOMAIN_EXTENDED;
        default:                                return IDS_TYPE_UNKNOWN;
    }
}

static int
ListCredentials(LPCWSTR filter)
{
    enum TARGET_KIND kind = KIND_ANY;
    LPCWSTR name = NULL;
    PCREDENTIALW *creds = NULL;
    DWORD count = 0, i, shown = 0;

    if (filter && filter[0])
    {
        name = SplitTarget(filter, &kind);
        ConResPrintf(StdOut, IDS_LIST_HEADER_TARGET, filter);
    }
    else
    {
        ConResPuts(StdOut, IDS_LIST_HEADER);
    }

    if (!CredEnumerateW(name, 0, &count, &creds))
    {
        DWORD error = GetLastError();

        if (error != ERROR_NOT_FOUND)
        {
            PrintError(error);
            return 1;
        }
        count = 0;
    }

    for (i = 0; i < count; i++)
    {
        PCREDENTIALW cred = creds[i];

        if ((kind == KIND_GENERIC && !IsGenericType(cred->Type)) ||
            (kind == KIND_DOMAIN && IsGenericType(cred->Type)) ||
            (name && !wcschr(name, L'*') && _wcsicmp(cred->TargetName, name) != 0))
        {
            continue;
        }

        ConResPrintf(StdOut, IDS_LIST_TARGET,
                     name ? L"" : (IsGenericType(cred->Type) ? PREFIX_GENERIC : PREFIX_DOMAIN),
                     cred->TargetName);
        ConResPuts(StdOut, IDS_LIST_TYPE);
        ConResPuts(StdOut, TypeStringId(cred->Type));
        ConPuts(StdOut, L"\n");
        if (cred->UserName && cred->UserName[0])
            ConResPrintf(StdOut, IDS_LIST_USER, cred->UserName);
        if (cred->Persist == CRED_PERSIST_LOCAL_MACHINE)
            ConResPuts(StdOut, IDS_PERSIST_LOCAL);
        else if (cred->Persist == CRED_PERSIST_SESSION)
            ConResPuts(StdOut, IDS_PERSIST_SESSION);
        ConPuts(StdOut, L"\n");
        shown++;
    }

    if (creds)
        CredFree(creds);
    if (!shown)
        ConResPuts(StdOut, IDS_LIST_NONE);
    return 0;
}

static BOOL
PromptPassword(LPCWSTR user, LPCWSTR target, LPWSTR buffer, DWORD cch)
{
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode, read = 0;
    BOOL ok;

    ConResPrintf(StdOut, IDS_PROMPT_PASSWORD, user, target);
    if (GetConsoleMode(input, &mode))
    {
        SetConsoleMode(input, mode & ~ENABLE_ECHO_INPUT);
        ok = ReadConsoleW(input, buffer, cch - 1, &read, NULL);
        SetConsoleMode(input, mode);
        ConPuts(StdOut, L"\n");
        if (!ok)
            return FALSE;
        buffer[read] = L'\0';
    }
    else if (!fgetws(buffer, (int)cch, stdin))
    {
        return FALSE;
    }
    buffer[wcscspn(buffer, L"\r\n")] = L'\0';
    return TRUE;
}

static int
AddCredential(BOOL generic, LPCWSTR target, LPCWSTR user, BOOL hasPass, LPCWSTR pass)
{
    WCHAR prompted[CRED_MAX_CREDENTIAL_BLOB_SIZE / sizeof(WCHAR) + 1];
    CREDENTIALW cred = { 0 };
    size_t len = 0;
    int result = 0;

    if (hasPass && !pass[0])
    {
        if (!PromptPassword(user, target, prompted, _countof(prompted)))
        {
            PrintError(GetLastError());
            return 1;
        }
        pass = prompted;
    }
    else if (!hasPass)
    {
        pass = L"";
    }

    if (FAILED(StringCchLengthW(pass, _countof(prompted), &len)))
    {
        PrintError(ERROR_INVALID_PARAMETER);
        result = 1;
        goto cleanup;
    }

    cred.Type = generic ? CRED_TYPE_GENERIC : CRED_TYPE_DOMAIN_PASSWORD;
    cred.TargetName = (LPWSTR)target;
    cred.UserName = (LPWSTR)user;
    cred.CredentialBlobSize = (DWORD)(len * sizeof(WCHAR));
    cred.CredentialBlob = (LPBYTE)pass;
    cred.Persist = CRED_PERSIST_ENTERPRISE;

    if (CredWriteW(&cred, 0))
    {
        ConResPuts(StdOut, IDS_ADDED);
    }
    else
    {
        PrintError(GetLastError());
        result = 1;
    }

cleanup:
    SecureZeroMemory(prompted, sizeof(prompted));
    return result;
}

static BOOL
IsSmartCardCertificate(PCCERT_CONTEXT cert)
{
    CRYPT_KEY_PROV_INFO *info;
    DWORD size = 0;
    BOOL result = FALSE;

    if (!CertGetCertificateContextProperty(cert, CERT_KEY_PROV_INFO_PROP_ID, NULL, &size))
        return FALSE;
    info = HeapAlloc(GetProcessHeap(), 0, size);
    if (!info)
        return FALSE;
    if (CertGetCertificateContextProperty(cert, CERT_KEY_PROV_INFO_PROP_ID, info, &size) && info->pwszProvName)
        result = wcsstr(info->pwszProvName, L"Smart Card") != NULL;
    HeapFree(GetProcessHeap(), 0, info);
    return result;
}

/* TODO: untested without a reader; the first smart card certificate in the user's MY store is used. */
static int
AddSmartCardCredential(BOOL generic, LPCWSTR target)
{
    CERT_CREDENTIAL_INFO info = { sizeof(info) };
    DWORD size = sizeof(info.rgbHashOfCert);
    PCCERT_CONTEXT cert = NULL;
    HCERTSTORE store;
    LPWSTR marshaled = NULL;
    CREDENTIALW cred = { 0 };
    int result = 1;

    store = CertOpenSystemStoreW(0, L"MY");
    if (store)
    {
        while ((cert = CertEnumCertificatesInStore(store, cert)) && !IsSmartCardCertificate(cert))
            ;
    }
    if (!cert)
    {
        ConResPuts(StdOut, IDS_NO_SMARTCARD);
        goto cleanup;
    }

    if (!CertGetCertificateContextProperty(cert, CERT_SHA1_HASH_PROP_ID, info.rgbHashOfCert, &size) ||
        !CredMarshalCredentialW(CertCredential, &info, &marshaled))
    {
        PrintError(GetLastError());
        goto cleanup;
    }

    cred.Type = generic ? CRED_TYPE_GENERIC_CERTIFICATE : CRED_TYPE_DOMAIN_CERTIFICATE;
    cred.TargetName = (LPWSTR)target;
    cred.UserName = marshaled;
    cred.Persist = CRED_PERSIST_ENTERPRISE;
    if (CredWriteW(&cred, 0))
    {
        ConResPuts(StdOut, IDS_ADDED);
        result = 0;
    }
    else if (GetLastError() == ERROR_INVALID_PARAMETER)
    {
        ConResPuts(StdOut, IDS_ERR_CERT_UNSUPPORTED);
    }
    else
    {
        PrintError(GetLastError());
    }

cleanup:
    if (marshaled)
        CredFree(marshaled);
    if (cert)
        CertFreeCertificateContext(cert);
    if (store)
        CertCloseStore(store, 0);
    return result;
}

static int
DeleteRasCredential(void)
{
    if (!CredDeleteW(RAS_TARGET, CRED_TYPE_DOMAIN_PASSWORD, 0))
    {
        PrintError(GetLastError());
        return 1;
    }
    ConResPuts(StdOut, IDS_DELETED);
    return 0;
}

static int
DeleteCredential(LPCWSTR target)
{
    enum TARGET_KIND kind;
    LPCWSTR name = SplitTarget(target, &kind);
    DWORD error = ERROR_NOT_FOUND;
    size_t i;

    if (kind != KIND_DOMAIN)
    {
        if (CredDeleteW(name, CRED_TYPE_GENERIC, 0))
            goto deleted;
        error = GetLastError();
    }
    if (kind != KIND_GENERIC)
    {
        for (i = 0; i < _countof(kDomainTypes); i++)
        {
            if (CredDeleteW(name, kDomainTypes[i], 0))
                goto deleted;
            if (error == ERROR_NOT_FOUND)
                error = GetLastError();
        }
    }
    PrintError(error);
    return 1;

deleted:
    ConResPuts(StdOut, IDS_DELETED);
    return 0;
}

int
wmain(int argc, WCHAR *argv[])
{
    enum CMDKEY_ACTION action = ACT_NONE;
    LPCWSTR target = NULL, user = NULL, pass = NULL, value;
    BOOL smartcard = FALSE, ras = FALSE;
    int i;

    ConInitStdStreams();

    if (argc < 2)
    {
        ConResPuts(StdOut, IDS_USAGE);
        return 1;
    }

    for (i = 1; i < argc; i++)
    {
        enum CMDKEY_ACTION next = ACT_NONE;

        if (wcscmp(argv[i], L"/?") == 0 || wcscmp(argv[i], L"-?") == 0)
        {
            ConResPuts(StdOut, IDS_USAGE);
            return 0;
        }
        if ((value = SwitchValue(argv[i], L"add")))
            next = ACT_ADD;
        else if ((value = SwitchValue(argv[i], L"generic")))
            next = ACT_GENERIC;
        else if ((value = SwitchValue(argv[i], L"delete")))
            next = ACT_DELETE;
        else if ((value = SwitchValue(argv[i], L"list")))
            next = ACT_LIST;

        if (next != ACT_NONE)
        {
            if (action != ACT_NONE)
                goto syntax;
            action = next;
            target = value;
        }
        else if ((value = SwitchValue(argv[i], L"user")) && value[0] && !user)
        {
            user = value;
        }
        else if ((value = SwitchValue(argv[i], L"pass")) && !pass)
        {
            pass = value;
        }
        else if ((value = SwitchValue(argv[i], L"smartcard")) && !value[0])
        {
            smartcard = TRUE;
        }
        else if ((value = SwitchValue(argv[i], L"ras")) && !value[0] && !ras)
        {
            ras = TRUE;
        }
        else
        {
            goto syntax;
        }
    }

    switch (action)
    {
        case ACT_LIST:
            if (user || pass || smartcard || ras)
                goto syntax;
            return ListCredentials(target);

        case ACT_DELETE:
            if (user || pass || smartcard)
                goto syntax;
            if (ras)
            {
                if (target[0])
                    goto syntax;
                return DeleteRasCredential();
            }
            if (!target[0])
                goto syntax;
            return DeleteCredential(target);

        case ACT_ADD:
        case ACT_GENERIC:
            if (!target[0] || ras)
                goto syntax;
            if (smartcard)
            {
                if (user || pass)
                    goto syntax;
                return AddSmartCardCredential(action == ACT_GENERIC, target);
            }
            if (!user)
            {
                ConResPuts(StdOut, IDS_ERR_NEED_USER);
                return 1;
            }
            return AddCredential(action == ACT_GENERIC, target, user, pass != NULL, pass ? pass : L"");

        default:
            break;
    }

syntax:
    ConResPuts(StdOut, IDS_ERR_SYNTAX);
    return 1;
}
