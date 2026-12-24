/*
 * PROJECT:     ReactOS
 * LICENSE:     GPL - See COPYING in the top level directory
 * PURPOSE:     Audio Service (private header)
 * COPYRIGHT:   Copyright 2007 Andrew Greenwood
 */

#ifndef _AUDIOSRV_PCH_
#define _AUDIOSRV_PCH_

#include <stdarg.h>

#include <windef.h>
#include <winbase.h>
#include <malloc.h>
#include <dbt.h>
#include <audiosrv/audiosrv.h>

#ifndef AUDIOSRV_PRIVATE_H
#define AUDIOSRV_PRIVATE_H

extern SERVICE_STATUS_HANDLE service_status_handle;


/* Plug and Play (pnp.c) */

BOOL
ProcessExistingDevices(VOID);

DWORD
ProcessDeviceArrival(DEV_BROADCAST_DEVICEINTERFACE* device);

BOOL
RegisterForDeviceNotifications(VOID);

VOID
UnregisterDeviceNotifications(VOID);

DWORD
HandleDeviceEvent(
    DWORD dwEventType,
    LPVOID lpEventData);

BOOL
StartSystemAudioServices(VOID);

#ifdef OROSI_AUDIO_ENGINE
/* Rust library orosi-audiosrv */
DWORD OrosiAudioStart(VOID);
VOID OrosiAudioStop(VOID);
#endif

#endif

#endif /* _AUDIOSRV_PCH_ */
