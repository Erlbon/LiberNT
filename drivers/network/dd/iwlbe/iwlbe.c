/*
 * PROJECT:     LiberNT Intel Wi-Fi 7 BE201 miniport
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver entry. Starts the card once, writes down what it answered and stops it again
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "iwlbe.h"

#define IWLBE_FIRMWARE_MAX_SIZE (4 * 1024 * 1024)

static NDIS_HANDLE IwlBeDriverHandle;

static
NTSTATUS
IwlBeReadFile(_In_ PCWSTR FileName, _Outptr_ PUCHAR *Buffer, _Out_ PULONG Length)
{
    FILE_STANDARD_INFORMATION FileInfo;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    UNICODE_STRING Path;
    HANDLE Handle;
    NTSTATUS Status;

    *Buffer = NULL;
    RtlInitUnicodeString(&Path, FileName);
    InitializeObjectAttributes(&Attributes, &Path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateFile(&Handle, GENERIC_READ | SYNCHRONIZE, &Attributes, &IoStatus, NULL,
                          FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ZwQueryInformationFile(Handle, &IoStatus, &FileInfo, sizeof(FileInfo), FileStandardInformation);
    if (NT_SUCCESS(Status) && (FileInfo.EndOfFile.QuadPart <= 0 || FileInfo.EndOfFile.QuadPart > IWLBE_FIRMWARE_MAX_SIZE))
        Status = STATUS_INVALID_IMAGE_FORMAT;
    if (NT_SUCCESS(Status))
    {
        *Length = (ULONG)FileInfo.EndOfFile.QuadPart;
        *Buffer = ExAllocatePoolWithTag(PagedPool, *Length, IWLBE_TAG);
        Status = *Buffer ? ZwReadFile(Handle, NULL, NULL, NULL, &IoStatus, *Buffer, *Length, NULL, NULL)
                         : STATUS_INSUFFICIENT_RESOURCES;
        if (NT_SUCCESS(Status) && IoStatus.Information != *Length)
            Status = STATUS_END_OF_FILE;
    }
    ZwClose(Handle);

    if (!NT_SUCCESS(Status) && *Buffer)
    {
        ExFreePoolWithTag(*Buffer, IWLBE_TAG);
        *Buffer = NULL;
    }
    return Status;
}

static
NDIS_STATUS
IwlBeBringUp(_Inout_ IWLBE_DEVICE *Dev)
{
    IWLBE_FIRMWARE *Firmware = NULL;
    WCHAR FileName[96];
    PUCHAR File = NULL;
    ULONG Length;
    NDIS_STATUS Status;

    Status = IwlBeIdentify(Dev);
    if (Status == NDIS_STATUS_SUCCESS)
    {
        Dev->Step = "reading the firmware file";
        Status = RtlStringCbPrintfW(FileName, sizeof(FileName), L"\\SystemRoot\\system32\\drivers\\intel\\iwlwifi-%S-c107.ucode", Dev->Name);
        if (NT_SUCCESS(Status))
            Status = IwlBeReadFile(FileName, &File, &Length);
    }
    if (Status == NDIS_STATUS_SUCCESS)
    {
        Firmware = ExAllocatePoolWithTag(PagedPool, sizeof(*Firmware), IWLBE_TAG);
        if (!Firmware)
            Status = NDIS_STATUS_RESOURCES;
        else if (!IwlBeParseFirmware(File, Length, Firmware))
            Status = STATUS_INVALID_IMAGE_FORMAT;
        else
            Status = IwlBeStart(Dev, Firmware);
    }

    if (Dev->Owned)
        IwlBeStop(Dev);
    IwlBeFreeDma(Dev);
    if (Firmware)
        ExFreePoolWithTag(Firmware, IWLBE_TAG);
    if (File)
        ExFreePoolWithTag(File, IWLBE_TAG);
    return Status;
}

/*
 * The outcome goes to the debugger and to the value BringUpResult of the device's driver key
 * (HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e972-e325-11ce-bfc1-08002be10318}\NNNN),
 * because a laptop has no serial port to read a log from.
 */
static
VOID
IwlBeReport(_In_ IWLBE_DEVICE *Dev, _In_ NDIS_STATUS Result)
{
    NDIS_CONFIGURATION_PARAMETER Parameter;
    NDIS_CONFIGURATION_OBJECT Object;
    NDIS_HANDLE Configuration;
    NDIS_STRING Keyword;
    NDIS_STATUS Status;
    WCHAR Text[512];

    if (!NT_SUCCESS(RtlStringCbPrintfW(Text, sizeof(Text),
            L"%S %S (0x%08lx); card %S, revision %08lx, radio %08lx, cnv %08lx, crf %08lx, radio switch %S; "
            L"firmware status %04x, sku %08lx %08lx %08lx; address %02x-%02x-%02x-%02x-%02x-%02x; processors %08lx %08lx %08lx %08lx",
            Result == NDIS_STATUS_SUCCESS ? "OK, last step" : "FAILED while", Dev->Step, Result,
            Dev->Name[0] ? Dev->Name : "unknown", Dev->HwRev, Dev->RfId, Dev->CnvId, Dev->CrfId, Dev->RadioAllowed ? "on" : "off",
            Dev->Alive.Status, Dev->Alive.SkuId[0], Dev->Alive.SkuId[1], Dev->Alive.SkuId[2],
            Dev->MacAddress[0], Dev->MacAddress[1], Dev->MacAddress[2], Dev->MacAddress[3], Dev->MacAddress[4], Dev->MacAddress[5],
            Dev->Cpu[0], Dev->Cpu[1], Dev->Cpu[2], Dev->Cpu[3])))
    {
        ASSERT(FALSE);
        return;
    }
    DPRINT1("IWLBE: %ws\n", Text);

    Object.Header.Type = NDIS_OBJECT_TYPE_CONFIGURATION_OBJECT;
    Object.Header.Revision = NDIS_CONFIGURATION_OBJECT_REVISION_1;
    Object.Header.Size = NDIS_SIZEOF_CONFIGURATION_OBJECT_REVISION_1;
    Object.NdisHandle = Dev->AdapterHandle;
    Object.Flags = 0;
    if (NdisOpenConfigurationEx(&Object, &Configuration) != NDIS_STATUS_SUCCESS)
        return;
    RtlInitUnicodeString(&Keyword, L"BringUpResult");
    Parameter.ParameterType = NdisParameterString;
    RtlInitUnicodeString(&Parameter.ParameterData.StringData, Text);
    NdisWriteConfiguration(&Status, Configuration, &Keyword, &Parameter);
    NdisCloseConfiguration(Configuration);
}

/* TODO: scanning and connecting. Until then no adapter is offered, so this always fails after the report. */
static
NDIS_STATUS
NTAPI
IwlBeInitializeEx(
    _In_ NDIS_HANDLE MiniportAdapterHandle,
    _In_ NDIS_HANDLE MiniportDriverContext,
    _In_ PNDIS_MINIPORT_INIT_PARAMETERS InitParameters)
{
    PNDIS_RESOURCE_LIST Resources = InitParameters->AllocatedResources;
    NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES Registration;
    NDIS_SG_DMA_DESCRIPTION DmaDescription;
    PVOID Registers = NULL;
    IWLBE_DEVICE *Dev;
    ULONG i;

    UNREFERENCED_PARAMETER(MiniportDriverContext);

    Dev = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Dev), IWLBE_TAG);
    if (!Dev)
        return NDIS_STATUS_RESOURCES;
    RtlZeroMemory(Dev, sizeof(*Dev));
    Dev->AdapterHandle = MiniportAdapterHandle;

    RtlZeroMemory(&Registration, sizeof(Registration));
    Registration.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;
    Registration.Header.Revision = NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    Registration.Header.Size = NDIS_SIZEOF_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    Registration.MiniportAdapterContext = Dev;
    Registration.AttributeFlags = NDIS_MINIPORT_ATTRIBUTES_HARDWARE_DEVICE | NDIS_MINIPORT_ATTRIBUTES_BUS_MASTER;
    Registration.InterfaceType = NdisInterfacePci;
    if (NdisMSetMiniportAttributes(MiniportAdapterHandle, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&Registration) != NDIS_STATUS_SUCCESS)
        goto Exit;

    RtlZeroMemory(&DmaDescription, sizeof(DmaDescription));
    DmaDescription.Header.Type = NDIS_OBJECT_TYPE_SG_DMA_DESCRIPTION;
    DmaDescription.Header.Revision = NDIS_SG_DMA_DESCRIPTION_REVISION_1;
    DmaDescription.Header.Size = NDIS_SIZEOF_SG_DMA_DESCRIPTION_REVISION_1;
    DmaDescription.Flags = NDIS_SG_DMA_64_BIT_ADDRESS;
    DmaDescription.MaximumPhysicalMapping = PAGE_SIZE;
    if (NdisMRegisterScatterGatherDma(MiniportAdapterHandle, &DmaDescription, &Dev->DmaHandle) != NDIS_STATUS_SUCCESS)
    {
        Dev->DmaHandle = NULL;
        goto Exit;
    }

    for (i = 0; Resources && i < Resources->Count; i++)
    {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor = &Resources->PartialDescriptors[i];

        if (Descriptor->Type != CmResourceTypeMemory || Descriptor->u.Memory.Length < IWLBE_REGISTERS_LENGTH)
            continue;
        if (NdisMMapIoSpace(&Registers, MiniportAdapterHandle, Descriptor->u.Memory.Start, Descriptor->u.Memory.Length) == NDIS_STATUS_SUCCESS)
        {
            Dev->Registers = Registers;
            Dev->RegistersLength = Descriptor->u.Memory.Length;
        }
        break;
    }
    if (Dev->Registers)
        IwlBeReport(Dev, IwlBeBringUp(Dev));
    else
        DPRINT1("IWLBE: the card's registers cannot be mapped\n");

Exit:
    if (Dev->Registers)
        NdisMUnmapIoSpace(MiniportAdapterHandle, Dev->Registers, Dev->RegistersLength);
    if (Dev->DmaHandle)
        NdisMDeregisterScatterGatherDma(Dev->DmaHandle);
    ExFreePoolWithTag(Dev, IWLBE_TAG);
    return NDIS_STATUS_ADAPTER_NOT_FOUND;
}

/* NDIS wants every handler below, but calls none of them for an adapter that never initializes */

static
VOID
NTAPI
IwlBeHaltEx(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ NDIS_HALT_ACTION HaltAction)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(HaltAction);
    ASSERT(FALSE);
}

static
VOID
NTAPI
IwlBeShutdownEx(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ NDIS_SHUTDOWN_ACTION ShutdownAction)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(ShutdownAction);
    ASSERT(FALSE);
}

static
NDIS_STATUS
NTAPI
IwlBePause(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ PNDIS_MINIPORT_PAUSE_PARAMETERS PauseParameters)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(PauseParameters);
    ASSERT(FALSE);
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
IwlBeRestart(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ PNDIS_MINIPORT_RESTART_PARAMETERS RestartParameters)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(RestartParameters);
    ASSERT(FALSE);
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
IwlBeOidRequest(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ PNDIS_OID_REQUEST OidRequest)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(OidRequest);
    ASSERT(FALSE);
    return NDIS_STATUS_NOT_SUPPORTED;
}

static
VOID
NTAPI
IwlBeCancel(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ PVOID Id)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(Id);
    ASSERT(FALSE);
}

static
VOID
NTAPI
IwlBeSend(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG SendFlags)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(NetBufferLists);
    UNREFERENCED_PARAMETER(PortNumber);
    UNREFERENCED_PARAMETER(SendFlags);
    ASSERT(FALSE);
}

static
VOID
NTAPI
IwlBeReturn(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ PNET_BUFFER_LIST NetBufferLists, _In_ ULONG ReturnFlags)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(NetBufferLists);
    UNREFERENCED_PARAMETER(ReturnFlags);
    ASSERT(FALSE);
}

static
VOID
NTAPI
IwlBePnPEvent(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ PNET_DEVICE_PNP_EVENT NetDevicePnPEvent)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(NetDevicePnPEvent);
    ASSERT(FALSE);
}

static
VOID
NTAPI
IwlBeUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    NdisMDeregisterMiniportDriver(IwlBeDriverHandle);
}

NTSTATUS
NTAPI
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS Characteristics;

    RtlZeroMemory(&Characteristics, sizeof(Characteristics));
    Characteristics.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS;
    Characteristics.Header.Revision = NDIS_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    Characteristics.Header.Size = NDIS_SIZEOF_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    Characteristics.MajorNdisVersion = 6;
    Characteristics.MinorNdisVersion = 20;
    Characteristics.MajorDriverVersion = 1;
    Characteristics.InitializeHandlerEx = IwlBeInitializeEx;
    Characteristics.HaltHandlerEx = IwlBeHaltEx;
    Characteristics.UnloadHandler = IwlBeUnload;
    Characteristics.PauseHandler = IwlBePause;
    Characteristics.RestartHandler = IwlBeRestart;
    Characteristics.OidRequestHandler = IwlBeOidRequest;
    Characteristics.SendNetBufferListsHandler = IwlBeSend;
    Characteristics.ReturnNetBufferListsHandler = IwlBeReturn;
    Characteristics.CancelSendHandler = IwlBeCancel;
    Characteristics.DevicePnPEventNotifyHandler = IwlBePnPEvent;
    Characteristics.ShutdownHandlerEx = IwlBeShutdownEx;
    Characteristics.CancelOidRequestHandler = IwlBeCancel;

    return NdisMRegisterMiniportDriver(DriverObject, RegistryPath, NULL, &Characteristics, &IwlBeDriverHandle);
}
