/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The software GPU engine reports and paces each display mode at the mode's own refresh rate
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>

static ULONGLONG InterruptTime = 5000000;
#undef KeQueryInterruptTime
#define KeQueryInterruptTime() InterruptTime

#include "sdk/lib/drivers/softgpu/vidpn.c"
#include "sdk/lib/drivers/softgpu/dma.c"
#include <hostrt.h>

static SOFTGPU_DEVICE Device;
static D3DKMDT_VIDPN_TARGET_MODE Offered[4];
static ULONG Count, Cancelled;
static LONGLONG Period;

static NTSTATUS APIENTRY
AcquirePinned(CONST D3DKMDT_HVIDPNTARGETMODESET Set, CONST D3DKMDT_VIDPN_TARGET_MODE **Mode)
{
    *Mode = NULL;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
CreateMode(CONST D3DKMDT_HVIDPNTARGETMODESET Set, D3DKMDT_VIDPN_TARGET_MODE **Mode)
{
    *Mode = &Offered[Count];
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
AddMode(D3DKMDT_HVIDPNTARGETMODESET Set, D3DKMDT_VIDPN_TARGET_MODE *Mode)
{
    HOST_CHECK(Mode == &Offered[Count]);
    Count++;
    return STATUS_SUCCESS;
}

static CONST DXGK_VIDPNTARGETMODESET_INTERFACE Modes =
{
    .pfnAcquirePinnedModeInfo = AcquirePinned,
    .pfnCreateNewModeInfo = CreateMode,
    .pfnAddMode = AddMode,
};

static NTSTATUS APIENTRY
AcquireSet(CONST D3DKMDT_HVIDPN VidPn, CONST D3DDDI_VIDEO_PRESENT_TARGET_ID Target, D3DKMDT_HVIDPNTARGETMODESET *Set,
           CONST DXGK_VIDPNTARGETMODESET_INTERFACE **Interface)
{
    *Interface = &Modes;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
ReleaseSet(CONST D3DKMDT_HVIDPN VidPn, CONST D3DKMDT_HVIDPNTARGETMODESET Set)
{
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
AssignSet(D3DKMDT_HVIDPN VidPn, CONST D3DDDI_VIDEO_PRESENT_TARGET_ID Target, CONST D3DKMDT_HVIDPNTARGETMODESET Set)
{
    return STATUS_SUCCESS;
}

static CONST DXGK_VIDPN_INTERFACE VidPn =
{
    .pfnAcquireTargetModeSet = AcquireSet,
    .pfnCreateNewTargetModeSet = AcquireSet,
    .pfnReleaseTargetModeSet = ReleaseSet,
    .pfnAssignTargetModeSet = AssignSet,
};

BOOLEAN NTAPI
ExSetTimer(PEX_TIMER Timer, LONGLONG DueTime, LONGLONG Repeat, PEXT_SET_PARAMETERS Parameters)
{
    HOST_CHECK(HostIrql == DISPATCH_LEVEL);
    HOST_CHECK(DueTime < 0 && -DueTime <= Repeat);
    Period = Repeat;
    return FALSE;
}

BOOLEAN NTAPI
ExCancelTimer(PEX_TIMER Timer, PEXT_CANCEL_PARAMETERS Parameters)
{
    Cancelled++;
    return TRUE;
}

static NTSTATUS
SetMode(PSOFTGPU_DEVICE Display, CONST SOFTGPU_DISPLAY_MODE *Mode)
{
    return STATUS_SUCCESS;
}

static VOID
Offer(ULONG Index, ULONG Numerator, ULONG Denominator, SIZE_T PixelRate)
{
    CONST D3DKMDT_VIDEO_SIGNAL_INFO *Signal = &Offered[Index].VideoSignalInfo;

    HOST_CHECK(Signal->VSyncFreq.Numerator == Numerator && Signal->VSyncFreq.Denominator == Denominator);
    HOST_CHECK(Signal->HSyncFreq.Numerator == Numerator * Signal->ActiveSize.cy);
    HOST_CHECK(Signal->HSyncFreq.Denominator == Denominator);
    HOST_CHECK(Signal->PixelRate == PixelRate);
}

int main(void)
{
    static CONST SOFTGPU_DISPLAY_MODE List[] =
    {
        { 1920, 1080, 7680, 0 },
        { 2560, 1440, 10240, 144000 },
        { 1280, 720, 5120, 59940 },
    };

    Device.Magic = SOFTGPU_DEVICE_MAGIC;
    Device.ModeCount = RTL_NUMBER_OF(List);
    RtlCopyMemory(Device.Modes, List, sizeof(List));
    Device.PlatformSetMode = SetMode;
    Device.VsyncTimerInitialized = TRUE;
    Device.VsyncEnabled = 1;
    KeInitializeMutex(&Device.ScanoutMutex, 0);
    KeInitializeSpinLock(&Device.ScanoutLock);
    KeInitializeSpinLock(&Device.FenceLock);

    HOST_CHECK(SoftGpuUpdateTargetModeSet(&Device, NULL, &VidPn, 0, 0, 0) == STATUS_SUCCESS);
    HOST_CHECK(Count == 3);
    Offer(0, 60, 1, 124416000);
    Offer(1, 144, 1, 530841600);
    Offer(2, 59940, 1000, 55240704);

    /* A mode change restarts a running timer at the new mode's pace */
    SoftGpuVsyncTimerModeChanged(&Device);
    HOST_CHECK(Period == 166667 && Cancelled == 0);
    HOST_CHECK(SoftGpuSetDisplayMode(&Device, 1) == STATUS_SUCCESS);
    HOST_CHECK(Period == 69444 && Cancelled == 1 && Device.VsyncTimerRunning);
    HOST_CHECK(SoftGpuSetDisplayMode(&Device, 2) == STATUS_SUCCESS);
    HOST_CHECK(Period == 166834 && Cancelled == 2);

    /* and leaves a stopped one alone */
    Device.VsyncEnabled = 0;
    Period = 0;
    HOST_CHECK(SoftGpuSetDisplayMode(&Device, 0) == STATUS_SUCCESS);
    HOST_CHECK(Period == 0 && Cancelled == 3 && !Device.VsyncTimerRunning);
    HOST_CHECK(HostIrql == PASSIVE_LEVEL);
    return HOST_CHECK_DONE();
}
