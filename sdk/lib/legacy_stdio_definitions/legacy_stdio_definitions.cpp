/*
 * PROJECT:     LiberNT CRT library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Out-of-line stdio functions for objects built against the classic CRT headers
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

// The UCRT headers emit the printf and scanf families as inline wrappers over the
// __stdio_common_* exports; with _CRT_STDIO_INLINE empty they become ordinary definitions.
#define _CRT_STDIO_INLINE
#include <stdio.h>
#include <wchar.h>
