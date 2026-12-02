/*
 * PROJECT:     LiberNT kernel-mode tests - M3 file behaviour gate
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 */

#ifndef _KMTEST_M3FILE_GATE_H_
#define _KMTEST_M3FILE_GATE_H_

#define IOCTL_M3FILE_GATE_START   1
#define IOCTL_M3FILE_GATE_CHECK   2
#define IOCTL_M3FILE_GATE_STOP    3

#define M3FILE_GATE_INPUT_PATH L"C:\\Program Files\\M3FileGate\\m3file-gate.txt"
#define M3FILE_GATE_STORE_PATH L"\\??\\C:\\Users\\Public\\M3FileGateStore\\m3file-gate.txt"
#define M3FILE_GATE_STORE_USER_PATH L"C:\\Users\\Public\\M3FileGateStore\\m3file-gate.txt"

#endif
