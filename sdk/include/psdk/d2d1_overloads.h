/*
 * PROJECT:     Orosi PSDK
 * LICENSE:     Public domain (overload set as published in the mingw-w64 d2d1.h)
 * PURPOSE:     C++ convenience overloads of the Direct2D interfaces, as the Windows SDK
 *              declares them. widl expands <interface>_CPP_HELPERS inside the C++
 *              declaration of each interface, so the generated d2d1*.h headers pick
 *              these up without hand-written interface declarations.
 */

#ifndef _D2D1_OVERLOADS_H_
#define _D2D1_OVERLOADS_H_

#if defined(__cplusplus) && !defined(CINTERFACE) && !defined(D2D_USE_C_DEFINITIONS)

#define ID2D1RenderTarget_CPP_HELPERS \
    HRESULT CreateBitmap(D2D1_SIZE_U size, const void *srcData, UINT32 pitch, const D2D1_BITMAP_PROPERTIES &bitmapProperties, ID2D1Bitmap **bitmap) \
        { return CreateBitmap(size, srcData, pitch, &bitmapProperties, bitmap); } \
    HRESULT CreateBitmap(D2D1_SIZE_U size, const D2D1_BITMAP_PROPERTIES &bitmapProperties, ID2D1Bitmap **bitmap) \
        { return CreateBitmap(size, NULL, 0, &bitmapProperties, bitmap); } \
    HRESULT CreateBitmapFromWicBitmap(IWICBitmapSource *wicBitmapSource, const D2D1_BITMAP_PROPERTIES &bitmapProperties, ID2D1Bitmap **bitmap) \
        { return CreateBitmapFromWicBitmap(wicBitmapSource, &bitmapProperties, bitmap); } \
    HRESULT CreateBitmapFromWicBitmap(IWICBitmapSource *wicBitmapSource, ID2D1Bitmap **bitmap) \
        { return CreateBitmapFromWicBitmap(wicBitmapSource, NULL, bitmap); } \
    HRESULT CreateBitmapBrush(ID2D1Bitmap *bitmap, ID2D1BitmapBrush **bitmapBrush) \
        { return CreateBitmapBrush(bitmap, NULL, NULL, bitmapBrush); } \
    HRESULT CreateBitmapBrush(ID2D1Bitmap *bitmap, const D2D1_BITMAP_BRUSH_PROPERTIES &bitmapBrushProperties, ID2D1BitmapBrush **bitmapBrush) \
        { return CreateBitmapBrush(bitmap, &bitmapBrushProperties, NULL, bitmapBrush); } \
    HRESULT CreateBitmapBrush(ID2D1Bitmap *bitmap, const D2D1_BITMAP_BRUSH_PROPERTIES &bitmapBrushProperties, const D2D1_BRUSH_PROPERTIES &brushProperties, ID2D1BitmapBrush **bitmapBrush) \
        { return CreateBitmapBrush(bitmap, &bitmapBrushProperties, &brushProperties, bitmapBrush); } \
    HRESULT CreateSolidColorBrush(const D2D1_COLOR_F &color, ID2D1SolidColorBrush **solidColorBrush) \
        { return CreateSolidColorBrush(&color, NULL, solidColorBrush); } \
    HRESULT CreateSolidColorBrush(const D2D1_COLOR_F &color, const D2D1_BRUSH_PROPERTIES &brushProperties, ID2D1SolidColorBrush **solidColorBrush) \
        { return CreateSolidColorBrush(&color, &brushProperties, solidColorBrush); } \
    HRESULT CreateGradientStopCollection(const D2D1_GRADIENT_STOP *gradientStops, UINT32 gradientStopsCount, ID2D1GradientStopCollection **gradientStopCollection) \
        { return CreateGradientStopCollection(gradientStops, gradientStopsCount, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, gradientStopCollection); } \
    HRESULT CreateLinearGradientBrush(const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES &linearGradientBrushProperties, ID2D1GradientStopCollection *gradientStopCollection, ID2D1LinearGradientBrush **linearGradientBrush) \
        { return CreateLinearGradientBrush(&linearGradientBrushProperties, NULL, gradientStopCollection, linearGradientBrush); } \
    HRESULT CreateLinearGradientBrush(const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES &linearGradientBrushProperties, const D2D1_BRUSH_PROPERTIES &brushProperties, ID2D1GradientStopCollection *gradientStopCollection, ID2D1LinearGradientBrush **linearGradientBrush) \
        { return CreateLinearGradientBrush(&linearGradientBrushProperties, &brushProperties, gradientStopCollection, linearGradientBrush); } \
    HRESULT CreateRadialGradientBrush(const D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES &radialGradientBrushProperties, ID2D1GradientStopCollection *gradientStopCollection, ID2D1RadialGradientBrush **radialGradientBrush) \
        { return CreateRadialGradientBrush(&radialGradientBrushProperties, NULL, gradientStopCollection, radialGradientBrush); } \
    HRESULT CreateRadialGradientBrush(const D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES &radialGradientBrushProperties, const D2D1_BRUSH_PROPERTIES &brushProperties, ID2D1GradientStopCollection *gradientStopCollection, ID2D1RadialGradientBrush **radialGradientBrush) \
        { return CreateRadialGradientBrush(&radialGradientBrushProperties, &brushProperties, gradientStopCollection, radialGradientBrush); } \
    HRESULT CreateCompatibleRenderTarget(ID2D1BitmapRenderTarget **bitmapRenderTarget) \
        { return CreateCompatibleRenderTarget(NULL, NULL, NULL, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, bitmapRenderTarget); } \
    HRESULT CreateCompatibleRenderTarget(D2D1_SIZE_F desiredSize, ID2D1BitmapRenderTarget **bitmapRenderTarget) \
        { return CreateCompatibleRenderTarget(&desiredSize, NULL, NULL, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, bitmapRenderTarget); } \
    HRESULT CreateCompatibleRenderTarget(D2D1_SIZE_F desiredSize, D2D1_SIZE_U desiredPixelSize, ID2D1BitmapRenderTarget **bitmapRenderTarget) \
        { return CreateCompatibleRenderTarget(&desiredSize, &desiredPixelSize, NULL, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, bitmapRenderTarget); } \
    HRESULT CreateCompatibleRenderTarget(D2D1_SIZE_F desiredSize, D2D1_SIZE_U desiredPixelSize, D2D1_PIXEL_FORMAT desiredFormat, ID2D1BitmapRenderTarget **bitmapRenderTarget) \
        { return CreateCompatibleRenderTarget(&desiredSize, &desiredPixelSize, &desiredFormat, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, bitmapRenderTarget); } \
    HRESULT CreateCompatibleRenderTarget(D2D1_SIZE_F desiredSize, D2D1_SIZE_U desiredPixelSize, D2D1_PIXEL_FORMAT desiredFormat, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS options, ID2D1BitmapRenderTarget **bitmapRenderTarget) \
        { return CreateCompatibleRenderTarget(&desiredSize, &desiredPixelSize, &desiredFormat, options, bitmapRenderTarget); } \
    HRESULT CreateLayer(D2D1_SIZE_F size, ID2D1Layer **layer) \
        { return CreateLayer(&size, layer); } \
    HRESULT CreateLayer(ID2D1Layer **layer) \
        { return CreateLayer(NULL, layer); } \
    void DrawRectangle(const D2D1_RECT_F &rect, ID2D1Brush *brush, FLOAT strokeWidth = 1.0f, ID2D1StrokeStyle *strokeStyle = NULL) \
        { DrawRectangle(&rect, brush, strokeWidth, strokeStyle); } \
    void FillRectangle(const D2D1_RECT_F &rect, ID2D1Brush *brush) \
        { FillRectangle(&rect, brush); } \
    void DrawRoundedRectangle(const D2D1_ROUNDED_RECT &roundedRect, ID2D1Brush *brush, FLOAT strokeWidth = 1.0f, ID2D1StrokeStyle *strokeStyle = NULL) \
        { DrawRoundedRectangle(&roundedRect, brush, strokeWidth, strokeStyle); } \
    void FillRoundedRectangle(const D2D1_ROUNDED_RECT &roundedRect, ID2D1Brush *brush) \
        { FillRoundedRectangle(&roundedRect, brush); } \
    void DrawEllipse(const D2D1_ELLIPSE &ellipse, ID2D1Brush *brush, FLOAT strokeWidth = 1.0f, ID2D1StrokeStyle *strokeStyle = NULL) \
        { DrawEllipse(&ellipse, brush, strokeWidth, strokeStyle); } \
    void FillEllipse(const D2D1_ELLIPSE &ellipse, ID2D1Brush *brush) \
        { FillEllipse(&ellipse, brush); } \
    void FillOpacityMask(ID2D1Bitmap *opacityMask, ID2D1Brush *brush, D2D1_OPACITY_MASK_CONTENT content, const D2D1_RECT_F &destinationRectangle, const D2D1_RECT_F &sourceRectangle) \
        { FillOpacityMask(opacityMask, brush, content, &destinationRectangle, &sourceRectangle); } \
    void DrawBitmap(ID2D1Bitmap *bitmap, const D2D1_RECT_F &destinationRectangle, FLOAT opacity = 1.0f, D2D1_BITMAP_INTERPOLATION_MODE interpolationMode = D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, const D2D1_RECT_F *sourceRectangle = NULL) \
        { DrawBitmap(bitmap, &destinationRectangle, opacity, interpolationMode, sourceRectangle); } \
    void DrawBitmap(ID2D1Bitmap *bitmap, const D2D1_RECT_F &destinationRectangle, FLOAT opacity, D2D1_BITMAP_INTERPOLATION_MODE interpolationMode, const D2D1_RECT_F &sourceRectangle) \
        { DrawBitmap(bitmap, &destinationRectangle, opacity, interpolationMode, &sourceRectangle); } \
    void SetTransform(const D2D1_MATRIX_3X2_F &transform) \
        { SetTransform(&transform); } \
    void PushLayer(const D2D1_LAYER_PARAMETERS &layerParameters, ID2D1Layer *layer) \
        { PushLayer(&layerParameters, layer); } \
    void PushAxisAlignedClip(const D2D1_RECT_F &clipRect, D2D1_ANTIALIAS_MODE antialiasMode) \
        { PushAxisAlignedClip(&clipRect, antialiasMode); } \
    void Clear(const D2D1_COLOR_F &clearColor) \
        { Clear(&clearColor); } \
    void DrawText(const WCHAR *string, UINT32 stringLength, IDWriteTextFormat *textFormat, const D2D1_RECT_F &layoutRect, ID2D1Brush *defaultForegroundBrush, D2D1_DRAW_TEXT_OPTIONS options = D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE measuringMode = DWRITE_MEASURING_MODE_NATURAL) \
        { DrawText(string, stringLength, textFormat, &layoutRect, defaultForegroundBrush, options, measuringMode); } \
    BOOL IsSupported(const D2D1_RENDER_TARGET_PROPERTIES &renderTargetProperties) \
        { return IsSupported(&renderTargetProperties); }

#define ID2D1HwndRenderTarget_CPP_HELPERS \
    HRESULT Resize(const D2D1_SIZE_U &pixelSize) \
        { return Resize(&pixelSize); }

#define ID2D1Factory_CPP_HELPERS \
    HRESULT CreateRectangleGeometry(const D2D1_RECT_F &rectangle, ID2D1RectangleGeometry **rectangleGeometry) \
        { return CreateRectangleGeometry(&rectangle, rectangleGeometry); } \
    HRESULT CreateRoundedRectangleGeometry(const D2D1_ROUNDED_RECT &roundedRectangle, ID2D1RoundedRectangleGeometry **roundedRectangleGeometry) \
        { return CreateRoundedRectangleGeometry(&roundedRectangle, roundedRectangleGeometry); } \
    HRESULT CreateEllipseGeometry(const D2D1_ELLIPSE &ellipse, ID2D1EllipseGeometry **ellipseGeometry) \
        { return CreateEllipseGeometry(&ellipse, ellipseGeometry); } \
    HRESULT CreateTransformedGeometry(ID2D1Geometry *sourceGeometry, const D2D1_MATRIX_3X2_F &transform, ID2D1TransformedGeometry **transformedGeometry) \
        { return CreateTransformedGeometry(sourceGeometry, &transform, transformedGeometry); } \
    HRESULT CreateStrokeStyle(const D2D1_STROKE_STYLE_PROPERTIES &strokeStyleProperties, const FLOAT *dashes, UINT32 dashesCount, ID2D1StrokeStyle **strokeStyle) \
        { return CreateStrokeStyle(&strokeStyleProperties, dashes, dashesCount, strokeStyle); } \
    HRESULT CreateDrawingStateBlock(const D2D1_DRAWING_STATE_DESCRIPTION &drawingStateDescription, ID2D1DrawingStateBlock **drawingStateBlock) \
        { return CreateDrawingStateBlock(&drawingStateDescription, NULL, drawingStateBlock); } \
    HRESULT CreateDrawingStateBlock(ID2D1DrawingStateBlock **drawingStateBlock) \
        { return CreateDrawingStateBlock(NULL, NULL, drawingStateBlock); } \
    HRESULT CreateWicBitmapRenderTarget(IWICBitmap *target, const D2D1_RENDER_TARGET_PROPERTIES &renderTargetProperties, ID2D1RenderTarget **renderTarget) \
        { return CreateWicBitmapRenderTarget(target, &renderTargetProperties, renderTarget); } \
    HRESULT CreateHwndRenderTarget(const D2D1_RENDER_TARGET_PROPERTIES &renderTargetProperties, const D2D1_HWND_RENDER_TARGET_PROPERTIES &hwndRenderTargetProperties, ID2D1HwndRenderTarget **hwndRenderTarget) \
        { return CreateHwndRenderTarget(&renderTargetProperties, &hwndRenderTargetProperties, hwndRenderTarget); } \
    HRESULT CreateDxgiSurfaceRenderTarget(IDXGISurface *dxgiSurface, const D2D1_RENDER_TARGET_PROPERTIES &renderTargetProperties, ID2D1RenderTarget **renderTarget) \
        { return CreateDxgiSurfaceRenderTarget(dxgiSurface, &renderTargetProperties, renderTarget); }

/* Interfaces that redeclare a base method keep the base overloads visible, as in the Windows SDK. */
#define ID2D1DrawingStateBlock1_CPP_HELPERS \
    using ID2D1DrawingStateBlock::GetDescription; \
    using ID2D1DrawingStateBlock::SetDescription;

#define ID2D1DeviceContext_CPP_HELPERS \
    using ID2D1RenderTarget::CreateBitmap; \
    using ID2D1RenderTarget::CreateBitmapFromWicBitmap; \
    using ID2D1RenderTarget::CreateGradientStopCollection; \
    using ID2D1RenderTarget::CreateBitmapBrush; \
    using ID2D1RenderTarget::DrawGlyphRun; \
    using ID2D1RenderTarget::DrawBitmap; \
    using ID2D1RenderTarget::PushLayer; \
    using ID2D1RenderTarget::FillOpacityMask;

#define ID2D1Factory1_CPP_HELPERS \
    using ID2D1Factory::CreateStrokeStyle; \
    using ID2D1Factory::CreatePathGeometry; \
    using ID2D1Factory::CreateDrawingStateBlock;

#endif /* __cplusplus && !CINTERFACE && !D2D_USE_C_DEFINITIONS */

#endif /* _D2D1_OVERLOADS_H_ */
