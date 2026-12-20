/*
 * PROJECT:     Orosi msvcp140_1.dll
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     x86 thiscall wrappers for MSVC builds
 * COPYRIGHT:   Copyright 2010-2026 Wine team
 *              Copyright 2026 Leeway Open Software
 */

#include <asm.inc>

.code

MACRO(DEFINE_THISCALL_WRAPPER, func, args)
EXTERN _&func&@&args:PROC
PUBLIC ___thiscall_&func
___thiscall_&func:
    pop eax
    push ecx
    push eax
    jmp _&func&@&args
ENDM

DEFINE_THISCALL_WRAPPER type_info_vector_dtor, 8
DEFINE_THISCALL_WRAPPER nop_dtor, 4
DEFINE_THISCALL_WRAPPER do_is_equal, 8
DEFINE_THISCALL_WRAPPER aligned_do_allocate, 12
DEFINE_THISCALL_WRAPPER aligned_do_deallocate, 16
DEFINE_THISCALL_WRAPPER unaligned_do_allocate, 12
DEFINE_THISCALL_WRAPPER unaligned_do_deallocate, 16
DEFINE_THISCALL_WRAPPER null_do_allocate, 12
DEFINE_THISCALL_WRAPPER null_do_deallocate, 16

END
