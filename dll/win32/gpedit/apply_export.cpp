/*
 * gpedit.dll's ApplyLocalPolicy export: a thin wrapper over the shared PReg
 * engine (sdk/lib/preglib). gpsvc imports this name from gpedit; the engine
 * itself is PregApplyPolicy in preglib, which userenv also links.
 */
#include <windows.h>
#include "apply.hpp" /* PregApplyPolicy (sdk/lib/preglib) */

extern "C" HRESULT WINAPI ApplyLocalPolicy(const BYTE *pol, SIZE_T len, HKEY root)
{
    return PregApplyPolicy(pol, len, root);
}
