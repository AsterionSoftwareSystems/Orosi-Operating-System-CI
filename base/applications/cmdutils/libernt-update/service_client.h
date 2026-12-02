#ifndef LIBERNT_UPDATE_SERVICE_CLIENT_H
#define LIBERNT_UPDATE_SERVICE_CLIENT_H

#include "../../../system/servicing/libservicing/update_service_protocol.h"

DWORD LnUpdateServiceCall(const WCHAR *verb, const WCHAR *packageId,
                          const WCHAR *version, LN_UPDATE_SERVICE_RESPONSE *response);

#endif
