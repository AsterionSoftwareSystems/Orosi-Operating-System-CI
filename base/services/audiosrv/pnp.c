/*
 * PROJECT:     ReactOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Audio Service Plug and Play
 * COPYRIGHT:   Copyright 2007 Andrew Greenwood <silverblade@reactos.org>
 *              Copyright 2026 Vitaly Orekhov <vkvo2000@vivaldi.net>
 */

#include "audiosrv.h"

#include <winreg.h>
#include <winuser.h>
#include <mmsystem.h>
#include <ks.h>
#include <ksmedia.h>

#define NDEBUG
#include <debug.h>

static HDEVNOTIFY device_notification_handle = NULL;
static UINT uWinMMDeviceChange = 0;

/*
    Registers the message winmm listens for on device changes.
*/

BOOL
ProcessExistingDevices(VOID)
{
    uWinMMDeviceChange = RegisterWindowMessageW(L"winmm_devicechange");

    if (uWinMMDeviceChange == 0)
        DPRINT1("Failed to register winmm_devicechange window message: GetLastError %u\n", GetLastError());

    return TRUE;
}


DWORD
ProcessDeviceArrival(DEV_BROADCAST_DEVICEINTERFACE* device)
{
    DWORD dwInfo = BSM_ALLDESKTOPS | BSM_APPLICATIONS;
    BroadcastSystemMessageW(BSF_POSTMESSAGE, &dwInfo, uWinMMDeviceChange, 0, 0);

    return NO_ERROR;
}

DWORD
ProcessDeviceRemovalComplete(DEV_BROADCAST_DEVICEINTERFACE* device)
{
    DWORD dwInfo = BSM_ALLDESKTOPS | BSM_APPLICATIONS;
    BroadcastSystemMessageW(BSF_POSTMESSAGE, &dwInfo, uWinMMDeviceChange, 0, 0);

    return NO_ERROR;
}


/*
    Request notification of device additions/removals.
*/

BOOL
RegisterForDeviceNotifications(VOID)
{
    DEV_BROADCAST_DEVICEINTERFACE notification_filter;

    const GUID wdmaud_guid = {STATIC_KSCATEGORY_AUDIO};

    ZeroMemory(&notification_filter, sizeof(notification_filter));
    notification_filter.dbcc_size = sizeof(DEV_BROADCAST_DEVICEINTERFACE);
    notification_filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    notification_filter.dbcc_classguid = wdmaud_guid;

    device_notification_handle =
        RegisterDeviceNotificationW((HANDLE) service_status_handle,
                                    &notification_filter,
                                    DEVICE_NOTIFY_SERVICE_HANDLE);
    if (!device_notification_handle)
    {
        DPRINT("failed with error %d\n", GetLastError());
    }

    return ( device_notification_handle != NULL );
}


/*
    When we're not interested in device notifications any more, this gets
    called.
*/

VOID
UnregisterDeviceNotifications(VOID)
{
    if (device_notification_handle)
    {
        if (UnregisterDeviceNotification(device_notification_handle))
            device_notification_handle = NULL;
    }
}


/*
    Device events from the main service handler get passed to this.
*/

DWORD
HandleDeviceEvent(
    DWORD dwEventType,
    LPVOID lpEventData)
{
    switch (dwEventType)
    {
        case DBT_DEVICEARRIVAL:
        {
            DEV_BROADCAST_DEVICEINTERFACE* incoming_device =
                (DEV_BROADCAST_DEVICEINTERFACE*)lpEventData;

            return ProcessDeviceArrival(incoming_device);
        }

        case DBT_DEVICEREMOVECOMPLETE:
        {
            DEV_BROADCAST_DEVICEINTERFACE* removed_device =
                (DEV_BROADCAST_DEVICEINTERFACE*)lpEventData;
            
            return ProcessDeviceRemovalComplete(removed_device);
        }

        default:
        {
            break;
        }
    }

    return NO_ERROR;
}
