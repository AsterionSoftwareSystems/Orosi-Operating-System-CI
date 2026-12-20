/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Mimics Chrome 48 Blink's DirectWrite usage; guards the alias enumeration
 */

#define COBJMACROS
#include <apitest.h>
#include <initguid.h>
#include <dwrite_2.h>

typedef struct _TEXT_SOURCE
{
    IDWriteTextAnalysisSource IDWriteTextAnalysisSource_iface;
    const WCHAR *pszText;
    UINT32 cchText;
    const WCHAR *pszLocale;
} TEXT_SOURCE;

static inline TEXT_SOURCE *impl_from_source(IDWriteTextAnalysisSource *iface)
{
    return CONTAINING_RECORD(iface, TEXT_SOURCE, IDWriteTextAnalysisSource_iface);
}

static HRESULT WINAPI Source_QueryInterface(IDWriteTextAnalysisSource *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IDWriteTextAnalysisSource) || IsEqualIID(riid, &IID_IUnknown))
    {
        *ppv = iface;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Source_AddRef(IDWriteTextAnalysisSource *iface) { return 2; }
static ULONG WINAPI Source_Release(IDWriteTextAnalysisSource *iface) { return 1; }

static HRESULT WINAPI Source_GetTextAtPosition(IDWriteTextAnalysisSource *iface, UINT32 position,
                                               const WCHAR **text, UINT32 *length)
{
    TEXT_SOURCE *This = impl_from_source(iface);
    if (position >= This->cchText)
    {
        *text = NULL;
        *length = 0;
    }
    else
    {
        *text = This->pszText + position;
        *length = This->cchText - position;
    }
    return S_OK;
}

static HRESULT WINAPI Source_GetTextBeforePosition(IDWriteTextAnalysisSource *iface, UINT32 position,
                                                   const WCHAR **text, UINT32 *length)
{
    TEXT_SOURCE *This = impl_from_source(iface);
    if (!position || position > This->cchText)
    {
        *text = NULL;
        *length = 0;
    }
    else
    {
        *text = This->pszText;
        *length = position;
    }
    return S_OK;
}

static DWRITE_READING_DIRECTION WINAPI Source_GetParagraphReadingDirection(IDWriteTextAnalysisSource *iface)
{
    return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
}

static HRESULT WINAPI Source_GetLocaleName(IDWriteTextAnalysisSource *iface, UINT32 position, UINT32 *length,
                                           const WCHAR **locale)
{
    TEXT_SOURCE *This = impl_from_source(iface);
    *locale = This->pszLocale;
    *length = (position < This->cchText) ? This->cchText - position : 0;
    return S_OK;
}

static HRESULT WINAPI Source_GetNumberSubstitution(IDWriteTextAnalysisSource *iface, UINT32 position,
                                                   UINT32 *length, IDWriteNumberSubstitution **substitution)
{
    *substitution = NULL;
    *length = (position < impl_from_source(iface)->cchText) ? impl_from_source(iface)->cchText - position : 0;
    return S_OK;
}

static IDWriteTextAnalysisSourceVtbl SourceVtbl =
{
    Source_QueryInterface,
    Source_AddRef,
    Source_Release,
    Source_GetTextAtPosition,
    Source_GetTextBeforePosition,
    Source_GetParagraphReadingDirection,
    Source_GetLocaleName,
    Source_GetNumberSubstitution,
};

static void MapOnce(IDWriteFontFallback *fallback, IDWriteFontCollection *collection,
                    const WCHAR *basefamily, const WCHAR *text, const WCHAR *locale, const WCHAR *tag)
{
    TEXT_SOURCE source = { { &SourceVtbl }, text, (UINT32)wcslen(text), locale };
    IDWriteFont *font = NULL;
    IDWriteFontFamily *family = NULL;
    IDWriteLocalizedStrings *names = NULL;
    WCHAR name[LF_FACESIZE] = L"";
    UINT32 mapped = 0;
    FLOAT scale = 0.0f;
    HRESULT hr;

    hr = IDWriteFontFallback_MapCharacters(fallback, &source.IDWriteTextAnalysisSource_iface, 0, source.cchText,
                                           collection, basefamily, DWRITE_FONT_WEIGHT_NORMAL,
                                           DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                           &mapped, &font, &scale);
    ok(hr == S_OK, "%ls: MapCharacters hr 0x%lx\n", tag, hr);
    if (font)
    {
        if (SUCCEEDED(IDWriteFont_GetFontFamily(font, &family)) &&
            SUCCEEDED(IDWriteFontFamily_GetFamilyNames(family, &names)))
        {
            IDWriteLocalizedStrings_GetString(names, 0, name, _countof(name));
        }
        trace("%ls: mapped %u of %u to [%ls]\n", tag, mapped, source.cchText, name);
    }
    else
    {
        trace("%ls: NO FONT (mapped %u)\n", tag, mapped);
    }
    if (names) IDWriteLocalizedStrings_Release(names);
    if (family) IDWriteFontFamily_Release(family);
    if (font) IDWriteFont_Release(font);
}

static void TestEnumerationAliases(IDWriteFontCollection *collection)
{
    UINT32 family_count = IDWriteFontCollection_GetFontFamilyCount(collection);
    BOOL has_yahei = FALSE, has_simsun = FALSE, has_msgothic = FALSE, has_malgun = FALSE;
    BOOL has_noto_sc = FALSE, has_shell_dlg = FALSE, has_shell_dlg2 = FALSE, has_helv = FALSE;
    BOOL has_tmsrmn = FALSE, has_system = FALSE, has_segoe_emoji = FALSE;
    UINT32 fi = 0;
    BOOL fexists = FALSE;
    HRESULT hr;
    unsigned int e;

    for (e = 0; e < family_count; ++e)
    {
        IDWriteFontFamily *fam = NULL;
        IDWriteLocalizedStrings *names = NULL;
        WCHAR fname[LF_FACESIZE] = L"";
        if (FAILED(IDWriteFontCollection_GetFontFamily(collection, e, &fam)))
            continue;
        if (SUCCEEDED(IDWriteFontFamily_GetFamilyNames(fam, &names)))
            IDWriteLocalizedStrings_GetString(names, 0, fname, _countof(fname));
        if (names) IDWriteLocalizedStrings_Release(names);
        IDWriteFontFamily_Release(fam);
        if (!wcscmp(fname, L"Microsoft YaHei")) has_yahei = TRUE;
        else if (!wcscmp(fname, L"SimSun")) has_simsun = TRUE;
        else if (!wcscmp(fname, L"MS Gothic")) has_msgothic = TRUE;
        else if (!wcscmp(fname, L"Malgun Gothic")) has_malgun = TRUE;
        else if (!wcscmp(fname, L"Noto Sans SC")) has_noto_sc = TRUE;
        else if (!wcscmp(fname, L"MS Shell Dlg")) has_shell_dlg = TRUE;
        else if (!wcscmp(fname, L"MS Shell Dlg 2")) has_shell_dlg2 = TRUE;
        else if (!wcscmp(fname, L"Helv")) has_helv = TRUE;
        else if (!wcscmp(fname, L"Tms Rmn")) has_tmsrmn = TRUE;
        else if (!wcscmp(fname, L"System")) has_system = TRUE;
        else if (!wcscmp(fname, L"Segoe UI Emoji")) has_segoe_emoji = TRUE;
    }

    ok(has_yahei, "enumerated families miss alias Microsoft YaHei (count %u)\n", family_count);
    ok(has_simsun, "enumerated families miss alias SimSun\n");
    ok(has_msgothic, "enumerated families miss alias MS Gothic\n");
    ok(has_malgun, "enumerated families miss alias Malgun Gothic\n");
    ok(has_noto_sc, "real family Noto Sans SC missing from enumeration\n");
    ok(!has_shell_dlg, "GDI-only MS Shell Dlg enumerated as a DW family\n");
    ok(!has_shell_dlg2, "GDI-only MS Shell Dlg 2 enumerated as a DW family\n");
    ok(!has_helv, "GDI-only Helv enumerated as a DW family\n");
    ok(!has_tmsrmn, "GDI-only Tms Rmn enumerated as a DW family\n");
    ok(!has_system, "GDI-only System enumerated as a DW family\n");
    ok(!has_segoe_emoji, "lookup-only Segoe UI Emoji enumerated as a DW family\n");

    /* Lookup path unchanged: substitutes resolve, and the emoji special case still
       lands on the Twemoji Mozilla family. */
    hr = IDWriteFontCollection_FindFamilyName(collection, L"Segoe UI Emoji", &fi, &fexists);
    ok(hr == S_OK && fexists, "FindFamilyName(Segoe UI Emoji) hr 0x%lx exists %d\n", hr, fexists);
    if (fexists)
    {
        IDWriteFontFamily *fam = NULL;
        IDWriteLocalizedStrings *names = NULL;
        WCHAR fname[LF_FACESIZE] = L"";
        if (SUCCEEDED(IDWriteFontCollection_GetFontFamily(collection, fi, &fam)) &&
            SUCCEEDED(IDWriteFontFamily_GetFamilyNames(fam, &names)))
        {
            IDWriteLocalizedStrings_GetString(names, 0, fname, _countof(fname));
        }
        ok(!wcscmp(fname, L"Twemoji Mozilla"), "Segoe UI Emoji resolved to %ls, expected Twemoji Mozilla\n", fname);
        if (names) IDWriteLocalizedStrings_Release(names);
        if (fam) IDWriteFontFamily_Release(fam);
    }
}

START_TEST(BlinkSim)
{
    static const WCHAR szMixed[] = L"A\x4E2D\x6587 \xD83D\xDE00 Z";
    IDWriteFactory *factory1 = NULL;
    IDWriteFactory2 *factory2 = NULL;
    IDWriteFontFallback *fallback = NULL;
    IDWriteFontCollection *collection = NULL;
    HRESULT hr;

    /* 1. Chrome obtains IDWriteFactory first, then QI's IDWriteFactory2 */
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory, (IUnknown **)&factory1);
    ok(hr == S_OK, "DWriteCreateFactory(IID_IDWriteFactory) hr 0x%lx\n", hr);
    hr = IDWriteFactory_QueryInterface(factory1, &IID_IDWriteFactory2, (void **)&factory2);
    ok(hr == S_OK, "QI(IDWriteFactory2) hr 0x%lx\n", hr);
    trace("QI IDWriteFactory2: hr 0x%lx\n", hr);

    if (factory2)
    {
        hr = IDWriteFactory2_GetSystemFontCollection(factory2, &collection, FALSE);
        ok(hr == S_OK, "GetSystemFontCollection hr 0x%lx\n", hr);

        if (collection)
            TestEnumerationAliases(collection);

        hr = IDWriteFactory2_GetSystemFontFallback(factory2, &fallback);
        ok(hr == S_OK, "GetSystemFontFallback hr 0x%lx\n", hr);

        if (fallback)
        {
            /* 2. Blink style: NULL collection/family */
            MapOnce(fallback, NULL, NULL, szMixed, L"en-us", L"blink-null-null");
            /* 3. Blink passes the current family as base */
            MapOnce(fallback, NULL, L"Arial", szMixed, L"en-us", L"blink-null-Arial");
            /* 4. Blink passes its cached system collection too */
            MapOnce(fallback, collection, L"Arial", szMixed, L"en-us", L"blink-coll-Arial");
            /* 5. empty locale like some Blink runs */
            MapOnce(fallback, NULL, L"Arial", szMixed, L"", L"blink-empty-locale");
            IDWriteFontFallback_Release(fallback);
        }
    }
    if (collection) IDWriteFontCollection_Release(collection);
    if (factory2) IDWriteFactory2_Release(factory2);
    if (factory1) IDWriteFactory_Release(factory1);
}
