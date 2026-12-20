/*
 * PROJECT:     Orosi msvcp140_1.dll
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     x64 C++ V-tables for MSVC builds
 * COPYRIGHT:   Copyright 2010-2026 Wine team
 *              Copyright 2026 Leeway Open Software
 */

#include <asm.inc>

.const

MACRO(START_VTABLE, shortname)
EXTERN &shortname&_rtti:PROC
    .quad &shortname&_rtti
PUBLIC &shortname&_vtable
&shortname&_vtable:
ENDM

MACRO(VTABLE_ADD_FUNC, func)
EXTERN &func:PROC
    .quad &func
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
