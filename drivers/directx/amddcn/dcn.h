/*
 * PROJECT:     LiberNT AMD display miniport
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Mode setting on the DCN 2.1 display engine
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include "atom.h"
#include "edid.h"

#define DCN_PIPES 4
#define DCN_ENCODERS 5
#define DCN_MODE_REGISTERS 39

typedef struct _DCN_MODE
{
    ULONG Width;
    ULONG Height;
    ULONG PixelClock; /* kHz */
    BOOLEAN Hdmi;
    ULONG Values[DCN_MODE_REGISTERS];
} DCN_MODE, *PDCN_MODE;

typedef ULONGLONG DCN_QUERY_TIME(_In_ PVOID Owner); /* microseconds */

typedef struct _DCN_DEVICE
{
    ATOM_CONTEXT Atom;
    DCN_QUERY_TIME *QueryTime;

    ULONG Pipe;
    ULONG Encoder;
    ULONG FrontEnd;
    ULONG EncoderObject;
    ULONG ConnectorObject;
    ULONG HotPlugPin;
    ULONG DdcLine;

    BOOLEAN DisplayPort;
    BOOLEAN Converter; /* an adapter turns DisplayPort into another signal */
    BOOLEAN ThirdPattern;
    BOOLEAN Spread;
    ULONG TrainingInterval; /* units of 4 ms */
    ULONG MaxLinkRate; /* units of 270 Mbit/s a lane */
    ULONG MaxLanes;
    ULONG MaxLinkPixelClock; /* kHz */
    ULONG LinkRate;
    ULONG Lanes;

    ULONG ReferenceClock; /* kHz, like the clocks below */
    ULONG DisplayClock;
    ULONG PipeClock;
    ULONG FabricClock;

    ULONGLONG SurfaceOffset;
    DCN_MODE Firmware;
    DCN_MODE Current;
} DCN_DEVICE, *PDCN_DEVICE;

/* The caller fills in Atom with AtomInitialize and its callbacks, and QueryTime. Leaves the picture alone. */
NTSTATUS
DcnOpen(
    _Inout_ PDCN_DEVICE Dcn);

ULONG
DcnReadEdid(
    _In_ PDCN_DEVICE Dcn,
    _Out_writes_bytes_(Size) PUCHAR Edid,
    _In_ ULONG Size);

BOOLEAN
DcnComputeMode(
    _In_ PDCN_DEVICE Dcn,
    _In_ const DISPLAY_TIMING *Timing,
    _In_ const EDID_MODES *Monitor,
    _Out_ PDCN_MODE Mode);

ULONG
DcnModePitch( /* pixels */
    _In_ const DCN_MODE *Mode);

ULONG
DcnModeTotalWidth(
    _In_ const DCN_MODE *Mode);

ULONG
DcnModeTotalHeight(
    _In_ const DCN_MODE *Mode);

ULONG
DcnModeRegister(
    _In_ PDCN_DEVICE Dcn,
    _In_ ULONG Index);

/* On failure the mode that was showing is put back */
NTSTATUS
DcnSetMode(
    _Inout_ PDCN_DEVICE Dcn,
    _In_ const DCN_MODE *Mode);

VOID
DcnSetBlank(
    _In_ PDCN_DEVICE Dcn,
    _In_ BOOLEAN Blank);

/* A DisplayPort monitor that was switched off or unplugged needs a new link; TRUE when one was started */
BOOLEAN
DcnRestoreLink(
    _Inout_ PDCN_DEVICE Dcn);
