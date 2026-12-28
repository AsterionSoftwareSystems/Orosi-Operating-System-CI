#define STANDALONE
#include <wine/test.h>

extern void func_hal_render(void);
extern void func_dxva2_service(void);
extern void func_hal_resource(void);
extern void func_video_device(void);
extern void func_warp_swapchain(void);
extern void func_winrt_interop(void);

const struct test winetest_testlist[] =
{
    { "hal_render", func_hal_render },
    { "dxva2_service", func_dxva2_service },
    { "hal_resource", func_hal_resource },
    { "video_device", func_video_device },
    { "warp_swapchain", func_warp_swapchain },
    { "winrt_interop", func_winrt_interop },

    { 0, 0 }
};
