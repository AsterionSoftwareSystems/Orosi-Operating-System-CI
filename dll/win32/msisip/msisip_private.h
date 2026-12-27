/*
 * PROJECT:     LiberNT MSI SIP
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Shared declarations of the MSI SIP
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

HRESULT msisip_open_subject(const SIP_SUBJECTINFO *info, IStorage **stg);
