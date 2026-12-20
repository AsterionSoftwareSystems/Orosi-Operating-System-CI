/*
 * Apply a local GPO's Registry.pol to the live registry (gpsvc refresh path).
 * Clean-room from [MS-GPREG] section 3.2.5.1; no Microsoft, ReactOS or Wine code.
 * See NODERIV-gpedit.md.
 *
 * Each instruction's Key is created under `root` (HKLM for the Machine file,
 * HKCU for the User file - the root is implied by scope, not stored in the .pol).
 * A plain instruction sets its value; the special "**" value-names act instead:
 *   **DeleteValues (REG_SZ ';'-list)  - delete the listed values
 *   **Del.<name>   (REG_SZ, data " ") - delete the one value <name>
 *   **DelVals.     (REG_SZ, data " ") - delete all values in the key
 *   **DeleteKeys   (REG_SZ ';'-list)  - delete the listed immediate subkeys
 *   **SecureKey    (REG_DWORD)        - 1 secures the key, else resets it
 *   **soft.<name>  (any type)         - create <name> only if it does not exist
 * Instructions are applied in file order (last-writer-wins) and are additive
 * over the existing registry; removal happens only via the delete directives.
 */
#pragma once

#include <windef.h>
#include <winbase.h>

/* Apply the PReg image `pol` (`len` bytes) under `root` (HKEY_LOCAL_MACHINE or
 * HKEY_CURRENT_USER in production; a scratch key under test). Returns S_OK when
 * the file was applied (individual write errors are ignored per the spec),
 * E_INVALIDARG on a bad signature/format (the whole file is skipped).
 *
 * C linkage so C callers import it: gpedit re-exports it as ApplyLocalPolicy
 * (gpsvc imports that); userenv applies the per-user file in the user context. */
#ifdef __cplusplus
extern "C" {
#endif

HRESULT WINAPI PregApplyPolicy(const BYTE *pol, SIZE_T len, HKEY root);

#ifdef __cplusplus
}
#endif
