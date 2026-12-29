/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Values shared by the interrupt DPC test miniport and its user-mode test
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#pragma once

/* QEMU "edu" device: BAR0 offset 0x24 reads the interrupt status, a write
 * to 0x60 raises an interrupt with those status bits and a write to 0x64
 * acknowledges them. */
#define NDISINT_HARDWARE_ID L"PCI\\VEN_1234&DEV_11E8"
#define NDISINT_PARAMETERS_KEY L"SYSTEM\\CurrentControlSet\\Services\\ndisint_drv\\Parameters"
#define NDISINT_UNSET 0xA5A5A5A5UL
