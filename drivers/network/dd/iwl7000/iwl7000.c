/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Driver entry and PCIe probe (milestone 1: map BAR0, read the hardware revision)
 * COPYRIGHT:   Copyright 2026 Erlbon
 */

#include <ntddk.h>
#include <ndis.h>

#define NDEBUG
#include <debug.h>

#define IWL_CSR_HW_REV              0x028
#define IWL_CSR_HW_REV_TYPE(Rev)    (((Rev) & 0x000FFF0) >> 4)
#define IWL_CSR_HW_REV_STEP(Rev)    ((Rev) & 0xF)

static NDIS_HANDLE IwlMiniportDriverHandle;

static
NDIS_STATUS
NTAPI
IwlMiniportInitializeEx(
    _In_ NDIS_HANDLE MiniportAdapterHandle,
    _In_ NDIS_HANDLE MiniportDriverContext,
    _In_ PNDIS_MINIPORT_INIT_PARAMETERS InitParameters)
{
    PNDIS_RESOURCE_LIST Resources = InitParameters->AllocatedResources;
    PVOID Registers = NULL;
    ULONG Length = 0;
    ULONG Revision;
    ULONG i;

    UNREFERENCED_PARAMETER(MiniportDriverContext);

    for (i = 0; Resources && i < Resources->Count; i++)
    {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor = &Resources->PartialDescriptors[i];

        if (Descriptor->Type != CmResourceTypeMemory)
            continue;

        Length = Descriptor->u.Memory.Length;
        if (NdisMMapIoSpace(&Registers, MiniportAdapterHandle, Descriptor->u.Memory.Start, Length) !=
            NDIS_STATUS_SUCCESS)
        {
            DPRINT1("IWL7000: cannot map BAR0\n");
            return NDIS_STATUS_RESOURCES;
        }
        break;
    }

    if (!Registers)
    {
        DPRINT1("IWL7000: no memory resource assigned\n");
        return NDIS_STATUS_ADAPTER_NOT_FOUND;
    }

    Revision = READ_REGISTER_ULONG((PULONG)((PUCHAR)Registers + IWL_CSR_HW_REV));
    DPRINT1("IWL7000: HW_REV 0x%08lx, type 0x%03lx, step %lu\n",
            Revision, IWL_CSR_HW_REV_TYPE(Revision), IWL_CSR_HW_REV_STEP(Revision));

    NdisMUnmapIoSpace(MiniportAdapterHandle, Registers, Length);
    return NDIS_STATUS_ADAPTER_NOT_FOUND;
}

static
VOID
NTAPI
IwlMiniportHaltEx(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ NDIS_HALT_ACTION HaltAction)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(HaltAction);
}

static
NDIS_STATUS
NTAPI
IwlMiniportOidRequest(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_OID_REQUEST OidRequest)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(OidRequest);
    return NDIS_STATUS_NOT_SUPPORTED;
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
    PNET_BUFFER_LIST Nbl;

    UNREFERENCED_PARAMETER(PortNumber);

    for (Nbl = NetBufferLists; Nbl; Nbl = NET_BUFFER_LIST_NEXT_NBL(Nbl))
        NET_BUFFER_LIST_STATUS(Nbl) = NDIS_STATUS_FAILURE;
    NdisMSendNetBufferListsComplete(MiniportAdapterContext, NetBufferLists,
                                    (SendFlags & NDIS_SEND_FLAGS_DISPATCH_LEVEL) ?
                                    NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0);
}

static
VOID
NTAPI
IwlMiniportReturnNetBufferLists(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ ULONG ReturnFlags)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(NetBufferLists);
    UNREFERENCED_PARAMETER(ReturnFlags);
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
    Characteristics.UnloadHandler = IwlMiniportUnload;
    Characteristics.PauseHandler = IwlMiniportPauseEx;
    Characteristics.RestartHandler = IwlMiniportRestartEx;
    Characteristics.OidRequestHandler = IwlMiniportOidRequest;
    Characteristics.SendNetBufferListsHandler = IwlMiniportSendNetBufferLists;
    Characteristics.ReturnNetBufferListsHandler = IwlMiniportReturnNetBufferLists;

    return NdisMRegisterMiniportDriver(DriverObject, RegistryPath, NULL, &Characteristics,
                                       &IwlMiniportDriverHandle);
}
