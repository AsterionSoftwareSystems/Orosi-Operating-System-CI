#pragma once

#include "wine/nsi.h"

/* nsi.c: a GetAllParameters request answered by \\Device\\Nsi alone. */
DWORD nsi_device_get_all_parameters(struct nsi_get_all_parameters_ex *params);

void nsi_overlay_rows(const NPI_MODULEID *module, UINT table, const void *key_data, void *rw_data, void *static_data, UINT count);
BOOL nsi_overlay_parameter_needs_overlay(const struct nsi_get_parameter_ex *params);
DWORD nsi_overlay_get_parameter(struct nsi_get_parameter_ex *params);
