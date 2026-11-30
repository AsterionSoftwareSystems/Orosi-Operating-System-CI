/*
 * PROJECT:     ReactOS Run-Time Library
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     ARM64 context capture and restore for the kernel (keeps the PCR in x18)
 */

#define RTL_KERNEL_CONTEXT
#include "context_asm.S"
