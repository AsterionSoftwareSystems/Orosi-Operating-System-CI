/*
 * PROJECT:     Orosi C++ runtime library
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     std::nothrow, in its own object so that only one definition is linked
 *              when a module also links the MSVC STL (libcpmt defines it as well)
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <new>

const std::nothrow_t std::nothrow;
