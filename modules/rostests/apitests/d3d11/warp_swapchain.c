/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     A WARP Direct3D 11 device accepts R8G8B8A8 and B8G8R8A8 swapchains and render targets
 */

#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <stdio.h>
#include <wine/test.h>

static const DXGI_FORMAT Formats[] =
{
    DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM,
    DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
};

START_TEST(warp_swapchain)
{
    HWND window = CreateWindowA("static", "warp swapchain", WS_POPUP | WS_VISIBLE, 0, 0, 128, 128, NULL, NULL, NULL, NULL);
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    D3D_FEATURE_LEVEL level;
    IDXGIDevice *dxgi_device = NULL;
    IDXGIAdapter *adapter = NULL;
    IDXGIFactory2 *factory = NULL;
    HRESULT hr;
    unsigned i, e;

    ShowWindow(window, SW_SHOWNORMAL);
    UpdateWindow(window);
    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, &level, &context);
    ok(hr == S_OK, "D3D11CreateDevice(WARP) returned %#lx.\n", hr);
    if (FAILED(hr))
        return;
    printf("WARP level %#x\n", level);

    hr = ID3D11Device_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi_device);
    ok(hr == S_OK, "QueryInterface(IDXGIDevice) returned %#lx.\n", hr);
    hr = IDXGIDevice_GetAdapter(dxgi_device, &adapter);
    ok(hr == S_OK, "GetAdapter returned %#lx.\n", hr);
    hr = IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);
    ok(hr == S_OK, "GetParent(IDXGIFactory2) returned %#lx.\n", hr);

    for (i = 0; i < ARRAY_SIZE(Formats); ++i)
    {
        UINT support = 0;
        D3D11_TEXTURE2D_DESC tex = {0};
        ID3D11Texture2D *texture = NULL;
        DXGI_SWAP_CHAIN_DESC1 desc = {0};
        IDXGISwapChain1 *swapchain;
        static const DXGI_SWAP_EFFECT effects[] = { DXGI_SWAP_EFFECT_DISCARD, DXGI_SWAP_EFFECT_FLIP_DISCARD };

        hr = ID3D11Device_CheckFormatSupport(device, Formats[i], &support);
        printf("WARP format %u: CheckFormatSupport hr=%#lx support=%#x\n", Formats[i], hr, support);
        if (Formats[i] != DXGI_FORMAT_R10G10B10A2_UNORM)
            ok(hr == S_OK && support, "format %u: CheckFormatSupport returned %#lx, support %#x.\n", Formats[i], hr, support);

        tex.Width = tex.Height = 64;
        tex.MipLevels = tex.ArraySize = 1;
        tex.Format = Formats[i];
        tex.SampleDesc.Count = 1;
        tex.Usage = D3D11_USAGE_DEFAULT;
        tex.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        hr = ID3D11Device_CreateTexture2D(device, &tex, NULL, &texture);
        printf("WARP format %u: CreateTexture2D(RT|SRV) hr=%#lx\n", Formats[i], hr);
        if (texture) ID3D11Texture2D_Release(texture);

        if (Formats[i] == DXGI_FORMAT_R10G10B10A2_UNORM)
            continue;
        for (e = 0; e < ARRAY_SIZE(effects); ++e)
        {
            /* sRGB swapchains are blt-model only; FP16 is tested with flip. */
            BOOL srgb = Formats[i] == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || Formats[i] == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            BYTE want_g = (srgb || Formats[i] == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 0xbc : 0x80;

            if ((srgb && effects[e] == DXGI_SWAP_EFFECT_FLIP_DISCARD)
                    || (Formats[i] == DXGI_FORMAT_R16G16B16A16_FLOAT && effects[e] == DXGI_SWAP_EFFECT_DISCARD))
                continue;
            swapchain = NULL;
            desc.Width = desc.Height = 64;
            desc.Format = Formats[i];
            desc.SampleDesc.Count = 1;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.BufferCount = effects[e] == DXGI_SWAP_EFFECT_FLIP_DISCARD ? 2 : 1;
            desc.SwapEffect = effects[e];
            hr = IDXGIFactory2_CreateSwapChainForHwnd(factory, (IUnknown *)device, window, &desc, NULL, NULL, &swapchain);
            printf("WARP format %u effect %u: CreateSwapChainForHwnd hr=%#lx\n", Formats[i], effects[e], (unsigned long)hr);
            todo_if(Formats[i] == DXGI_FORMAT_R16G16B16A16_FLOAT)  /* known gap: FP16 flip is rejected */
            ok(hr == S_OK, "format %u effect %u: CreateSwapChainForHwnd returned %#lx.\n", Formats[i], effects[e], hr);
            if (swapchain)
            {
                ID3D11Texture2D *backbuffer = NULL;
                ID3D11RenderTargetView *rtv = NULL;
                static const float color[4] = {1.0f, 0.5f, 0.0f, 1.0f};

                hr = IDXGISwapChain1_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&backbuffer);
                ok(hr == S_OK, "GetBuffer returned %#lx.\n", hr);
                if (SUCCEEDED(hr) && SUCCEEDED(hr = ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)backbuffer, NULL, &rtv)))
                {
                    HDC dc;
                    COLORREF pixel;

                    ID3D11DeviceContext_ClearRenderTargetView(context, rtv, color);
                    hr = IDXGISwapChain1_Present(swapchain, 0, 0);
                    ok(hr == S_OK, "Present returned %#lx.\n", hr);
                    Sleep(200);
                    dc = GetDC(window);
                    pixel = GetPixel(dc, 20, 20);
                    ReleaseDC(window, dc);
                    printf("WARP format %u effect %u: presented pixel %02x%02x%02x (R,G,B), clear was ff8000 (expect G %02x)\n", Formats[i], effects[e],
                            GetRValue(pixel), GetGValue(pixel), GetBValue(pixel), want_g);
                    ok(GetRValue(pixel) >= 0xfc && GetGValue(pixel) + 6 >= want_g && GetGValue(pixel) <= want_g + 6 && GetBValue(pixel) <= 0x04,
                            "format %u effect %u: presented pixel R=%#x G=%#x B=%#x, expected ff%02x00 (channels swapped or wrong encoding?).\n",
                            Formats[i], effects[e], GetRValue(pixel), GetGValue(pixel), GetBValue(pixel), want_g);
                    ID3D11RenderTargetView_Release(rtv);
                }
                else
                {
                    hr = IDXGISwapChain1_Present(swapchain, 0, 0);
                    ok(hr == S_OK, "Present returned %#lx.\n", hr);
                }
                if (backbuffer) ID3D11Texture2D_Release(backbuffer);
                IDXGISwapChain1_Release(swapchain);
            }
        }
    }

    /* Diagnostics for the FP16 flip gap: vary effect, buffer count and usage. */
    {
        static const DXGI_SWAP_EFFECT fx[] = { DXGI_SWAP_EFFECT_DISCARD, DXGI_SWAP_EFFECT_SEQUENTIAL,
                DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_SWAP_EFFECT_FLIP_DISCARD };
        static const DXGI_FORMAT fmts[] = { DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R10G10B10A2_UNORM,
                DXGI_FORMAT_R8G8B8A8_UNORM };
        static const DXGI_USAGE usages[] = { DXGI_USAGE_RENDER_TARGET_OUTPUT,
                DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT };
        unsigned a, b, c;

        for (a = 0; a < ARRAY_SIZE(fmts); ++a)
        for (b = 0; b < ARRAY_SIZE(fx); ++b)
        for (c = 0; c < ARRAY_SIZE(usages); ++c)
        {
            DXGI_SWAP_CHAIN_DESC1 d = {0};
            IDXGISwapChain1 *sc = NULL;

            d.Width = d.Height = 64;
            d.Format = fmts[a];
            d.SampleDesc.Count = 1;
            d.BufferUsage = usages[c];
            d.BufferCount = fx[b] >= DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL ? 2 : 1;
            d.SwapEffect = fx[b];
            hr = IDXGIFactory2_CreateSwapChainForHwnd(factory, (IUnknown *)device, window, &d, NULL, NULL, &sc);
            printf("DIAG fmt %u effect %u usage %#x buffers %u: hr=%#lx\n", fmts[a], fx[b], usages[c], d.BufferCount, (unsigned long)hr);
            if (sc) IDXGISwapChain1_Release(sc);
        }
    }

    IDXGIFactory2_Release(factory);
    IDXGIAdapter_Release(adapter);
    IDXGIDevice_Release(dxgi_device);
    ID3D11DeviceContext_Release(context);
    ID3D11Device_Release(device);
    DestroyWindow(window);
}
