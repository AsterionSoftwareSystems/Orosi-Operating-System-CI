/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Arrival/removal notifications for disk, CD-ROM and volume interfaces
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ostorint.h"

#include <winreg.h>
#include <cfgmgr32.h>

namespace orostor
{

static DWORD CALLBACK OnNotify(HCMNOTIFICATION notify, PVOID context, CM_NOTIFY_ACTION action,
                               PCM_NOTIFY_EVENT_DATA data, DWORD size)
{
    Watcher *w = (Watcher *)context;

    UNREFERENCED_PARAMETER(notify);
    UNREFERENCED_PARAMETER(data);
    UNREFERENCED_PARAMETER(size);
    if ((action == CM_NOTIFY_ACTION_DEVICEINTERFACEARRIVAL || action == CM_NOTIFY_ACTION_DEVICEINTERFACEREMOVAL) &&
        w && w->Callback)
        w->Callback(w->Context);
    return ERROR_SUCCESS;
}

HRESULT Watcher::Start(ChangeCallback callback, void *context)
{
    const GUID *classes[3] = { &IfDisk, &IfCdrom, &IfVolume };

    Stop();
    Callback = callback;
    Context = context;
    for (int i = 0; i < 3; i++)
    {
        CM_NOTIFY_FILTER filter = {};
        HCMNOTIFICATION notify = NULL;

        filter.cbSize = sizeof(filter);
        filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
        filter.u.DeviceInterface.ClassGuid = *classes[i];
        CONFIGRET cr = CM_Register_Notification(&filter, this, OnNotify, &notify);
        if (cr != CR_SUCCESS)
        {
            Stop();
            return HRESULT_FROM_WIN32(CM_MapCrToWin32Err(cr, ERROR_NOT_SUPPORTED));
        }
        Handles[i] = notify;
    }
    return S_OK;
}

void Watcher::Stop()
{
    for (int i = 0; i < 3; i++)
    {
        if (Handles[i])
            CM_Unregister_Notification((HCMNOTIFICATION)Handles[i]);
        Handles[i] = NULL;
    }
}

Watcher::~Watcher()
{
    Stop();
}

} /* namespace orostor */
