/*
 * PROJECT:     Orosi msvcp140_1.dll
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     x86 C++ V-tables for MSVC builds
 * COPYRIGHT:   Copyright 2010-2026 Wine team
 *              Copyright 2026 Leeway Open Software
 */

#include <asm.inc>

.const
ASSUME CS:NOTHING

MACRO(START_VTABLE, shortname)
EXTERN _&shortname&_rtti:PROC
    .long _&shortname&_rtti
PUBLIC _&shortname&_vtable
_&shortname&_vtable:
ENDM

MACRO(VTABLE_ADD_FUNC, func)
EXTERN ___thiscall_&func:PROC
    .long ___thiscall_&func
ENDM

START_VTABLE type_info
    VTABLE_ADD_FUNC type_info_vector_dtor

START_VTABLE aligned_resource
    VTABLE_ADD_FUNC nop_dtor
    VTABLE_ADD_FUNC aligned_do_allocate
    VTABLE_ADD_FUNC aligned_do_deallocate
    VTABLE_ADD_FUNC do_is_equal

START_VTABLE unaligned_resource
    VTABLE_ADD_FUNC nop_dtor
    VTABLE_ADD_FUNC unaligned_do_allocate
    VTABLE_ADD_FUNC unaligned_do_deallocate
    VTABLE_ADD_FUNC do_is_equal

START_VTABLE null_resource
    VTABLE_ADD_FUNC nop_dtor
    VTABLE_ADD_FUNC null_do_allocate
    VTABLE_ADD_FUNC null_do_deallocate
    VTABLE_ADD_FUNC do_is_equal

END
