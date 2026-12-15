/*
 * PROJECT:     Orosi Mobility Center
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The volume tile: the default output device through its endpoint volume.
 *              It has its own source file because the audio endpoint headers and
 *              powrprof.h (through ntsecapi.h) both define an enumerator named Network.
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define COBJMACROS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <objbase.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>

#include "mblctr.h"

static IAudioEndpointVolume *g_pVolume;

VOID
Volume_Open(VOID)
{
    IMMDeviceEnumerator *pEnum = NULL;
    IMMDevice *pDevice = NULL;

    if (g_pVolume)
        return;
    if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IMMDeviceEnumerator, (void **)&pEnum)))
        return;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(pEnum, eRender, eMultimedia, &pDevice)))
    {
        IMMDevice_Activate(pDevice, &IID_IAudioEndpointVolume, CLSCTX_INPROC_SERVER, NULL, (void **)&g_pVolume);
        IMMDevice_Release(pDevice);
    }
    IMMDeviceEnumerator_Release(pEnum);
}

VOID
Volume_Close(VOID)
{
    if (g_pVolume)
    {
        IAudioEndpointVolume_Release(g_pVolume);
        g_pVolume = NULL;
    }
}

BOOL
Volume_GetLevel(float *pLevel)
{
    return g_pVolume && SUCCEEDED(IAudioEndpointVolume_GetMasterVolumeLevelScalar(g_pVolume, pLevel));
}

BOOL
Volume_GetMute(BOOL *pbMute)
{
    return g_pVolume && SUCCEEDED(IAudioEndpointVolume_GetMute(g_pVolume, pbMute));
}

VOID
Volume_SetLevel(float Level)
{
    if (g_pVolume)
        IAudioEndpointVolume_SetMasterVolumeLevelScalar(g_pVolume, Level, NULL);
}

VOID
Volume_SetMute(BOOL bMute)
{
    if (g_pVolume)
        IAudioEndpointVolume_SetMute(g_pVolume, bMute, NULL);
}
