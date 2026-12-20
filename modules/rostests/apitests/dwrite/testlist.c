#define STANDALONE
#include <apitest.h>

extern void func_BlinkSim(void);
extern void func_BidiLevels(void);
extern void func_ColorGlyphRender(void);
extern void func_EmojiFallback(void);
extern void func_FontFallbackLocale(void);
extern void func_FontFallbackSource(void);
extern void func_GlyphImageData(void);
extern void func_GlyphJustification(void);
extern void func_GlyphRunSizes(void);
extern void func_HasVariations(void);
extern void func_RenderingModeTransform(void);
extern void func_SystemFontFallback(void);
extern void func_TrailingWhitespace(void);

const struct test winetest_testlist[] =
{
    { "BlinkSim", func_BlinkSim },
    { "BidiLevels", func_BidiLevels },
    { "ColorGlyphRender", func_ColorGlyphRender },
    { "EmojiFallback", func_EmojiFallback },
    { "FontFallbackLocale", func_FontFallbackLocale },
    { "FontFallbackSource", func_FontFallbackSource },
    { "GlyphImageData", func_GlyphImageData },
    { "GlyphJustification", func_GlyphJustification },
    { "GlyphRunSizes", func_GlyphRunSizes },
    { "HasVariations", func_HasVariations },
    { "RenderingModeTransform", func_RenderingModeTransform },
    { "SystemFontFallback", func_SystemFontFallback },
    { "TrailingWhitespace", func_TrailingWhitespace },

    { 0, 0 }
};
