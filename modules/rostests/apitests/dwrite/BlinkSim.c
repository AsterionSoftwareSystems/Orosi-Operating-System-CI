/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Mimics Chrome 48 Blink's DirectWrite font fallback usage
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
