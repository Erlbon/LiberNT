/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Driver entry and PCIe probe (milestone 1: map BAR0, read the hardware revision)
 * COPYRIGHT:   Copyright 2026 Erlbon
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#include "iwl7000.h"

#define IWL_FIRMWARE_PATH_7265D L"\\SystemRoot\\system32\\drivers\\intel\\iwlwifi-7265D-29.ucode"
#define IWL_FIRMWARE_PATH_9260  L"\\SystemRoot\\system32\\drivers\\intel\\iwlwifi-9260-th-b0-jf-b0-46.ucode"
#define IWL_FIRMWARE_MAX_SIZE   (4 * 1024 * 1024)

static NDIS_HANDLE IwlMiniportDriverHandle;

static
NTSTATUS
IwlReadFirmwareFile(_In_ PCWSTR FileName, _Outptr_ PUCHAR *Buffer, _Out_ PULONG Length)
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
    {
        DPRINT1("IWL7000: firmware %ws unavailable 0x%08lx\n", FileName, Status);
        return Status;
    }

    Status = ZwQueryInformationFile(Handle, &IoStatus, &FileInfo, sizeof(FileInfo), FileStandardInformation);
    if (!NT_SUCCESS(Status) || FileInfo.EndOfFile.QuadPart <= 0 || FileInfo.EndOfFile.QuadPart > IWL_FIRMWARE_MAX_SIZE)
    {
        ZwClose(Handle);
        return NT_SUCCESS(Status) ? STATUS_INVALID_IMAGE_FORMAT : Status;
    }

    *Length = (ULONG)FileInfo.EndOfFile.QuadPart;
    *Buffer = ExAllocatePoolWithTag(PagedPool, *Length, IWL_TAG);
    if (!*Buffer)
    {
        ZwClose(Handle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = ZwReadFile(Handle, NULL, NULL, NULL, &IoStatus, *Buffer, *Length, NULL, NULL);
    ZwClose(Handle);
    if (!NT_SUCCESS(Status) || IoStatus.Information != *Length)
    {
        ExFreePoolWithTag(*Buffer, IWL_TAG);
        *Buffer = NULL;
        return NT_SUCCESS(Status) ? STATUS_END_OF_FILE : Status;
    }

    return STATUS_SUCCESS;
}

static
NDIS_STATUS
IwlStep(const CHAR *Name, NDIS_STATUS Status)
{
    DPRINT1("IWL7000: %s: status 0x%08lx\n", Name, Status);
    return Status;
}

/* iwl_run_init_mvm_ucode: INIT image to ALIVE, NVM, antenna and PHY configuration, calibrations */
static
NDIS_STATUS
IwlRunInit(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw)
{
    NDIS_STATUS Status;

    InterlockedExchange(&Dev->InitComplete, 0);

    Status = IwlStep("INIT image", IwlStartFirmware(Dev, &Fw->Images[IwlUcodeInit], Fw->PhyConfig));
    if (Status == NDIS_STATUS_SUCCESS && !Dev->Is9000)
        Status = IwlStep("BT config", IwlSendBtConfig(Dev, Fw));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("NVM", IwlReadNvm(Dev));
    if (Status == NDIS_STATUS_SUCCESS)
    {
        DPRINT1("IWL7000: MAC %02x:%02x:%02x:%02x:%02x:%02x, NVM chains tx 0x%lx rx 0x%lx\n",
                Dev->MacAddress[0], Dev->MacAddress[1], Dev->MacAddress[2],
                Dev->MacAddress[3], Dev->MacAddress[4], Dev->MacAddress[5],
                Dev->NvmValidTxAnt, Dev->NvmValidRxAnt);
        Status = IwlStep("TX antenna", IwlSendTxAntConfig(Dev, Fw));
    }
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("PHY config (INIT)", IwlSendPhyConfig(Dev, Fw, IwlUcodeInit));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("INIT calibrations", IwlWaitInitComplete(Dev));

    IwlStopDevice(Dev);
    return Status;
}

/*
 * iwl_mvm_load_rt_fw, the commands of iwl_mvm_up and those of adding the station interface.
 * TODO: Smart Fifo, LTR and the cTDP power budget, which Linux also sets up for the 9260
 */
static
NDIS_STATUS
IwlRunRegular(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw)
{
    NDIS_STATUS Status;

    Status = IwlStep("REGULAR image", IwlStartFirmware(Dev, &Fw->Images[IwlUcodeRegular], Fw->PhyConfig));
    if (Status == NDIS_STATUS_SUCCESS && Dev->Is9000)
        Status = IwlStep("firmware paging", IwlInitPaging(Dev, &Fw->Images[IwlUcodeRegular]));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("TX antenna", IwlSendTxAntConfig(Dev, Fw));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("PHY DB", IwlPhyDbSend(Dev));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("PHY config (REGULAR)", IwlSendPhyConfig(Dev, Fw, IwlUcodeRegular));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("BT config", IwlSendBtConfig(Dev, Fw));
    if (Status == NDIS_STATUS_SUCCESS && IWL_FW_HAS_BIT(Fw->Capa, IWL_UCODE_TLV_CAPA_SOC_LATENCY_SUPPORT))
        Status = IwlStep("SoC latency", IwlSendSocLatency(Dev));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("DQA enable", IwlSendDqaEnable(Dev));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("aux station", IwlAddAuxSta(Dev, Fw));
    if (Status == NDIS_STATUS_SUCCESS && Dev->Is9000)
        Status = IwlStep("temperature thresholds", IwlSendTempThresholds(Dev));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("device power", IwlSendDevicePower(Dev));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("regulatory (MCC)", IwlInitMcc(Dev));
    if (Status == NDIS_STATUS_SUCCESS && IWL_FW_HAS_BIT(Fw->Capa, IWL_UCODE_TLV_CAPA_UMAC_SCAN))
        Status = IwlStep("scan configuration", IwlSendScanConfig(Dev, Fw));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("MAC context", IwlAddMacContext(Dev));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("MAC power", IwlSendMacPower(Dev));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlStep("beacon filter off", IwlDisableBeaconFilter(Dev, Fw));

    return Status;
}

/* Everything IwlBringUp and the NIC init allocated; safe at any stage, as each free skips what is not there */
static
VOID
IwlReleaseDevice(IWL_DEVICE *Dev)
{
    IwlStopScanThread(Dev);
    if (Dev->RxNblPool)
        NdisFreeNetBufferListPool(Dev->RxNblPool);
    IwlInterruptFree(Dev);
    IwlPhyDbFree(Dev);
    IwlRxFree(Dev);
    IwlTxFree(Dev);
    IwlPagingFree(Dev);
    if (Dev->Fw)
        ExFreePoolWithTag(Dev->Fw, IWL_TAG);
    if (Dev->FwRaw)
        ExFreePoolWithTag(Dev->FwRaw, IWL_TAG);
    if (Dev->Registers)
        NdisMUnmapIoSpace(Dev->AdapterHandle, (PVOID)Dev->Registers, Dev->RegistersLength);
    if (Dev->DmaHandle)
        NdisMDeregisterScatterGatherDma(Dev->DmaHandle);
    NdisFreeSpinLock(&Dev->Lock);
    ExFreePoolWithTag(Dev, IWL_TAG);
}

/*
 * The gate for the stay-loaded mode: the DWORD EnableAdapter in the device's driver key
 * (HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e972-e325-11ce-bfc1-08002be10318}\NNNN).
 * Absent or 0 is the probe boot, 1 keeps the driver loaded.
 */
static
BOOLEAN
IwlReadEnableAdapter(IWL_DEVICE *Dev)
{
    NDIS_CONFIGURATION_OBJECT Object;
    NDIS_HANDLE Configuration;
    PNDIS_CONFIGURATION_PARAMETER Parameter;
    NDIS_STRING Keyword;
    NDIS_STATUS Status;
    BOOLEAN Enabled = FALSE;

    Object.Header.Type = NDIS_OBJECT_TYPE_CONFIGURATION_OBJECT;
    Object.Header.Revision = NDIS_CONFIGURATION_OBJECT_REVISION_1;
    Object.Header.Size = NDIS_SIZEOF_CONFIGURATION_OBJECT_REVISION_1;
    Object.NdisHandle = Dev->AdapterHandle;
    Object.Flags = 0;
    if (NdisOpenConfigurationEx(&Object, &Configuration) != NDIS_STATUS_SUCCESS)
    {
        DPRINT1("IWL7000: cannot open the configuration key, EnableAdapter 0\n");
        return FALSE;
    }

    NdisInitUnicodeString(&Keyword, L"EnableAdapter");
    NdisReadConfiguration(&Status, &Parameter, Configuration, &Keyword, NdisParameterInteger);
    if (Status == NDIS_STATUS_SUCCESS)
        Enabled = Parameter->ParameterData.IntegerData == 1;
    NdisCloseConfiguration(Configuration);

    DPRINT1("IWL7000: EnableAdapter %u (%s)\n", Enabled, Enabled ? "stay loaded" : "probe boot");
    return Enabled;
}

/*
 * The INIT run, then the REGULAR run. A probe boot then scans once and stops the card; a stay-loaded
 * boot leaves the card running if both runs succeeded.
 */
static
NDIS_STATUS
IwlBringUp(IWL_DEVICE *Dev)
{
    NDIS_STATUS Status, InitStatus;
    ULONG Length;

    if (!NT_SUCCESS(IwlReadFirmwareFile(Dev->Is9000 ? IWL_FIRMWARE_PATH_9260 : IWL_FIRMWARE_PATH_7265D, &Dev->FwRaw, &Length)))
        return NDIS_STATUS_FAILURE;

    Dev->Fw = ExAllocatePoolWithTag(PagedPool, sizeof(*Dev->Fw), IWL_TAG);
    if (!Dev->Fw)
        return NDIS_STATUS_RESOURCES;

    if (IwlParseFirmware(Dev->FwRaw, Length, Dev->Fw))
    {
        DPRINT1("IWL7000: firmware file is not a valid TLV ucode\n");
        return NDIS_STATUS_FAILURE;
    }

    Status = IwlInterruptInit(Dev);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    DPRINT1("IWL7000: ucode 0x%08lx\n", Dev->Fw->UcodeVersion);

    /* Unlike Linux, run REGULAR even if INIT failed, so a test boot shows both results */
    InitStatus = IwlRunInit(Dev, Dev->Fw);
    Status = IwlRunRegular(Dev, Dev->Fw);
    if (!Dev->StayLoaded && Status == NDIS_STATUS_SUCCESS)
    {
        IWL_SCAN_PARAMS Wildcard = { 1 };

        IwlStep("scan", IwlScan(Dev, Dev->Fw, &Wildcard));
    }

    if (!Dev->StayLoaded || Status != NDIS_STATUS_SUCCESS || InitStatus != NDIS_STATUS_SUCCESS)
        IwlStopDevice(Dev);

    return Status == NDIS_STATUS_SUCCESS ? InitStatus : Status;
}

static
NDIS_STATUS
NTAPI
IwlMiniportInitializeEx(
    _In_ NDIS_HANDLE MiniportAdapterHandle,
    _In_ NDIS_HANDLE MiniportDriverContext,
    _In_ PNDIS_MINIPORT_INIT_PARAMETERS InitParameters)
{
    PNDIS_RESOURCE_LIST Resources = InitParameters->AllocatedResources;
    IWL_DEVICE *Dev;
    NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES Registration;
    NDIS_SG_DMA_DESCRIPTION DmaDescription;
    PVOID Registers = NULL;
    NET_BUFFER_LIST_POOL_PARAMETERS PoolParameters;
    NDIS_STATUS Status;
    ULONG i;

    UNREFERENCED_PARAMETER(MiniportDriverContext);

    Dev = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Dev), IWL_TAG);
    if (!Dev)
        return NDIS_STATUS_RESOURCES;

    RtlZeroMemory(Dev, sizeof(*Dev));
    Dev->AdapterHandle = MiniportAdapterHandle;
    Dev->RadioOn = TRUE;
    NdisAllocateSpinLock(&Dev->Lock);
    NdisAllocateSpinLock(&Dev->NicLock);
    NdisAllocateSpinLock(&Dev->Tx.BssLock);
    KeInitializeEvent(&Dev->KeyDone, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Dev->ScanEvent, SynchronizationEvent, FALSE);    /* the Rx path sets it for any queued MLME frame, thread or not */
    RtlZeroMemory(&PoolParameters, sizeof(PoolParameters));
    PoolParameters.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    PoolParameters.Header.Revision = NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
    PoolParameters.Header.Size = sizeof(PoolParameters);
    PoolParameters.ProtocolId = NDIS_PROTOCOL_ID_DEFAULT;
    PoolParameters.fAllocateNetBuffer = TRUE;
    PoolParameters.PoolTag = IWL_TAG;
    PoolParameters.ContextSize = IWL_RX_NBL_CONTEXT_SIZE;
    Dev->RxNblPool = NdisAllocateNetBufferListPool(MiniportAdapterHandle, &PoolParameters);
    if (!Dev->RxNblPool)
        goto Fail;

    /* NDIS wants the registration attributes before any resource is used; the shared memory needs a bus master with a DMA handle (as in dc21x4) */
    RtlZeroMemory(&Registration, sizeof(Registration));
    Registration.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;
    Registration.Header.Revision = NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    Registration.Header.Size = NDIS_SIZEOF_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    Registration.MiniportAdapterContext = Dev;
    Registration.AttributeFlags = NDIS_MINIPORT_ATTRIBUTES_HARDWARE_DEVICE | NDIS_MINIPORT_ATTRIBUTES_BUS_MASTER;
    Registration.InterfaceType = NdisInterfacePci;
    if (NdisMSetMiniportAttributes(MiniportAdapterHandle, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&Registration) !=
        NDIS_STATUS_SUCCESS)
    {
        DPRINT1("IWL7000: cannot set the registration attributes\n");
        goto Fail;
    }

    RtlZeroMemory(&DmaDescription, sizeof(DmaDescription));
    DmaDescription.Header.Type = NDIS_OBJECT_TYPE_SG_DMA_DESCRIPTION;
    DmaDescription.Header.Revision = NDIS_SG_DMA_DESCRIPTION_REVISION_1;
    DmaDescription.Header.Size = NDIS_SIZEOF_SG_DMA_DESCRIPTION_REVISION_1;
    DmaDescription.MaximumPhysicalMapping = PAGE_SIZE;
    if (NdisMRegisterScatterGatherDma(MiniportAdapterHandle, &DmaDescription, &Dev->DmaHandle) != NDIS_STATUS_SUCCESS)
    {
        DPRINT1("IWL7000: cannot register DMA\n");
        Dev->DmaHandle = NULL;
        goto Fail;
    }

    for (i = 0; Resources && i < Resources->Count; i++)
    {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor = &Resources->PartialDescriptors[i];

        if (Descriptor->Type != CmResourceTypeMemory)
            continue;

        Dev->RegistersLength = Descriptor->u.Memory.Length;
        if (NdisMMapIoSpace(&Registers, MiniportAdapterHandle, Descriptor->u.Memory.Start, Dev->RegistersLength) !=
            NDIS_STATUS_SUCCESS)
        {
            DPRINT1("IWL7000: cannot map BAR0\n");
            goto Fail;
        }
        break;
    }

    if (!Registers)
    {
        DPRINT1("IWL7000: no memory resource assigned\n");
        goto Fail;
    }

    Dev->Registers = Registers;
    if (IwlIdentify(Dev) != NDIS_STATUS_SUCCESS)
    {
        DPRINT1("IWL7000: this card is not supported\n");
        goto Fail;
    }
    /* TODO: connecting and the data path are not ported to the 9260, so it only gets the probe boot */
    Dev->StayLoaded = !Dev->Is9000 && IwlReadEnableAdapter(Dev);
    Status = IwlBringUp(Dev);
    if (Dev->StayLoaded && Status == NDIS_STATUS_SUCCESS)
    {
        Status = IwlSetGeneralAttributes(Dev);
        if (Status == NDIS_STATUS_SUCCESS)
            Status = IwlStartScanThread(Dev);
        if (Status == NDIS_STATUS_SUCCESS)
        {
            DPRINT1("IWL7000: adapter ready, the driver stays loaded\n");
            return NDIS_STATUS_SUCCESS;
        }

        DPRINT1("IWL7000: cannot finish the adapter setup 0x%08lx\n", Status);
        IwlStopDevice(Dev);
    }

Fail:
    IwlReleaseDevice(Dev);
    return NDIS_STATUS_ADAPTER_NOT_FOUND;
}

static
VOID
NTAPI
IwlMiniportHaltEx(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ NDIS_HALT_ACTION HaltAction)
{
    IWL_DEVICE *Dev = MiniportAdapterContext;

    UNREFERENCED_PARAMETER(HaltAction);

    IwlStopScanThread(Dev);
    IwlStopDevice(Dev);
    while (Dev->RxOutstanding)      /* nwifi still holds indicated frames: their pool and buffers must outlive them */
        NdisMSleep(10000);
    IwlReleaseDevice(Dev);
}

static
VOID
NTAPI
IwlMiniportShutdownEx(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ NDIS_SHUTDOWN_ACTION ShutdownAction)
{
    UNREFERENCED_PARAMETER(ShutdownAction);

    IwlStopDevice(MiniportAdapterContext);
}

static
VOID
NTAPI
IwlMiniportSendNetBufferLists(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG SendFlags)
{
    IWL_DEVICE *Dev = MiniportAdapterContext;
    PNET_BUFFER_LIST Nbl;
    PNET_BUFFER Nb;
    UCHAR Frame[IWL_TX_SLOT_SIZE];

    UNREFERENCED_PARAMETER(PortNumber);

    ASSERT(Dev->AdapterHandle != NULL);

    /* nwifi sends 802.11 frames (EAPOL and data), one buffer per list; IwlTxData refuses what does not fit a Tx slot */
    for (Nbl = NetBufferLists; Nbl; Nbl = NET_BUFFER_LIST_NEXT_NBL(Nbl))
    {
        if (Dev->Removed)
        {
            NET_BUFFER_LIST_STATUS(Nbl) = NDIS_STATUS_NOT_ACCEPTED;
            continue;
        }

        NET_BUFFER_LIST_STATUS(Nbl) = NDIS_STATUS_SUCCESS;
        for (Nb = NET_BUFFER_LIST_FIRST_NB(Nbl); Nb; Nb = NET_BUFFER_NEXT_NB(Nb))
        {
            ULONG Length = NET_BUFFER_DATA_LENGTH(Nb);
            PMDL Mdl = NET_BUFFER_CURRENT_MDL(Nb);
            ULONG Offset = NET_BUFFER_CURRENT_MDL_OFFSET(Nb);
            ULONG Copied = 0;

            if (Length <= sizeof(Frame))
            {
                for (; Mdl && Copied < Length; Mdl = Mdl->Next, Offset = 0)
                {
                    PUCHAR Va = MmGetSystemAddressForMdlSafe(Mdl, LowPagePriority);
                    ULONG Chunk = MmGetMdlByteCount(Mdl) - Offset;

                    if (!Va)
                        break;
                    if (Chunk > Length - Copied)
                        Chunk = Length - Copied;
                    RtlCopyMemory(Frame + Copied, Va + Offset, Chunk);
                    Copied += Chunk;
                }
            }
            NET_BUFFER_LIST_STATUS(Nbl) = Copied == Length && Length ? IwlTxData(Dev, Nbl, Frame, Length) : NDIS_STATUS_INVALID_LENGTH;
            if (NET_BUFFER_LIST_STATUS(Nbl) != NDIS_STATUS_SUCCESS)
                break;
        }
    }
    NdisMSendNetBufferListsComplete(Dev->AdapterHandle, NetBufferLists,
                                    (SendFlags & NDIS_SEND_FLAGS_DISPATCH_LEVEL) ?
                                    NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0);
}

/* IwlMiniportSendNetBufferLists completes every list before it returns, so there is never one to cancel */
static
VOID
NTAPI
IwlMiniportCancelSend(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PVOID CancelId)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(CancelId);
}

static
VOID
NTAPI
IwlMiniportDevicePnPEventNotify(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_DEVICE_PNP_EVENT NetDevicePnPEvent)
{
    IWL_DEVICE *Dev = MiniportAdapterContext;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (NetDevicePnPEvent->DevicePnPEvent == NdisDevicePnPEventSurpriseRemoved)
        Dev->Removed = TRUE;
}

static
VOID
NTAPI
IwlMiniportReturnNetBufferLists(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ ULONG ReturnFlags)
{
    IWL_DEVICE *Dev = MiniportAdapterContext;

    UNREFERENCED_PARAMETER(ReturnFlags);

    while (NetBufferLists)
    {
        PNET_BUFFER_LIST Next = NET_BUFFER_LIST_NEXT_NBL(NetBufferLists);

        IwlFreeRxNbl(Dev, NetBufferLists);
        NetBufferLists = Next;
    }
}

static
NDIS_STATUS
NTAPI
IwlMiniportPauseEx(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_MINIPORT_PAUSE_PARAMETERS PauseParameters)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(PauseParameters);
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
IwlMiniportRestartEx(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_MINIPORT_RESTART_PARAMETERS RestartParameters)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(RestartParameters);
    return NDIS_STATUS_SUCCESS;
}

static
VOID
NTAPI
IwlMiniportUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);

    if (IwlMiniportDriverHandle)
    {
        NdisMDeregisterMiniportDriver(IwlMiniportDriverHandle);
        IwlMiniportDriverHandle = NULL;
    }
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS Characteristics;

    RtlZeroMemory(&Characteristics, sizeof(Characteristics));
    Characteristics.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS;
    Characteristics.Header.Revision = NDIS_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    Characteristics.Header.Size = sizeof(Characteristics);
    Characteristics.MajorNdisVersion = 6;
    Characteristics.MinorNdisVersion = 20;
    Characteristics.MajorDriverVersion = 1;
    Characteristics.MinorDriverVersion = 0;
    Characteristics.InitializeHandlerEx = IwlMiniportInitializeEx;
    Characteristics.HaltHandlerEx = IwlMiniportHaltEx;
    Characteristics.ShutdownHandlerEx = IwlMiniportShutdownEx;
    Characteristics.UnloadHandler = IwlMiniportUnload;
    Characteristics.PauseHandler = IwlMiniportPauseEx;
    Characteristics.RestartHandler = IwlMiniportRestartEx;
    Characteristics.OidRequestHandler = IwlMiniportOidRequest;
    Characteristics.CancelOidRequestHandler = IwlMiniportCancelOidRequest;
    Characteristics.SendNetBufferListsHandler = IwlMiniportSendNetBufferLists;
    Characteristics.ReturnNetBufferListsHandler = IwlMiniportReturnNetBufferLists;
    Characteristics.CancelSendHandler = IwlMiniportCancelSend;
    Characteristics.DevicePnPEventNotifyHandler = IwlMiniportDevicePnPEventNotify;

    return NdisMRegisterMiniportDriver(DriverObject, RegistryPath, NULL, &Characteristics,
                                       &IwlMiniportDriverHandle);
}
