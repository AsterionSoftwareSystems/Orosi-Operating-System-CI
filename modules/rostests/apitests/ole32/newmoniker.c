/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the "new:" moniker
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define COBJMACROS
#include <apitest.h>
#include <ole2.h>
#include <comcat.h>

static const CLSID CLSID_NewMonikerTest =
    { 0xecabafc6, 0x7f19, 0x11d2, { 0x97, 0x8e, 0x00, 0x00, 0xf8, 0x75, 0x7e, 0x2a } };

/* The component categories manager: an in-process class every image registers */
#define CATMGR_BRACES L"new:{0002E005-0000-0000-C000-000000000046}"
#define CATMGR_BARE   L"new:0002E005-0000-0000-C000-000000000046"

static IMoniker *parse(const WCHAR *name, ULONG *eaten, HRESULT *hr)
{
    IBindCtx *bc;
    IMoniker *mk = NULL;

    *eaten = 0;
    *hr = CreateBindCtx(0, &bc);
    ok(*hr == S_OK, "CreateBindCtx: 0x%08lx\n", *hr);
    if (FAILED(*hr))
        return NULL;
    *hr = MkParseDisplayName(bc, name, eaten, &mk);
    IBindCtx_Release(bc);
    return mk;
}

static void test_progid(void)
{
    CLSID clsid;
    HRESULT hr;

    hr = CLSIDFromProgID(L"new", &clsid);
    ok(hr == S_OK, "CLSIDFromProgID(new): 0x%08lx\n", hr);
    ok(IsEqualCLSID(&clsid, &CLSID_NewMonikerTest), "new resolves to %s\n", wine_dbgstr_guid(&clsid));
}

static void test_parse(void)
{
    IMoniker *mk;
    IBindCtx *bc;
    CLSID clsid;
    WCHAR *name;
    ULONG eaten;
    HRESULT hr;

    mk = parse(CATMGR_BRACES, &eaten, &hr);
    ok(hr == S_OK, "parse with braces: 0x%08lx\n", hr);
    ok(eaten == 42, "eaten %lu, expected 42 (the whole name)\n", eaten);
    if (!mk)
        return;
    hr = IMoniker_GetClassID(mk, &clsid);
    ok(hr == S_OK && IsEqualCLSID(&clsid, &CLSID_NewMonikerTest), "class %s (0x%08lx)\n",
       wine_dbgstr_guid(&clsid), hr);
    CreateBindCtx(0, &bc);
    hr = IMoniker_GetDisplayName(mk, bc, NULL, &name);
    ok(hr == S_OK, "GetDisplayName: 0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        ok(!wcscmp(name, CATMGR_BRACES), "display name %s\n", wine_dbgstr_w(name));
        CoTaskMemFree(name);
    }
    IBindCtx_Release(bc);
    IMoniker_Release(mk);

    mk = parse(CATMGR_BARE, &eaten, &hr);
    ok(hr == S_OK, "parse without braces: 0x%08lx\n", hr);
    ok(eaten == 40, "eaten %lu, expected 40\n", eaten);
    if (mk)
        IMoniker_Release(mk);
}

/* Windows 11 26100: empty or never closed is a syntax error, a bad CLSID is CO_E_CLASSSTRING */
static void test_parse_errors(void)
{
    static const struct { const WCHAR *name; HRESULT hr; } rows[] =
    {
        { L"new:", MK_E_SYNTAX },
        { L"new:{0002E005-0000-0000-C000-000000000046", MK_E_SYNTAX },
        { L"new:garbage", CO_E_CLASSSTRING },
        { L"new:{abc}", CO_E_CLASSSTRING },
        { L"new:{zzzzzzzz-0000-0000-C000-000000000046}", CO_E_CLASSSTRING },
    };
    IMoniker *mk;
    ULONG eaten;
    HRESULT hr;
    int i;

    for (i = 0; i < ARRAYSIZE(rows); i++)
    {
        mk = parse(rows[i].name, &eaten, &hr);
        ok(hr == rows[i].hr && !mk && !eaten, "%s: 0x%08lx, eaten %lu\n", wine_dbgstr_w(rows[i].name), hr, eaten);
        if (mk)
            IMoniker_Release(mk);
    }
}

static void test_bind_to_storage(void)
{
    IMoniker *mk;
    IBindCtx *bc;
    void *stg = (void *)(ULONG_PTR)0xdeadbeef;
    ULONG eaten;
    HRESULT hr;

    mk = parse(CATMGR_BRACES, &eaten, &hr);
    if (!mk)
        return;
    CreateBindCtx(0, &bc);
    hr = IMoniker_BindToStorage(mk, bc, NULL, &IID_IStorage, &stg);
    ok(hr == MK_E_NOSTORAGE && !stg, "BindToStorage: 0x%08lx, %p\n", hr, stg);
    IBindCtx_Release(bc);
    IMoniker_Release(mk);
}

/* Binding gives an instance, where the class moniker gives the class object */
static void test_bind(void)
{
    ICatInformation *info = NULL;
    IClassFactory *factory = NULL;
    IMoniker *mk;
    IBindCtx *bc;
    ULONG eaten;
    HRESULT hr;

    hr = CoGetObject(CATMGR_BRACES, NULL, &IID_ICatInformation, (void **)&info);
    ok(hr == S_OK, "CoGetObject: 0x%08lx\n", hr);
    if (info)
        ICatInformation_Release(info);

    mk = parse(CATMGR_BRACES, &eaten, &hr);
    if (!mk)
        return;
    CreateBindCtx(0, &bc);
    /* the error comes from the class's own factory (the category manager says CLASS_E_CLASSNOTAVAILABLE) */
    hr = IMoniker_BindToObject(mk, bc, NULL, &IID_IClassFactory, (void **)&factory);
    ok(FAILED(hr) && !factory, "an instance is not a class factory: 0x%08lx, %p\n", hr, factory);
    if (factory)
        IClassFactory_Release(factory);
    IBindCtx_Release(bc);
    IMoniker_Release(mk);
}

static void test_persist(void)
{
    IPersistStream *loaded = NULL;
    IMoniker *mk, *mk2;
    IStream *stream;
    LARGE_INTEGER zero = { { 0 } };
    ULONG eaten;
    HRESULT hr;

    mk = parse(CATMGR_BRACES, &eaten, &hr);
    if (!mk)
        return;
    hr = CreateStreamOnHGlobal(NULL, TRUE, &stream);
    ok(hr == S_OK, "CreateStreamOnHGlobal: 0x%08lx\n", hr);
    hr = OleSaveToStream((IPersistStream *)mk, stream);
    ok(hr == S_OK, "OleSaveToStream: 0x%08lx\n", hr);
    IStream_Seek(stream, zero, STREAM_SEEK_SET, NULL);
    hr = OleLoadFromStream(stream, &IID_IPersistStream, (void **)&loaded);
    ok(hr == S_OK, "OleLoadFromStream: 0x%08lx\n", hr);
    if (loaded)
    {
        mk2 = (IMoniker *)loaded;
        ok(IMoniker_IsEqual(mk, mk2) == S_OK, "the reloaded moniker differs\n");
        IPersistStream_Release(loaded);
    }
    IStream_Release(stream);
    IMoniker_Release(mk);
}

#define ELEV_ADMIN   L"Elevation:Administrator!new:{0002E005-0000-0000-C000-000000000046}"
#define ELEV_HIGHEST L"Elevation:Highest!new:{0002E005-0000-0000-C000-000000000046}"

static BOOL caller_limited(void)
{
    TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
    HANDLE token;
    DWORD size;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &size);
        CloseHandle(token);
    }
    return type == TokenElevationTypeLimited;
}

static BOOL uac_off(void)
{
    DWORD value = 1, size = sizeof(value);

    return RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                        L"EnableLUA", RRF_RT_REG_DWORD, NULL, &value, &size) == ERROR_SUCCESS && !value;
}

static void test_elevation(void)
{
    static const WCHAR *bad[] =
    {
        L"Elevation:Administrator",
        L"Elevation:Admin!new:{0002E005-0000-0000-C000-000000000046}",
        L"Elevation:Administrator!clsid:0002E005-0000-0000-C000-000000000046",
        L"Elevation:Administrator!new:{0002E005-0000-0000-C000-000000000046}!new:{0002E005-0000-0000-C000-000000000046}",
    };
    ICatInformation *info = NULL;
    IMoniker *mk;
    IBindCtx *bc;
    WCHAR *name;
    ULONG eaten;
    HRESULT hr;
    int i;

    mk = parse(ELEV_ADMIN, &eaten, &hr);
    ok(hr == S_OK, "parse Administrator: 0x%08lx\n", hr);
    ok(eaten == 66, "eaten %lu, expected 66 (the whole name)\n", eaten);
    if (mk)
    {
        CreateBindCtx(0, &bc);
        hr = IMoniker_GetDisplayName(mk, bc, NULL, &name);
        ok(hr == S_OK, "GetDisplayName: 0x%08lx\n", hr);
        if (SUCCEEDED(hr))
        {
            ok(!wcscmp(name, ELEV_ADMIN), "display name %s\n", wine_dbgstr_w(name));
            CoTaskMemFree(name);
        }
        IBindCtx_Release(bc);
        IMoniker_Release(mk);
    }
    mk = parse(ELEV_HIGHEST, &eaten, &hr);
    ok(hr == S_OK, "parse Highest: 0x%08lx\n", hr);
    ok(eaten == 60, "eaten %lu, expected 60\n", eaten);
    if (mk)
        IMoniker_Release(mk);
    mk = parse(L"elevation:highest!NEW:{0002E005-0000-0000-C000-000000000046}", &eaten, &hr);
    ok(hr == S_OK, "parse in mixed case: 0x%08lx\n", hr);
    ok(eaten == 60, "eaten %lu, expected 60\n", eaten);
    if (mk)
        IMoniker_Release(mk);

    for (i = 0; i < ARRAYSIZE(bad); i++)
    {
        mk = parse(bad[i], &eaten, &hr);
        ok(FAILED(hr) && !mk, "%s: 0x%08lx, moniker %p\n", wine_dbgstr_w(bad[i]), hr, mk);
        if (mk)
            IMoniker_Release(mk);
    }

    /* UAC off, or an elevated caller: plain activation of a local server, and this in-proc class
     * is not one. A limited caller goes to AppInfo, which refuses a class without an Elevation
     * key before any prompt, as Windows 11 does (0x80080017). */
    hr = CoGetObject(ELEV_ADMIN, NULL, &IID_ICatInformation, (void **)&info);
    if (uac_off() || !caller_limited())
        ok(hr == REGDB_E_CLASSNOTREG, "activation as the caller, in-proc class: 0x%08lx\n", hr);
    else
        ok(hr == (HRESULT)0x80080017, "limited caller, class not elevatable: 0x%08lx\n", hr);
    if (info)
        ICatInformation_Release(info);
}

START_TEST(newmoniker)
{
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    test_progid();
    test_parse();
    test_parse_errors();
    test_bind_to_storage();
    test_bind();
    test_persist();
    test_elevation();
    CoUninitialize();
}
