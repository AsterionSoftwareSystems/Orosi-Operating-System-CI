/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Device health from the storage contracts; missing contracts stay "not available"
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ostorint.h"
#include "orobroker.h"

#include <stddef.h>

namespace orostor
{

/* STORAGE_PROTOCOL_NVME_DATA_TYPE / NVME_LOG_PAGE_HEALTH_INFO (not in our ntddstor.h yet) */
static const ULONG NvmeDataTypeLogPage = 2;
static const ULONG NvmeLogPageHealth = 2;
static const ULONG NvmeHealthLogSize = 512;

static void ReadTemperature(HANDLE h, Health &out)
{
    std::vector<BYTE> buf;
    DWORD err = QueryProperty(h, StorageDeviceTemperatureProperty, buf);

    if (err == ERROR_SUCCESS && buf.size() >= sizeof(STORAGE_TEMPERATURE_DATA_DESCRIPTOR))
    {
        const STORAGE_TEMPERATURE_DATA_DESCRIPTOR *t = (const STORAGE_TEMPERATURE_DATA_DESCRIPTOR *)buf.data();
        if (t->InfoCount > 0)
        {
            out.TemperatureC.Set(t->TemperatureInfo[0].Temperature);
            if (t->TemperatureInfo[0].OverThreshold)
                out.TemperatureWarnC.Set(t->TemperatureInfo[0].OverThreshold);
            else
                out.TemperatureWarnC.Fail(ERROR_NOT_SUPPORTED, L"StorageDeviceTemperatureProperty");
            return;
        }
        err = ERROR_NOT_SUPPORTED;
    }
    out.TemperatureC.Fail(PropertyError(err), L"StorageDeviceTemperatureProperty");
    out.TemperatureWarnC.Fail(PropertyError(err), L"StorageDeviceTemperatureProperty");
}

static void ReadPredictFailure(HANDLE h, Health &out)
{
    STORAGE_PREDICT_FAILURE pf = {};
    DWORD returned;

    if (DeviceIoControl(h, IOCTL_STORAGE_PREDICT_FAILURE, NULL, 0, &pf, sizeof(pf), &returned, NULL))
        out.PredictFailure.Set(pf.PredictFailure != 0);
    else
        out.PredictFailure.Fail(GetLastError(), L"IOCTL_STORAGE_PREDICT_FAILURE");
}

static void ReadNvme(HANDLE h, Health &out)
{
    const DWORD headerLen = FIELD_OFFSET(STORAGE_PROPERTY_QUERY, AdditionalParameters);
    const DWORD total = headerLen + sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA) + NvmeHealthLogSize;
    std::vector<BYTE> buf(total, 0);
    PSTORAGE_PROPERTY_QUERY query = (PSTORAGE_PROPERTY_QUERY)buf.data();
    PSTORAGE_PROTOCOL_SPECIFIC_DATA proto = (PSTORAGE_PROTOCOL_SPECIFIC_DATA)(buf.data() + headerLen);
    DWORD returned = 0;

    query->PropertyId = StorageDeviceProtocolSpecificProperty;
    query->QueryType = PropertyStandardQuery;
    proto->ProtocolType = ProtocolTypeNvme;
    proto->DataType = NvmeDataTypeLogPage;
    proto->ProtocolDataRequestValue = NvmeLogPageHealth;
    proto->ProtocolDataOffset = sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA);
    proto->ProtocolDataLength = NvmeHealthLogSize;

    if (!DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, buf.data(), total, buf.data(), total, &returned, NULL))
    {
        out.Nvme.Fail(PropertyError(GetLastError()), L"StorageDeviceProtocolSpecificProperty (NVMe log 02h)");
        return;
    }

    const STORAGE_PROTOCOL_DATA_DESCRIPTOR *desc = (const STORAGE_PROTOCOL_DATA_DESCRIPTOR *)buf.data();
    const STORAGE_PROTOCOL_SPECIFIC_DATA &data = desc->ProtocolSpecificData;
    SIZE_T base = FIELD_OFFSET(STORAGE_PROTOCOL_DATA_DESCRIPTOR, ProtocolSpecificData);
    NvmeHealth health = {};

    if (returned < base + sizeof(data) || desc->Version != sizeof(STORAGE_PROTOCOL_DATA_DESCRIPTOR) ||
        base + data.ProtocolDataOffset + data.ProtocolDataLength > returned ||
        !ParseNvmeHealthLog(buf.data() + base + data.ProtocolDataOffset, data.ProtocolDataLength, health))
    {
        out.Nvme.Fail(ERROR_INVALID_DATA, L"StorageDeviceProtocolSpecificProperty (NVMe log 02h)");
        return;
    }
    out.Nvme.Set(health);
}

/* ATA SMART through disk.sys; SMART_RCV_DRIVE_DATA needs a read/write handle (elevated) */
static void ReadAtaSmart(const Disk &disk, Health &out)
{
    const wchar_t *contract = L"SMART_RCV_DRIVE_DATA";
    Handle h(OpenDevice(disk.Id.InterfacePath, GENERIC_READ | GENERIC_WRITE));

    if (!h.Valid())
    {
        out.Smart.Fail(GetLastError(), contract);
        return;
    }

    GETVERSIONINPARAMS ver = {};
    DWORD returned;
    if (!DeviceIoControl(h.Get(), SMART_GET_VERSION, NULL, 0, &ver, sizeof(ver), &returned, NULL))
    {
        out.Smart.Fail(GetLastError(), L"SMART_GET_VERSION");
        return;
    }
    if (!(ver.fCapabilities & CAP_SMART_CMD))
    {
        out.Smart.Fail(ERROR_NOT_SUPPORTED, L"SMART_GET_VERSION");
        return;
    }

    SENDCMDINPARAMS in = {};
    in.irDriveRegs.bFeaturesReg = READ_ATTRIBUTES;
    in.irDriveRegs.bSectorCountReg = 1;
    in.irDriveRegs.bSectorNumberReg = 1;
    in.irDriveRegs.bCylLowReg = SMART_CYL_LOW;
    in.irDriveRegs.bCylHighReg = SMART_CYL_HI;
    in.irDriveRegs.bCommandReg = SMART_CMD;
    in.cBufferSize = READ_ATTRIBUTE_BUFFER_SIZE;

    std::vector<BYTE> attrs(sizeof(SENDCMDOUTPARAMS) + READ_ATTRIBUTE_BUFFER_SIZE, 0);
    if (!DeviceIoControl(h.Get(), SMART_RCV_DRIVE_DATA, &in, sizeof(in) - 1, attrs.data(), (DWORD)attrs.size(), &returned, NULL))
    {
        out.Smart.Fail(GetLastError(), contract);
        return;
    }

    AtaSmart smart = {};
    const SENDCMDOUTPARAMS *res = (const SENDCMDOUTPARAMS *)attrs.data();
    if (!ParseSmartAttributes(res->bBuffer, READ_ATTRIBUTE_BUFFER_SIZE, smart))
    {
        out.Smart.Fail(ERROR_INVALID_DATA, contract);
        return;
    }

    /* RETURN SMART STATUS: the drive answers in the cylinder registers */
    SENDCMDINPARAMS st = in;
    std::vector<BYTE> stOut(sizeof(SENDCMDOUTPARAMS) + sizeof(IDEREGS), 0);
    st.irDriveRegs.bFeaturesReg = RETURN_SMART_STATUS;
    st.cBufferSize = 0;
    if (!DeviceIoControl(h.Get(), SMART_SEND_DRIVE_COMMAND, &st, sizeof(st) - 1, stOut.data(), (DWORD)stOut.size(), &returned, NULL))
    {
        out.Smart.Fail(GetLastError(), L"SMART_SEND_DRIVE_COMMAND (RETURN SMART STATUS)");
        return;
    }
    const IDEREGS *regs = (const IDEREGS *)((const SENDCMDOUTPARAMS *)stOut.data())->bBuffer;
    smart.ThresholdExceeded = regs->bCylLowReg == 0xF4 && regs->bCylHighReg == 0x2C;
    out.Smart.Set(smart);
}

Field<AtaSmart> QueryAtaSmart(const Disk &disk)
{
    Health h;
    ReadAtaSmart(disk, h);
    return h.Smart;
}

HRESULT QueryHealth(const Disk &disk, Health &out)
{
    out = Health();
    if (disk.IsOptical)
        return S_FALSE;

    Handle h(OpenDevice(disk.Id.InterfacePath, 0));
    if (!h.Valid())
        return HRESULT_FROM_WIN32(GetLastError());

    ReadTemperature(h.Get(), out);
    ReadPredictFailure(h.Get(), out);
    if (disk.Bus == BusTypeNvme)
    {
        ReadNvme(h.Get(), out);
        out.Smart.Fail(ERROR_NOT_SUPPORTED, L"SMART_RCV_DRIVE_DATA (not ATA)");
    }
    else
    {
        out.Nvme.Fail(ERROR_NOT_SUPPORTED, L"NVMe (not an NVMe device)");
        if (disk.Bus == BusTypeAta || disk.Bus == BusTypeSata || disk.Bus == BusTypeRAID || disk.Bus == BusTypeScsi)
            ReadAtaSmart(disk, out);
        else
            out.Smart.Fail(ERROR_NOT_SUPPORTED, L"SMART_RCV_DRIVE_DATA");
    }
    return S_OK;
}

} /* namespace orostor */
