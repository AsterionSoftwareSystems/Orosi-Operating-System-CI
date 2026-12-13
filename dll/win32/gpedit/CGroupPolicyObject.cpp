/*
 * CGroupPolicyObject - local Group Policy Object. Clean-room; see NODERIV-gpedit.md.
 *
 * The object edits the local GPO under %SystemRoot%\System32\GroupPolicy. Each
 * section's Registry.pol is loaded into a volatile scratch registry tree that
 * GetRegistryKey hands to the editor; Save serializes that tree back to the
 * .pol and bumps GPT.INI so a refresh re-applies it. Domain methods are
 * E_NOTIMPL (local GPO only).
 */

#include "precomp.h"
#include "CGroupPolicyObject.hpp"

#define GPO_LOCAL_NAME L"Local Group Policy"

CGroupPolicyObject::CGroupPolicyObject() : m_Open(FALSE), m_ReadOnly(FALSE), m_Options(0)
{
    m_GpoPath[0] = L'\0';
    m_ScratchBase[0] = L'\0';
}

CGroupPolicyObject::~CGroupPolicyObject()
{
    /* Drop the per-instance scratch trees; they are transient editor state. */
    if (m_ScratchBase[0])
        RegDeleteTreeW(HKEY_CURRENT_USER, m_ScratchBase);
}

HRESULT CGroupPolicyObject::SectionDir(DWORD dwSection, LPWSTR buf, int cch)
{
    switch (dwSection)
    {
        case GPO_SECTION_MACHINE: lstrcpynW(buf, L"Machine", cch); return S_OK;
        case GPO_SECTION_USER:    lstrcpynW(buf, L"User", cch);    return S_OK;
        default:                  return E_INVALIDARG;
    }
}

HRESULT CGroupPolicyObject::OpenScratch(DWORD dwSection, BOOL create, HKEY *phKey)
{
    WCHAR dir[16];
    HRESULT hr = SectionDir(dwSection, dir, 16);
    if (FAILED(hr))
        return hr;
    WCHAR path[MAX_PATH];
    if (FAILED(StringCchPrintfW(path, MAX_PATH, L"%s\\%s", m_ScratchBase, dir)))
        return E_FAIL;
    // Non-volatile under HKCU's Group Policy Objects area (as Windows does), so
    // no missing parent is turned volatile; the per-instance tree is deleted in
    // the destructor.
    LONG rc;
    if (create)
        rc = RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, REG_OPTION_NON_VOLATILE,
                             KEY_ALL_ACCESS, NULL, phKey, NULL);
    else
        rc = RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_ALL_ACCESS, phKey);
    return HRESULT_FROM_WIN32(rc);
}

/* Read a whole file into a heap buffer (caller frees). Missing file -> S_FALSE. */
static HRESULT ReadWholeFile(LPCWSTR path, BYTE **out, SIZE_T *outLen)
{
    *out = NULL;
    *outLen = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        /* No Registry.pol yet, or no GroupPolicy\<section> directory yet (a machine
         * that has never saved a local GPO): both mean an empty section. */
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            return S_FALSE;
        return HRESULT_FROM_WIN32(err);
    }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size) || size.QuadPart > 0x04000000 /* 64 MiB cap */)
    {
        CloseHandle(h);
        return E_FAIL;
    }
    SIZE_T len = (SIZE_T)size.QuadPart;
    BYTE *buf = (BYTE *)HeapAlloc(GetProcessHeap(), 0, len ? len : 1);
    if (!buf)
    {
        CloseHandle(h);
        return E_OUTOFMEMORY;
    }
    DWORD got = 0;
    BOOL ok = (len == 0) || ReadFile(h, buf, (DWORD)len, &got, NULL);
    CloseHandle(h);
    if (!ok || got != len)
    {
        HeapFree(GetProcessHeap(), 0, buf);
        return E_FAIL;
    }
    *out = buf;
    *outLen = len;
    return S_OK;
}

/* Write atomically: a sibling temp file, then MoveFileEx over the target, so a
 * crash mid-write never leaves a torn Registry.pol. */
static HRESULT WriteWholeFile(LPCWSTR path, const BYTE *buf, SIZE_T len)
{
    WCHAR tmp[MAX_PATH];
    if (FAILED(StringCchPrintfW(tmp, MAX_PATH, L"%s.tmp", path)))
        return E_FAIL;
    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());
    DWORD put = 0;
    BOOL ok = WriteFile(h, buf, (DWORD)len, &put, NULL);
    CloseHandle(h);
    if (!ok || put != len)
    {
        DeleteFileW(tmp);
        return E_FAIL;
    }
    if (!MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING))
    {
        HRESULT hr = HRESULT_FROM_WIN32(GetLastError());
        DeleteFileW(tmp);
        return hr;
    }
    return S_OK;
}

/* PolParse visitor: write one instruction into the scratch section tree. */
static HRESULT CALLBACK LoadVisit(const POL_ENTRY *e, PVOID ctx)
{
    HKEY root = (HKEY)ctx;
    HKEY sub = NULL;
    LONG rc = RegCreateKeyExW(root, e->KeyPath, 0, NULL, REG_OPTION_VOLATILE,
                              KEY_ALL_ACCESS, NULL, &sub, NULL);
    if (rc != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(rc);
    rc = RegSetValueExW(sub, e->ValueName, 0, e->Type, e->Data, e->Size);
    RegCloseKey(sub);
    return HRESULT_FROM_WIN32(rc);
}

HRESULT CGroupPolicyObject::LoadSection(DWORD dwSection)
{
    WCHAR dir[16];
    HRESULT hr = SectionDir(dwSection, dir, 16);
    if (FAILED(hr))
        return hr;
    WCHAR pol[MAX_PATH];
    if (FAILED(StringCchPrintfW(pol, MAX_PATH, L"%s\\%s\\Registry.pol", m_GpoPath, dir)))
        return E_FAIL;

    HKEY scratch = NULL;
    hr = OpenScratch(dwSection, TRUE, &scratch);
    if (FAILED(hr))
        return hr;

    BYTE *buf = NULL;
    SIZE_T len = 0;
    hr = ReadWholeFile(pol, &buf, &len);
    if (hr == S_FALSE) /* no .pol yet: an empty section */
    {
        RegCloseKey(scratch);
        return S_OK;
    }
    if (SUCCEEDED(hr))
        hr = PolParse(buf, len, LoadVisit, scratch);
    if (buf)
        HeapFree(GetProcessHeap(), 0, buf);
    RegCloseKey(scratch);
    return hr;
}

/* Recursively serialize a scratch subtree into the writer. `rel` is the key path
 * relative to the section root (empty at the root). */
static HRESULT SaveWalk(HKEY key, LPCWSTR rel, POL_WRITER *w)
{
    /* Values at this key. */
    for (DWORD i = 0;; ++i)
    {
        WCHAR name[260];
        DWORD nameLen = 260, type = 0, dataLen = 0;
        LONG rc = RegEnumValueW(key, i, name, &nameLen, NULL, &type, NULL, &dataLen);
        if (rc == ERROR_NO_MORE_ITEMS)
            break;
        if (rc != ERROR_SUCCESS && rc != ERROR_MORE_DATA)
            return HRESULT_FROM_WIN32(rc);
        BYTE *data = (BYTE *)HeapAlloc(GetProcessHeap(), 0, dataLen ? dataLen : 1);
        if (!data)
            return E_OUTOFMEMORY;
        nameLen = 260;
        DWORD got = dataLen;
        rc = RegEnumValueW(key, i, name, &nameLen, NULL, &type, data, &got);
        if (rc == ERROR_SUCCESS)
        {
            HRESULT hr = PolWriterAdd(w, rel, name, type, got, got ? data : NULL);
            if (FAILED(hr))
            {
                HeapFree(GetProcessHeap(), 0, data);
                return hr;
            }
        }
        HeapFree(GetProcessHeap(), 0, data);
    }
    /* Subkeys. */
    for (DWORD i = 0;; ++i)
    {
        WCHAR sub[256];
        DWORD subLen = 256;
        LONG rc = RegEnumKeyExW(key, i, sub, &subLen, NULL, NULL, NULL, NULL);
        if (rc == ERROR_NO_MORE_ITEMS)
            break;
        if (rc != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(rc);
        WCHAR childRel[MAX_PATH];
        if (rel[0])
        {
            if (FAILED(StringCchPrintfW(childRel, MAX_PATH, L"%s\\%s", rel, sub)))
                return E_FAIL;
        }
        else
        {
            lstrcpynW(childRel, sub, MAX_PATH);
        }
        HKEY child = NULL;
        rc = RegOpenKeyExW(key, sub, 0, KEY_READ, &child);
        if (rc != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(rc);
        HRESULT hr = SaveWalk(child, childRel, w);
        RegCloseKey(child);
        if (FAILED(hr))
            return hr;
    }
    return S_OK;
}

HRESULT CGroupPolicyObject::SaveSection(DWORD dwSection)
{
    WCHAR dir[16];
    HRESULT hr = SectionDir(dwSection, dir, 16);
    if (FAILED(hr))
        return hr;

    HKEY scratch = NULL;
    hr = OpenScratch(dwSection, TRUE, &scratch);
    if (FAILED(hr))
        return hr;

    POL_WRITER w;
    hr = PolWriterInit(&w);
    if (SUCCEEDED(hr))
        hr = SaveWalk(scratch, L"", &w);
    RegCloseKey(scratch);
    if (FAILED(hr))
    {
        PolWriterFree(&w);
        return hr;
    }

    WCHAR secDir[MAX_PATH], pol[MAX_PATH];
    if (FAILED(StringCchPrintfW(secDir, MAX_PATH, L"%s\\%s", m_GpoPath, dir)) ||
        FAILED(StringCchPrintfW(pol, MAX_PATH, L"%s\\Registry.pol", secDir)))
    {
        PolWriterFree(&w);
        return E_FAIL;
    }
    CreateDirectoryW(m_GpoPath, NULL);
    CreateDirectoryW(secDir, NULL);
    hr = WriteWholeFile(pol, w.Buffer, w.Length);
    PolWriterFree(&w);
    if (FAILED(hr))
        return hr;

    /* Bump GPT.INI so the client-side extension re-applies at refresh. */
    WCHAR gpt[MAX_PATH];
    if (SUCCEEDED(StringCchPrintfW(gpt, MAX_PATH, L"%s\\GPT.INI", m_GpoPath)))
    {
        UINT ver = GetPrivateProfileIntW(L"General", L"Version", 0, gpt);
        // GPT.INI Version packs the user version in the high 16 bits and the
        // machine version in the low 16; bump only this section's half.
        UINT bumped;
        if (dwSection == GPO_SECTION_MACHINE)
            bumped = (ver & 0xFFFF0000u) | (((ver & 0xFFFFu) + 1) & 0xFFFFu);
        else
            bumped = (ver & 0x0000FFFFu) | (((((ver >> 16) + 1) & 0xFFFFu)) << 16);
        WCHAR vbuf[16];
        StringCchPrintfW(vbuf, 16, L"%u", bumped);
        WritePrivateProfileStringW(L"General", L"Version", vbuf, gpt);
    }
    return S_OK;
}

STDMETHODIMP CGroupPolicyObject::OpenLocalMachineGPO(DWORD dwFlags)
{
    WCHAR win[MAX_PATH];
    if (!GetWindowsDirectoryW(win, MAX_PATH))
        return HRESULT_FROM_WIN32(GetLastError());
    if (FAILED(StringCchPrintfW(m_GpoPath, MAX_PATH, L"%s\\System32\\GroupPolicy", win)))
        return E_FAIL;

    GUID g;
    if (FAILED(CoCreateGuid(&g)))
        return E_FAIL;
    WCHAR gs[64];
    StringFromGUID2(g, gs, 64);
    if (FAILED(StringCchPrintfW(
            m_ScratchBase, MAX_PATH,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Group Policy Objects\\%s", gs)))
        return E_FAIL;

    m_Open = TRUE;
    m_ReadOnly = (dwFlags & GPO_OPEN_READ_ONLY) ? TRUE : FALSE;
    if (dwFlags & GPO_OPEN_LOAD_REGISTRY)
    {
        HRESULT hr = LoadSection(GPO_SECTION_MACHINE);
        if (SUCCEEDED(hr))
            hr = LoadSection(GPO_SECTION_USER);
        if (FAILED(hr))
            return hr;
    }
    return S_OK;
}

STDMETHODIMP CGroupPolicyObject::New(LPOLESTR, LPOLESTR, DWORD dwFlags)
{
    /* A fresh local GPO is the same store; create the directory, then open. */
    HRESULT hr = OpenLocalMachineGPO(dwFlags);
    if (SUCCEEDED(hr))
        CreateDirectoryW(m_GpoPath, NULL);
    return hr;
}

STDMETHODIMP CGroupPolicyObject::GetRegistryKey(DWORD dwSection, HKEY *hKey)
{
    if (!hKey)
        return E_INVALIDARG;
    *hKey = NULL;
    if (!m_Open)
        return E_FAIL;
    /* ROOT is not a registry section; only MACHINE and USER carry one. */
    if (dwSection == GPO_SECTION_ROOT)
        return E_INVALIDARG;
    return OpenScratch(dwSection, TRUE, hKey);
}

STDMETHODIMP CGroupPolicyObject::Save(BOOL bMachine, BOOL, GUID *, GUID *)
{
    if (!m_Open)
        return E_FAIL;
    if (m_ReadOnly)
        return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    return SaveSection(bMachine ? GPO_SECTION_MACHINE : GPO_SECTION_USER);
}

STDMETHODIMP CGroupPolicyObject::GetName(LPOLESTR pszName, int cchMaxLength)
{
    if (!pszName)
        return E_INVALIDARG;
    lstrcpynW(pszName, L"LocalGPO", cchMaxLength);
    return S_OK;
}

STDMETHODIMP CGroupPolicyObject::GetDisplayName(LPOLESTR pszName, int cchMaxLength)
{
    if (!pszName)
        return E_INVALIDARG;
    lstrcpynW(pszName, GPO_LOCAL_NAME, cchMaxLength);
    return S_OK;
}

STDMETHODIMP CGroupPolicyObject::GetPath(LPOLESTR pszPath, int cchMaxLength)
{
    if (!pszPath || !m_Open)
        return E_FAIL;
    lstrcpynW(pszPath, m_GpoPath, cchMaxLength);
    return S_OK;
}

STDMETHODIMP CGroupPolicyObject::GetFileSysPath(DWORD dwSection, LPOLESTR pszPath, int cchMaxPath)
{
    if (!pszPath || !m_Open)
        return E_FAIL;
    if (dwSection == GPO_SECTION_ROOT)
    {
        lstrcpynW(pszPath, m_GpoPath, cchMaxPath);
        return S_OK;
    }
    WCHAR dir[16];
    HRESULT hr = SectionDir(dwSection, dir, 16);
    if (FAILED(hr))
        return hr;
    WCHAR full[MAX_PATH];
    if (FAILED(StringCchPrintfW(full, MAX_PATH, L"%s\\%s", m_GpoPath, dir)))
        return E_FAIL;
    lstrcpynW(pszPath, full, cchMaxPath);
    return S_OK;
}

STDMETHODIMP CGroupPolicyObject::GetType(GROUP_POLICY_OBJECT_TYPE *gpoType)
{
    if (!gpoType)
        return E_INVALIDARG;
    *gpoType = GPOTypeLocal;
    return S_OK;
}

STDMETHODIMP CGroupPolicyObject::GetOptions(DWORD *dwOptions)
{
    if (!dwOptions)
        return E_INVALIDARG;
    *dwOptions = m_Options;
    return S_OK;
}

STDMETHODIMP CGroupPolicyObject::SetOptions(DWORD dwOptions, DWORD dwMask)
{
    m_Options = (m_Options & ~dwMask) | (dwOptions & dwMask);
    return S_OK;
}

STDMETHODIMP CGroupPolicyObject::GetMachineName(LPOLESTR pszName, int cchMaxLength)
{
    if (!pszName)
        return E_INVALIDARG;
    lstrcpynW(pszName, L"", cchMaxLength); /* local machine */
    return S_OK;
}

/* Domain / Active Directory and remote operations are out of scope. */
STDMETHODIMP CGroupPolicyObject::OpenDSGPO(LPOLESTR, DWORD) { return E_NOTIMPL; }
STDMETHODIMP CGroupPolicyObject::OpenRemoteMachineGPO(LPOLESTR, DWORD) { return E_NOTIMPL; }
STDMETHODIMP CGroupPolicyObject::GetDSPath(DWORD, LPOLESTR, int) { return E_NOTIMPL; }
STDMETHODIMP CGroupPolicyObject::Delete() { return E_NOTIMPL; }
STDMETHODIMP CGroupPolicyObject::SetDisplayName(LPOLESTR) { return E_NOTIMPL; }
STDMETHODIMP CGroupPolicyObject::GetPropertySheetPages(HPROPSHEETPAGE **, UINT *) { return E_NOTIMPL; }
