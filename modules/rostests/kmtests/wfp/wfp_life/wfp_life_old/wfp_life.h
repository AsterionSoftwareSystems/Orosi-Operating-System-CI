/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     What a connectionless endpoint's classification state costs over time
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#pragma once

#define IOCTL_WFPLIFE_SETUP     1
#define IOCTL_WFPLIFE_ARM       2
#define IOCTL_WFPLIFE_BURST     3
#define IOCTL_WFPLIFE_IDLE      4
#define IOCTL_WFPLIFE_GROUPS    5
#define IOCTL_WFPLIFE_TEARDOWN  6

#define WFPLIFE_PORT       51521
#define WFPLIFE_BURST      10
#define WFPLIFE_IDLE_MS    6000
