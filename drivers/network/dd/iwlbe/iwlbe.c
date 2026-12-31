/*
 * PROJECT:     LiberNT Intel Wi-Fi 7 BE201 miniport
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver entry and the handlers NDIS calls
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
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlBeConfigure(Dev, Firmware);
    if (Status == NDIS_STATUS_SUCCESS)
        Dev->Step = "running";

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
            L"firmware status %04x, sku %08lx %08lx %08lx, data %lu, last command %04lx, interrupts %ld, country %04x, fast rates %S; address %02x-%02x-%02x-%02x-%02x-%02x; processors %08lx %08lx %08lx %08lx",
            Result == NDIS_STATUS_SUCCESS ? "OK," : "FAILED while", Dev->Step, Result,
            Dev->Name[0] ? Dev->Name : "unknown", Dev->Wlan.HwRev, Dev->RfId, Dev->CnvId, Dev->CrfId, Dev->RadioAllowed ? "on" : "off",
            Dev->Alive.Status, Dev->Alive.SkuId[0], Dev->Alive.SkuId[1], Dev->Alive.SkuId[2],
            Dev->PnvmChunks, Dev->LastCommand, Dev->Interrupts, Dev->Wlan.Mcc, Dev->FastRates ? "on" : "off",
            Dev->Wlan.MacAddress[0], Dev->Wlan.MacAddress[1], Dev->Wlan.MacAddress[2], Dev->Wlan.MacAddress[3], Dev->Wlan.MacAddress[4], Dev->Wlan.MacAddress[5],
            Dev->Cpu[0], Dev->Cpu[1], Dev->Cpu[2], Dev->Cpu[3])))
    {
        ASSERT(FALSE);
        return;
    }
    DPRINT1("IWLBE: %ws\n", Text);

    Object.Header.Type = NDIS_OBJECT_TYPE_CONFIGURATION_OBJECT;
    Object.Header.Revision = NDIS_CONFIGURATION_OBJECT_REVISION_1;
    Object.Header.Size = NDIS_SIZEOF_CONFIGURATION_OBJECT_REVISION_1;
    Object.NdisHandle = Dev->Wlan.AdapterHandle;
    Object.Flags = 0;
    if (NdisOpenConfigurationEx(&Object, &Configuration) != NDIS_STATUS_SUCCESS)
        return;
    RtlInitUnicodeString(&Keyword, L"BringUpResult");
    Parameter.ParameterType = NdisParameterString;
    RtlInitUnicodeString(&Parameter.ParameterData.StringData, Text);
    NdisWriteConfiguration(&Status, Configuration, &Keyword, &Parameter);
    NdisCloseConfiguration(Configuration);
}

/* The FastRates value in the registry: 0 keeps to the legacy rates, to tell whether a fault comes from the newer ones */
static
BOOLEAN
IwlBeReadFastRates(_In_ NDIS_HANDLE AdapterHandle)
{
    NDIS_STRING Keyword = RTL_CONSTANT_STRING(L"FastRates");
    PNDIS_CONFIGURATION_PARAMETER Parameter;
    NDIS_CONFIGURATION_OBJECT Object;
    NDIS_HANDLE Configuration;
    NDIS_STATUS Status;
    BOOLEAN Allowed;

    Object.Header.Type = NDIS_OBJECT_TYPE_CONFIGURATION_OBJECT;
    Object.Header.Revision = NDIS_CONFIGURATION_OBJECT_REVISION_1;
    Object.Header.Size = NDIS_SIZEOF_CONFIGURATION_OBJECT_REVISION_1;
    Object.NdisHandle = AdapterHandle;
    Object.Flags = 0;
    if (NdisOpenConfigurationEx(&Object, &Configuration) != NDIS_STATUS_SUCCESS)
        return TRUE;
    NdisReadConfiguration(&Status, &Parameter, Configuration, &Keyword, NdisParameterInteger);
    Allowed = Status != NDIS_STATUS_SUCCESS || Parameter->ParameterData.IntegerData != 0;
    NdisCloseConfiguration(Configuration);
    return Allowed;
}

/* Everything IwlBeInitializeEx took, also when it did not get all of it. The card is stopped. */
static
VOID
IwlBeRelease(_In_ IWLBE_DEVICE *Dev)
{
    IWL_DEVICE *Wlan = &Dev->Wlan;

    ASSERT(!Dev->Owned);
    ASSERT(!Wlan->ScanThread);
    ASSERT(!Wlan->RxOutstanding);

    /* This also waits for the DPC, which reads the memory freed after it */
    if (Wlan->InterruptHandle)
        NdisMDeregisterInterruptEx(Wlan->InterruptHandle);
    IwlBeFreeDma(Dev);
    IwlBeDropHeldFrames(Dev);
    if (Dev->SessionWork)
        NdisFreeIoWorkItem(Dev->SessionWork);
    if (Wlan->RxNblPool)
        NdisFreeNetBufferListPool(Wlan->RxNblPool);
    if (Wlan->Fw)
        ExFreePoolWithTag(Wlan->Fw, IWLBE_TAG);
    if (Wlan->Registers)
        NdisMUnmapIoSpace(Wlan->AdapterHandle, (PVOID)Wlan->Registers, Wlan->RegistersLength);
    if (Wlan->DmaHandle)
        NdisMDeregisterScatterGatherDma(Wlan->DmaHandle);
    NdisFreeSpinLock(&Wlan->Lock);
    NdisFreeSpinLock(&Wlan->NicLock);
    NdisFreeSpinLock(&Wlan->Tx.BssLock);
    NdisFreeSpinLock(&Dev->TxLock);
    NdisFreeSpinLock(&Dev->SessionLock);
    RtlSecureZeroMemory(Dev, sizeof(*Dev));
    ExFreePoolWithTag(Dev, IWLBE_TAG);
}

static
VOID
NTAPI
IwlBeHaltEx(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ NDIS_HALT_ACTION HaltAction)
{
    IWLBE_DEVICE *Dev = MiniportAdapterContext;

    UNREFERENCED_PARAMETER(HaltAction);

    IwlStopScanThread(&Dev->Wlan);
    IwlBeCloseSessions(Dev);
    if (Dev->Owned)
        IwlBeStop(Dev);
    /* The system still holds frames, whose pool must outlive them */
    while (Dev->Wlan.RxOutstanding)
        NdisMSleep(10000);
    IwlBeRelease(Dev);
}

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
    NET_BUFFER_LIST_POOL_PARAMETERS Pool;
    NDIS_SG_DMA_DESCRIPTION DmaDescription;
    PVOID Registers = NULL;
    IWLBE_DEVICE *Dev;
    IWL_DEVICE *Wlan;
    NDIS_STATUS Status;
    ULONG i;

    UNREFERENCED_PARAMETER(MiniportDriverContext);

    Dev = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Dev), IWLBE_TAG);
    if (!Dev)
        return NDIS_STATUS_RESOURCES;
    RtlZeroMemory(Dev, sizeof(*Dev));
    Wlan = &Dev->Wlan;
    Wlan->AdapterHandle = MiniportAdapterHandle;
    Wlan->RadioOn = TRUE;
    Dev->FastRates = IwlBeReadFastRates(MiniportAdapterHandle);
    NdisAllocateSpinLock(&Wlan->Lock);
    NdisAllocateSpinLock(&Wlan->NicLock);
    NdisAllocateSpinLock(&Wlan->Tx.BssLock);
    NdisAllocateSpinLock(&Dev->TxLock);
    NdisAllocateSpinLock(&Dev->SessionLock);
    KeInitializeEvent(&Wlan->KeyDone, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Wlan->ScanEvent, SynchronizationEvent, FALSE);

    RtlZeroMemory(&Registration, sizeof(Registration));
    Registration.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;
    Registration.Header.Revision = NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    Registration.Header.Size = NDIS_SIZEOF_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    Registration.MiniportAdapterContext = Dev;
    Registration.AttributeFlags = NDIS_MINIPORT_ATTRIBUTES_HARDWARE_DEVICE | NDIS_MINIPORT_ATTRIBUTES_BUS_MASTER;
    Registration.InterfaceType = NdisInterfacePci;
    Status = NdisMSetMiniportAttributes(MiniportAdapterHandle, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&Registration);
    if (Status != NDIS_STATUS_SUCCESS)
        goto Fail;

    RtlZeroMemory(&DmaDescription, sizeof(DmaDescription));
    DmaDescription.Header.Type = NDIS_OBJECT_TYPE_SG_DMA_DESCRIPTION;
    DmaDescription.Header.Revision = NDIS_SG_DMA_DESCRIPTION_REVISION_1;
    DmaDescription.Header.Size = NDIS_SIZEOF_SG_DMA_DESCRIPTION_REVISION_1;
    DmaDescription.Flags = NDIS_SG_DMA_64_BIT_ADDRESS;
    DmaDescription.MaximumPhysicalMapping = PAGE_SIZE;
    Status = NdisMRegisterScatterGatherDma(MiniportAdapterHandle, &DmaDescription, &Wlan->DmaHandle);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        Wlan->DmaHandle = NULL;
        goto Fail;
    }

    for (i = 0; Resources && i < Resources->Count; i++)
    {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor = &Resources->PartialDescriptors[i];

        if (Descriptor->Type != CmResourceTypeMemory || Descriptor->u.Memory.Length < IWLBE_REGISTERS_LENGTH)
            continue;
        if (NdisMMapIoSpace(&Registers, MiniportAdapterHandle, Descriptor->u.Memory.Start, Descriptor->u.Memory.Length) == NDIS_STATUS_SUCCESS)
        {
            Wlan->Registers = Registers;
            Wlan->RegistersLength = Descriptor->u.Memory.Length;
        }
        break;
    }
    if (!Wlan->Registers)
    {
        DPRINT1("IWLBE: the card's registers cannot be mapped\n");
        Status = NDIS_STATUS_RESOURCES;
        goto Fail;
    }

    RtlZeroMemory(&Pool, sizeof(Pool));
    Pool.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Pool.Header.Revision = NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
    Pool.Header.Size = sizeof(Pool);
    Pool.ProtocolId = NDIS_PROTOCOL_ID_DEFAULT;
    Pool.fAllocateNetBuffer = TRUE;
    Pool.PoolTag = IWLBE_TAG;
    Pool.ContextSize = IWL_RX_NBL_CONTEXT_SIZE;
    Wlan->RxNblPool = NdisAllocateNetBufferListPool(MiniportAdapterHandle, &Pool);
    Wlan->Fw = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Wlan->Fw), IWLBE_TAG);
    Dev->SessionWork = NdisAllocateIoWorkItem(MiniportAdapterHandle);
    if (!Wlan->RxNblPool || !Wlan->Fw || !Dev->SessionWork)
    {
        Status = NDIS_STATUS_RESOURCES;
        goto Fail;
    }
    RtlZeroMemory(Wlan->Fw, sizeof(*Wlan->Fw));

    Status = IwlBeRegisterInterrupt(Dev);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        DPRINT1("IWLBE: no interrupt, 0x%08lx\n", Status);
        Wlan->InterruptHandle = NULL;
        goto Fail;
    }

    Status = IwlBeBringUp(Dev);
    IwlBeReport(Dev, Status);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlSetGeneralAttributes(Wlan);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStartScanThread(Wlan);
    if (Status == NDIS_STATUS_SUCCESS)
        return NDIS_STATUS_SUCCESS;

Fail:
    if (Dev->Owned)
        IwlBeStop(Dev);
    IwlBeRelease(Dev);
    return Status;
}

static
VOID
NTAPI
IwlBeShutdownEx(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ NDIS_SHUTDOWN_ACTION ShutdownAction)
{
    IWLBE_DEVICE *Dev = MiniportAdapterContext;

    /* Stopping the card waits, which a bug check does not allow */
    if (ShutdownAction != NdisShutdownBugCheck && Dev->Owned)
        IwlBeStop(Dev);
}

static
NDIS_STATUS
NTAPI
IwlBePause(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ PNDIS_MINIPORT_PAUSE_PARAMETERS PauseParameters)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(PauseParameters);
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
IwlBeRestart(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ PNDIS_MINIPORT_RESTART_PARAMETERS RestartParameters)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(RestartParameters);
    return NDIS_STATUS_SUCCESS;
}

/* iwl7000's answers are right for this card too, but for the name */
static
NDIS_STATUS
NTAPI
IwlBeOidRequest(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ PNDIS_OID_REQUEST OidRequest)
{
    static const CHAR Description[] = "Intel Wi-Fi 7 BE201 (iwlbe)";

    if (OidRequest->RequestType != NdisRequestQueryInformation ||
        OidRequest->DATA.QUERY_INFORMATION.Oid != OID_GEN_VENDOR_DESCRIPTION)
        return IwlMiniportOidRequest(MiniportAdapterContext, OidRequest);

    OidRequest->DATA.QUERY_INFORMATION.BytesNeeded = sizeof(Description);
    if (OidRequest->DATA.QUERY_INFORMATION.InformationBufferLength < sizeof(Description))
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    RtlCopyMemory(OidRequest->DATA.QUERY_INFORMATION.InformationBuffer, Description, sizeof(Description));
    OidRequest->DATA.QUERY_INFORMATION.BytesWritten = sizeof(Description);
    return NDIS_STATUS_SUCCESS;
}

/* A frame is copied and queued before the send handler returns, so there is never one to cancel */
static
VOID
NTAPI
IwlBeCancelSend(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ PVOID CancelId)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(CancelId);
}

static
NDIS_STATUS
IwlBeSendFrame(_In_ IWLBE_DEVICE *Dev, _In_ PNET_BUFFER_LIST List, _In_ PNET_BUFFER Buffer)
{
    ULONG Length = NET_BUFFER_DATA_LENGTH(Buffer), Offset = NET_BUFFER_CURRENT_MDL_OFFSET(Buffer), Copied = 0, Chunk;
    PMDL Mdl = NET_BUFFER_CURRENT_MDL(Buffer);
    UCHAR Frame[IWL_TX_SLOT_SIZE];
    PUCHAR Data;

    if (!Length || Length > sizeof(Frame))
        return NDIS_STATUS_INVALID_LENGTH;
    for (; Mdl && Copied < Length; Mdl = Mdl->Next, Offset = 0)
    {
        Data = MmGetSystemAddressForMdlSafe(Mdl, LowPagePriority);
        if (!Data)
            return NDIS_STATUS_RESOURCES;
        ASSERT(Offset <= MmGetMdlByteCount(Mdl));
        Chunk = min(MmGetMdlByteCount(Mdl) - Offset, Length - Copied);
        RtlCopyMemory(Frame + Copied, Data + Offset, Chunk);
        Copied += Chunk;
    }
    return Copied == Length ? IwlTxData(&Dev->Wlan, List, Frame, Length) : NDIS_STATUS_INVALID_LENGTH;
}

static
VOID
NTAPI
IwlBeSendLists(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG SendFlags)
{
    IWLBE_DEVICE *Dev = MiniportAdapterContext;
    PNET_BUFFER_LIST List;
    PNET_BUFFER Buffer;
    NDIS_STATUS Status;

    UNREFERENCED_PARAMETER(PortNumber);

    for (List = NetBufferLists; List; List = NET_BUFFER_LIST_NEXT_NBL(List))
    {
        Status = NDIS_STATUS_SUCCESS;
        for (Buffer = NET_BUFFER_LIST_FIRST_NB(List); Buffer && Status == NDIS_STATUS_SUCCESS; Buffer = NET_BUFFER_NEXT_NB(Buffer))
            Status = IwlBeSendFrame(Dev, List, Buffer);
        NET_BUFFER_LIST_STATUS(List) = Status;
    }
    NdisMSendNetBufferListsComplete(Dev->Wlan.AdapterHandle, NetBufferLists,
                                    (SendFlags & NDIS_SEND_FLAGS_DISPATCH_LEVEL) ? NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0);
}

static
VOID
NTAPI
IwlBeReturn(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ PNET_BUFFER_LIST NetBufferLists, _In_ ULONG ReturnFlags)
{
    IWLBE_DEVICE *Dev = MiniportAdapterContext;
    PNET_BUFFER_LIST Next;

    UNREFERENCED_PARAMETER(ReturnFlags);

    for (; NetBufferLists; NetBufferLists = Next)
    {
        Next = NET_BUFFER_LIST_NEXT_NBL(NetBufferLists);
        IwlFreeRxNbl(&Dev->Wlan, NetBufferLists);
    }
}

static
VOID
NTAPI
IwlBePnPEvent(_In_ NDIS_HANDLE MiniportAdapterContext, _In_ PNET_DEVICE_PNP_EVENT NetDevicePnPEvent)
{
    if (NetDevicePnPEvent->DevicePnPEvent == NdisDevicePnPEventSurpriseRemoved)
        IwlBeFail(MiniportAdapterContext);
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
    Characteristics.SendNetBufferListsHandler = IwlBeSendLists;
    Characteristics.ReturnNetBufferListsHandler = IwlBeReturn;
    Characteristics.CancelSendHandler = IwlBeCancelSend;
    Characteristics.DevicePnPEventNotifyHandler = IwlBePnPEvent;
    Characteristics.ShutdownHandlerEx = IwlBeShutdownEx;
    Characteristics.CancelOidRequestHandler = IwlMiniportCancelOidRequest;

    return NdisMRegisterMiniportDriver(DriverObject, RegistryPath, NULL, &Characteristics, &IwlBeDriverHandle);
}
