/*
 * PROJECT:     LiberNT AMD display miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Radeon platform provider for the software GPU engine
 * COPYRIGHT:   Copyright 2026 Ahmed Arif <arif193@gmail.com>
 *              Copyright 2026 LiberNT
 */

#include "softgpu.h"
#include "softgpu_2d_core.h"
#include "dcn.h"

#define AMDDCN_TAG 'ncDA'
#define AMDDCN_REGISTERS_SIZE 0x80000
#define AMDDCN_VENDOR 0x1002
#define AMDDCN_EDID_SIZE (2 * EDID_BLOCK_SIZE)
#define AMDDCN_LINK_INTERVAL (-2 * 10000000LL)

#define ACPI_PROVIDER 'ACPI'
#define VFCT_TABLE_ID 0x54434656

/* Layouts from AMD's MIT-licensed atombios.h */
typedef struct _VFCT_HEADER
{
    ULONG Signature;
    ULONG Length;
    UCHAR AcpiFields[28];
    UCHAR TableUuid[16];
    ULONG VbiosImageOffset;
    ULONG Lib1ImageOffset;
    ULONG Reserved[4];
} VFCT_HEADER;

typedef struct _VFCT_IMAGE_HEADER
{
    ULONG PciBus;
    ULONG PciDevice;
    ULONG PciFunction;
    USHORT VendorId;
    USHORT DeviceId;
    USHORT SubsystemVendorId;
    USHORT SubsystemId;
    ULONG Revision;
    ULONG ImageLength;
} VFCT_IMAGE_HEADER;

C_ASSERT(sizeof(VFCT_HEADER) == 0x4C);
C_ASSERT(sizeof(VFCT_IMAGE_HEADER) == 28);

typedef struct _AMDDCN_CONTEXT
{
    PUCHAR Registers;
    PUCHAR Vfct;
    PHYSICAL_ADDRESS FrameBuffer;
    ULONGLONG FrameBufferLength;
    FAST_MUTEX Lock; /* guards Blanked and the display registers once the device has started */
    BOOLEAN Blanked;
    PKTHREAD LinkThread;
    KEVENT StopLinkThread;
    DCN_DEVICE Dcn;
    EDID_MODES Monitor;
    DCN_MODE Modes[SOFTGPU_MAX_DISPLAY_MODES];
} AMDDCN_CONTEXT, *PAMDDCN_CONTEXT;

static
ULONG
AmdDcnReadRegister(
    _In_ PATOM_CONTEXT Atom,
    _In_ ULONG Register)
{
    PAMDDCN_CONTEXT Context = Atom->Owner;

    if (Register >= AMDDCN_REGISTERS_SIZE / sizeof(ULONG))
    {
        Atom->Failed = TRUE;
        return MAXULONG;
    }
    return READ_REGISTER_ULONG((PULONG)Context->Registers + Register);
}

static
VOID
AmdDcnWriteRegister(
    _In_ PATOM_CONTEXT Atom,
    _In_ ULONG Register,
    _In_ ULONG Value)
{
    PAMDDCN_CONTEXT Context = Atom->Owner;

    if (Register >= AMDDCN_REGISTERS_SIZE / sizeof(ULONG))
    {
        Atom->Failed = TRUE;
        return;
    }
    WRITE_REGISTER_ULONG((PULONG)Context->Registers + Register, Value);
}

static
VOID
AmdDcnDelay(
    _In_ PATOM_CONTEXT Atom,
    _In_ ULONG Microseconds)
{
    LARGE_INTEGER Interval;

    UNREFERENCED_PARAMETER(Atom);
    ASSERT(KeGetCurrentIrql() <= APC_LEVEL);

    if (Microseconds < 1000)
    {
        for (; Microseconds > 50; Microseconds -= 50)
            KeStallExecutionProcessor(50);
        KeStallExecutionProcessor(Microseconds);
        return;
    }
    Interval.QuadPart = -10LL * Microseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static
ULONGLONG
AmdDcnQueryTime(
    _In_ PVOID Owner)
{
    LARGE_INTEGER Frequency;
    LARGE_INTEGER Counter = KeQueryPerformanceCounter(&Frequency);

    UNREFERENCED_PARAMETER(Owner);
    return Counter.QuadPart / Frequency.QuadPart * 1000000 +
           Counter.QuadPart % Frequency.QuadPart * 1000000 / Frequency.QuadPart;
}

static
NTSTATUS
AmdDcnFindResources(
    _In_ PDXGK_INTERFACE DxgkInterface,
    _Inout_ PAMDDCN_CONTEXT Context,
    _Out_ PPHYSICAL_ADDRESS Registers)
{
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor;
    PCM_FULL_RESOURCE_DESCRIPTOR Full;
    DXGK_DEVICE_INFO DeviceInfo;
    ULONG FullIndex;
    ULONG Index;

    Registers->QuadPart = 0;
    RtlZeroMemory(&DeviceInfo, sizeof(DeviceInfo));
    if (DxgkInterface->DxgkCbGetDeviceInformation == NULL ||
        !NT_SUCCESS(DxgkInterface->DxgkCbGetDeviceInformation(DxgkInterface->DeviceHandle, &DeviceInfo)) ||
        DeviceInfo.TranslatedResourceList == NULL)
    {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    /* The register BAR is the one of 512 KB; the frame buffer is the largest */
    Full = DeviceInfo.TranslatedResourceList->List;
    for (FullIndex = 0; FullIndex < DeviceInfo.TranslatedResourceList->Count; FullIndex++)
    {
        for (Index = 0; Index < Full->PartialResourceList.Count; Index++)
        {
            Descriptor = &Full->PartialResourceList.PartialDescriptors[Index];
            if (Descriptor->Type != CmResourceTypeMemory)
                continue;

            if (Descriptor->u.Memory.Length == AMDDCN_REGISTERS_SIZE)
            {
                *Registers = Descriptor->u.Memory.Start;
            }
            else if (Descriptor->u.Memory.Length > Context->FrameBufferLength)
            {
                Context->FrameBuffer = Descriptor->u.Memory.Start;
                Context->FrameBufferLength = Descriptor->u.Memory.Length;
            }
        }
        Full = (PCM_FULL_RESOURCE_DESCRIPTOR)&Full->PartialResourceList.PartialDescriptors[Full->PartialResourceList.Count];
    }

    if (Registers->QuadPart == 0 || Context->FrameBufferLength <= AMDDCN_REGISTERS_SIZE)
    {
        DbgPrint("AMDDCN: no frame buffer or register BAR\n");
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
AmdDcnLoadBios(
    _Inout_ PAMDDCN_CONTEXT Context)
{
    const VFCT_IMAGE_HEADER *Image;
    const VFCT_HEADER *Header;
    ULONG Size = 0;
    ULONG Offset;
    NTSTATUS Status;

    Status = ExGetSystemFirmwareTable(ACPI_PROVIDER, VFCT_TABLE_ID, NULL, 0, &Size);
    if (Status != STATUS_BUFFER_TOO_SMALL || Size < sizeof(*Header))
    {
        DbgPrint("AMDDCN: the firmware publishes no video BIOS: 0x%08lX\n", Status);
        return STATUS_NOT_SUPPORTED;
    }

    Context->Vfct = ExAllocatePoolZero(NonPagedPoolNx, Size, AMDDCN_TAG);
    if (Context->Vfct == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = ExGetSystemFirmwareTable(ACPI_PROVIDER, VFCT_TABLE_ID, Context->Vfct, Size, &Size);
    if (!NT_SUCCESS(Status))
        return Status;

    Header = (const VFCT_HEADER *)Context->Vfct;
    Offset = Header->VbiosImageOffset;
    while (Offset <= Size && Size - Offset >= sizeof(*Image))
    {
        Image = (const VFCT_IMAGE_HEADER *)(Context->Vfct + Offset);
        Offset += sizeof(*Image);
        if (Image->ImageLength == 0 || Image->ImageLength > Size - Offset)
            break;
        /* TODO: match the PCI location too, for a PC with two such cards */
        if (Image->VendorId == AMDDCN_VENDOR &&
            AtomInitialize(&Context->Dcn.Atom, Context->Vfct + Offset, Image->ImageLength))
        {
            return STATUS_SUCCESS;
        }
        Offset += Image->ImageLength;
    }

    DbgPrint("AMDDCN: the firmware's table holds no usable video BIOS\n");
    return STATUS_NOT_SUPPORTED;
}

static
VOID
AmdDcnRelease(
    _In_ PAMDDCN_CONTEXT Context)
{
    if (Context->Registers != NULL)
        MmUnmapIoSpace(Context->Registers, AMDDCN_REGISTERS_SIZE);
    if (Context->Vfct != NULL)
        ExFreePoolWithTag(Context->Vfct, AMDDCN_TAG);
    ExFreePoolWithTag(Context, AMDDCN_TAG);
}

static
NTSTATUS
AmdDcnOpen(
    _In_ PDXGK_INTERFACE DxgkInterface,
    _Out_ PAMDDCN_CONTEXT *Opened)
{
    PHYSICAL_ADDRESS Registers;
    PAMDDCN_CONTEXT Context;
    NTSTATUS Status;

    *Opened = NULL;
    Context = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Context), AMDDCN_TAG);
    if (Context == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    ExInitializeFastMutex(&Context->Lock);
    KeInitializeEvent(&Context->StopLinkThread, NotificationEvent, FALSE);

    Status = AmdDcnFindResources(DxgkInterface, Context, &Registers);
    if (NT_SUCCESS(Status))
        Status = AmdDcnLoadBios(Context);
    if (NT_SUCCESS(Status))
    {
        Context->Registers = MmMapIoSpace(Registers, AMDDCN_REGISTERS_SIZE, MmNonCached);
        if (Context->Registers == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (NT_SUCCESS(Status))
    {
        Context->Dcn.Atom.ReadRegister = AmdDcnReadRegister;
        Context->Dcn.Atom.WriteRegister = AmdDcnWriteRegister;
        Context->Dcn.Atom.Delay = AmdDcnDelay;
        Context->Dcn.Atom.Owner = Context;
        Context->Dcn.QueryTime = AmdDcnQueryTime;
        Status = DcnOpen(&Context->Dcn);
        DbgPrint("AMDDCN: display engine: 0x%08lX\n", Status);
    }
    if (NT_SUCCESS(Status) && Context->Dcn.SurfaceOffset >= Context->FrameBufferLength)
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    if (!NT_SUCCESS(Status))
    {
        AmdDcnRelease(Context);
        return Status;
    }

    DbgPrint("AMDDCN: pipe %lu, encoder %lu, connector 0x%04lX, %lux%lu at %lu kHz, clocks %lu/%lu/%lu/%lu kHz\n",
             Context->Dcn.Pipe, Context->Dcn.Encoder, Context->Dcn.ConnectorObject,
             Context->Dcn.Firmware.Width, Context->Dcn.Firmware.Height, Context->Dcn.Firmware.PixelClock,
             Context->Dcn.ReferenceClock, Context->Dcn.DisplayClock, Context->Dcn.PipeClock, Context->Dcn.FabricClock);
    *Opened = Context;
    return STATUS_SUCCESS;
}

static
BOOLEAN
AmdDcnIsFirmwareMode(
    _In_ PAMDDCN_CONTEXT Context,
    _In_ const DISPLAY_TIMING *Timing)
{
    const DCN_MODE *Firmware = &Context->Dcn.Firmware;
    ULONG Difference = max(Timing->PixelClock, Firmware->PixelClock) - min(Timing->PixelClock, Firmware->PixelClock);

    return Timing->HActive == Firmware->Width && Timing->VActive == Firmware->Height &&
           Timing->HTotal == DcnModeTotalWidth(Firmware) && Timing->VTotal == DcnModeTotalHeight(Firmware) &&
           Difference <= Timing->PixelClock / 200;
}

/* Keeps the values of the firmware's own mode in the log next to the ones worked out for it */
static
VOID
AmdDcnLogDifferences(
    _In_ PAMDDCN_CONTEXT Context,
    _In_ const DCN_MODE *Computed)
{
    const DCN_MODE *Firmware = &Context->Dcn.Firmware;
    ULONG Index;

    for (Index = 0; Index < DCN_MODE_REGISTERS; Index++)
    {
        if (Computed->Values[Index] != Firmware->Values[Index])
        {
            DbgPrint("AMDDCN: register 0x%05lX: firmware 0x%08lX, worked out 0x%08lX\n",
                     DcnModeRegister(&Context->Dcn, Index), Firmware->Values[Index], Computed->Values[Index]);
        }
    }
}

static
VOID
AmdDcnAddMode(
    _In_ PAMDDCN_CONTEXT Context,
    _Inout_ PSOFTGPU_PLATFORM_CONFIG Config,
    _In_ const DCN_MODE *Mode,
    _In_ ULONG Refresh)
{
    ULONG Pitch = DcnModePitch(Mode) * SOFTGPU_DISPLAY_BYTES_PER_PIXEL;
    SOFTGPU_DISPLAY_MODE *Entry;
    SIZE_T SlabSize;
    ULONG Index;

    if (Pitch > SOFTGPU_MAX_DISPLAY_PITCH || (ULONGLONG)Pitch * Mode->Height > Config->ScanoutSize ||
        !NT_SUCCESS(SoftGpu2dComputeAllocationSlabSize(Mode->Width, Mode->Height, SOFTGPU_2D_WORKING_SURFACE_COUNT,
                                                       MAXULONG_PTR, &SlabSize)))
    {
        return;
    }

    for (Index = 0; Index < Config->ModeCount; Index++)
    {
        if (Config->Modes[Index].Width == Mode->Width && Config->Modes[Index].Height == Mode->Height)
            break;
    }
    if (Index == SOFTGPU_MAX_DISPLAY_MODES || (Index < Config->ModeCount && Config->Modes[Index].Refresh >= Refresh))
        return;

    Entry = &Config->Modes[Index];
    Entry->Width = Mode->Width;
    Entry->Height = Mode->Height;
    Entry->Pitch = Pitch;
    Entry->Refresh = Refresh;
    Entry->PlatformMode = Index;
    Entry->AllocationSlabSize = min(SlabSize, SOFTGPU_MAX_ALLOCATION_SLAB_SIZE);
    Context->Modes[Index] = *Mode;
    Config->ModeCount = max(Config->ModeCount, Index + 1);
}

/* Fills in one mode per size, each at the highest refresh rate that monitor and card allow */
static
VOID
AmdDcnListModes(
    _In_ PAMDDCN_CONTEXT Context,
    _Inout_ PSOFTGPU_PLATFORM_CONFIG Config)
{
    const DCN_MODE *Firmware = &Context->Dcn.Firmware;
    const DISPLAY_TIMING *Timing;
    DCN_MODE Mode;
    ULONG Index;

    for (Index = 0; Index < Context->Monitor.Count; Index++)
    {
        Timing = &Context->Monitor.Timings[Index];
        if (Timing->HActive < 640 || Timing->VActive < 480 ||
            !DcnComputeMode(&Context->Dcn, Timing, &Context->Monitor, &Mode))
        {
            continue;
        }
        if (AmdDcnIsFirmwareMode(Context, Timing))
        {
            AmdDcnLogDifferences(Context, &Mode);
            Mode = *Firmware;
        }
        AmdDcnAddMode(Context, Config, &Mode, DisplayTimingRefresh(Timing));
    }

    for (Index = 0; Index < Config->ModeCount; Index++)
    {
        if (Config->Modes[Index].Width == Firmware->Width && Config->Modes[Index].Height == Firmware->Height)
            return;
    }
    if (Config->ModeCount == SOFTGPU_MAX_DISPLAY_MODES)
        Config->ModeCount--;
    AmdDcnAddMode(Context, Config, Firmware, SOFTGPU_DEFAULT_REFRESH);
}

static
NTSTATUS
AmdDcnSetMode(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const SOFTGPU_DISPLAY_MODE *Mode)
{
    PAMDDCN_CONTEXT Context;
    NTSTATUS Status;

    PAGED_CODE();

    if (Device == NULL || Device->PlatformContext == NULL || Mode == NULL)
        return STATUS_INVALID_PARAMETER;

    Context = Device->PlatformContext;
    ASSERT(Mode->PlatformMode < SOFTGPU_MAX_DISPLAY_MODES);
    ASSERT(Context->Modes[Mode->PlatformMode].Width == Mode->Width);
    ASSERT(Context->Modes[Mode->PlatformMode].Height == Mode->Height);

    ExAcquireFastMutex(&Context->Lock);
    Status = DcnSetMode(&Context->Dcn, &Context->Modes[Mode->PlatformMode]);
    if (Context->Blanked)
        DcnSetBlank(&Context->Dcn, TRUE);
    ExReleaseFastMutex(&Context->Lock);
    DbgPrint("AMDDCN: %lux%lu at %lu mHz: 0x%08lX\n", Mode->Width, Mode->Height, Mode->Refresh, Status);
    return Status;
}

/* TODO: use the hot plug interrupt instead of looking every two seconds */
static KSTART_ROUTINE AmdDcnWatchLink;

static
VOID
NTAPI
AmdDcnWatchLink(
    _In_ PVOID StartContext)
{
    PAMDDCN_CONTEXT Context = StartContext;
    LARGE_INTEGER Interval;

    Interval.QuadPart = AMDDCN_LINK_INTERVAL;
    while (KeWaitForSingleObject(&Context->StopLinkThread, Executive, KernelMode, FALSE, &Interval) == STATUS_TIMEOUT)
    {
        ExAcquireFastMutex(&Context->Lock);
        if (DcnRestoreLink(&Context->Dcn) && Context->Blanked)
            DcnSetBlank(&Context->Dcn, TRUE);
        ExReleaseFastMutex(&Context->Lock);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
VOID
AmdDcnStartLinkThread(
    _Inout_ PAMDDCN_CONTEXT Context)
{
    HANDLE Handle;
    NTSTATUS Status;

    ASSERT(Context->LinkThread == NULL);
    Status = PsCreateSystemThread(&Handle, THREAD_ALL_ACCESS, NULL, NULL, NULL, AmdDcnWatchLink, Context);
    if (!NT_SUCCESS(Status))
    {
        DbgPrint("AMDDCN: a monitor that is switched off will stay dark: 0x%08lX\n", Status);
        return;
    }
    Status = ObReferenceObjectByHandle(Handle, THREAD_ALL_ACCESS, *PsThreadType, KernelMode,
                                       (PVOID *)&Context->LinkThread, NULL);
    ASSERT(NT_SUCCESS(Status));
    ZwClose(Handle);
}

NTSTATUS
SoftGpuPlatformValidatePdo(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    return PhysicalDeviceObject != NULL ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS
SoftGpuPlatformQueryStart(
    _In_ PSOFTGPU_DEVICE Device,
    _In_ PDXGK_INTERFACE DxgkInterface,
    _Out_ PSOFTGPU_PLATFORM_CONFIG Config)
{
    UCHAR Edid[AMDDCN_EDID_SIZE];
    PAMDDCN_CONTEXT Context;
    ULONG EdidSize;
    ULONG Index;
    NTSTATUS Status;

    PAGED_CODE();

    if (Device == NULL || DxgkInterface == NULL || Config == NULL)
        return STATUS_INVALID_PARAMETER;
    ASSERT(Device->PlatformContext == NULL);

    RtlZeroMemory(Config, sizeof(*Config));
    Status = AmdDcnOpen(DxgkInterface, &Context);
    if (!NT_SUCCESS(Status))
        return Status;
    Device->PlatformContext = Context;

    Config->Format = D3DDDIFMT_X8R8G8B8;
    Config->ScanoutPhysicalAddress.QuadPart = Context->FrameBuffer.QuadPart + Context->Dcn.SurfaceOffset;
    Config->ScanoutSize = min(Context->FrameBufferLength - Context->Dcn.SurfaceOffset, SOFTGPU_MAX_SURFACE_SIZE);
    Config->SetMode = AmdDcnSetMode;

    EdidSize = DcnReadEdid(&Context->Dcn, Edid, sizeof(Edid));
    if (EdidParse(Edid, EdidSize, &Context->Monitor))
    {
        RtlCopyMemory(Config->Edid, Edid, SOFTGPU_EDID_SIZE);
        Config->EdidLength = SOFTGPU_EDID_SIZE;
    }
    DbgPrint("AMDDCN: %lu bytes of EDID, %lu timings, prefers %lux%lu, up to %lu kHz%s\n",
             EdidSize, Context->Monitor.Count, Context->Monitor.PreferredWidth, Context->Monitor.PreferredHeight,
             Context->Monitor.MaxPixelClock, Context->Monitor.Hdmi ? ", HDMI" : "");

    AmdDcnListModes(Context, Config);
    for (Index = 0; Index < Config->ModeCount; Index++)
    {
        if (Config->Modes[Index].Width == Context->Monitor.PreferredWidth &&
            Config->Modes[Index].Height == Context->Monitor.PreferredHeight)
        {
            break;
        }
    }
    if (Index == Config->ModeCount || !NT_SUCCESS(AmdDcnSetMode(Device, &Config->Modes[Index])))
    {
        /* Stay on what the firmware lit, and offer nothing else when a mode change went wrong */
        if (Index != Config->ModeCount)
            Config->ModeCount = 0;
        for (Index = 0; Index < Config->ModeCount; Index++)
        {
            if (RtlEqualMemory(&Context->Modes[Index], &Context->Dcn.Firmware, sizeof(DCN_MODE)))
                break;
        }
        if (Index == Config->ModeCount)
        {
            Config->ModeCount = 0;
            Index = 0;
            AmdDcnAddMode(Context, Config, &Context->Dcn.Firmware, SOFTGPU_DEFAULT_REFRESH);
        }
        if (Config->ModeCount == 0)
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        Status = AmdDcnSetMode(Device, &Config->Modes[Index]);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Context->Dcn.DisplayPort)
    {
        DbgPrint("AMDDCN: DisplayPort, %lu lanes at %lu * 270 Mbit/s, up to %lu kHz\n",
                 Context->Dcn.Lanes, Context->Dcn.LinkRate, Context->Dcn.MaxLinkPixelClock);
        AmdDcnStartLinkThread(Context);
    }

    Config->CurrentMode = Index;
    Config->Width = Config->Modes[Index].Width;
    Config->Height = Config->Modes[Index].Height;
    Config->ScanoutPitch = Config->Modes[Index].Pitch;
    Config->MinimumAllocationSlabSize = Config->Modes[Index].AllocationSlabSize;
    return STATUS_SUCCESS;
}

ULONG
SoftGpuPlatformDmaBufferPrivateDataSize(VOID)
{
    return 0;
}

ULONG
SoftGpuPlatformDmaBufferSegmentSet(VOID)
{
    return 0;
}

NTSTATUS
SoftGpuPlatformStartScanout(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    UNREFERENCED_PARAMETER(Device);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
SoftGpuPlatformStopScanout(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PAMDDCN_CONTEXT Context;
    NTSTATUS Status;

    if (Device == NULL || Device->PlatformContext == NULL)
        return STATUS_SUCCESS;

    Context = Device->PlatformContext;
    Device->PlatformContext = NULL;

    if (Context->LinkThread != NULL)
    {
        KeSetEvent(&Context->StopLinkThread, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Context->LinkThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Context->LinkThread);
    }

    /* The basic display driver takes over the picture as the firmware left it */
    Status = DcnSetMode(&Context->Dcn, &Context->Dcn.Firmware);
    if (NT_SUCCESS(Status))
        DcnSetBlank(&Context->Dcn, FALSE);
    else
        DbgPrint("AMDDCN: the firmware's mode did not come back: 0x%08lX\n", Status);
    AmdDcnRelease(Context);
    return STATUS_SUCCESS;
}

NTSTATUS
SoftGpuPlatformSetPrimary(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ PHYSICAL_ADDRESS PrimaryAddress,
    _In_ ULONG Pitch,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ BOOLEAN Visible)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(PrimaryAddress);
    UNREFERENCED_PARAMETER(Pitch);
    UNREFERENCED_PARAMETER(Width);
    UNREFERENCED_PARAMETER(Height);
    UNREFERENCED_PARAMETER(Visible);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
SoftGpuPlatformPresentDisplayOnly(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const DXGKARG_PRESENT_DISPLAYONLY *PresentDisplayOnly)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(PresentDisplayOnly);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
SoftGpuPlatformUpdatePointer(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    UNREFERENCED_PARAMETER(Device);
    return STATUS_NOT_SUPPORTED;
}

VOID
SoftGpuPlatformScanoutWritten(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const RECT *Rect)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Rect);
}

VOID
SoftGpuPlatformFillNodeMetadata(
    _In_ ULONG NodeOrdinal,
    _Out_ DXGKARG_GETNODEMETADATA *GetNodeMetadata)
{
    static const WCHAR FriendlyName[] = L"3D";

    UNREFERENCED_PARAMETER(NodeOrdinal);
    GetNodeMetadata->EngineType = DXGK_ENGINE_TYPE_3D;
    RtlCopyMemory(GetNodeMetadata->FriendlyName, FriendlyName, sizeof(FriendlyName));
}

VOID
SoftGpuPlatformInitializeTiming(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    if (Device != NULL)
        InterlockedExchange(&Device->ScanoutVBlankAvailable, 0);
}

BOOLEAN
SoftGpuPlatformWaitForVerticalBlank(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    UNREFERENCED_PARAMETER(Device);
    return FALSE;
}

NTSTATUS
SoftGpuPlatformQueryScanLine(
    _In_ PSOFTGPU_DEVICE Device,
    _Inout_ PDXGKARG_GETSCANLINE GetScanLine)
{
    if (Device == NULL || GetScanLine == NULL || GetScanLine->VidPnTargetId != 0)
        return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_SUPPORTED;
}

MEMORY_CACHING_TYPE
SoftGpuPlatformSegmentCacheType(VOID)
{
    return MmCached;
}

NTSTATUS
SoftGpuPlatformSetDisplayPower(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ BOOLEAN On)
{
    PAMDDCN_CONTEXT Context;

    if (Device == NULL || Device->PlatformContext == NULL)
        return STATUS_NOT_SUPPORTED;

    /* TODO: switch the transmitter off, so that the monitor goes to sleep */
    Context = Device->PlatformContext;
    ExAcquireFastMutex(&Context->Lock);
    Context->Blanked = !On;
    DcnSetBlank(&Context->Dcn, Context->Blanked);
    ExReleaseFastMutex(&Context->Lock);
    return STATUS_SUCCESS;
}

NTSTATUS
SoftGpuPlatformQueryDescriptor(
    _In_ PSOFTGPU_DEVICE Device,
    _Inout_ PDXGK_DEVICE_DESCRIPTOR DeviceDescriptor)
{
    ULONG Length;

    if (Device->EdidLength == 0)
        return STATUS_MONITOR_NO_DESCRIPTOR;
    if (DeviceDescriptor->DescriptorOffset >= Device->EdidLength)
        return STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA;
    if (DeviceDescriptor->DescriptorBuffer == NULL)
        return STATUS_INVALID_PARAMETER;

    Length = min(DeviceDescriptor->DescriptorLength, Device->EdidLength - DeviceDescriptor->DescriptorOffset);
    RtlCopyMemory(DeviceDescriptor->DescriptorBuffer, Device->Edid + DeviceDescriptor->DescriptorOffset, Length);
    DeviceDescriptor->DescriptorLength = Length;
    return STATUS_SUCCESS;
}
