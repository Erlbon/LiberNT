/*
 * PROJECT:     LiberNT AMD display miniport
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads the display timings a monitor lists in its EDID
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define EDID_BLOCK_SIZE 128
#define EDID_MAX_BLOCKS 4
#define EDID_MAX_TIMINGS 64

typedef struct _DISPLAY_TIMING
{
    ULONG PixelClock; /* kHz */
    USHORT HActive;
    USHORT HFront;
    USHORT HSync;
    USHORT HTotal;
    USHORT VActive;
    USHORT VFront;
    USHORT VSync;
    USHORT VTotal;
    BOOLEAN HPositive;
    BOOLEAN VPositive;
} DISPLAY_TIMING, *PDISPLAY_TIMING;

typedef struct _EDID_MODES
{
    BOOLEAN Hdmi;
    ULONG MaxPixelClock; /* kHz */
    ULONG PreferredWidth;
    ULONG PreferredHeight;
    ULONG Count;
    DISPLAY_TIMING Timings[EDID_MAX_TIMINGS];
} EDID_MODES, *PEDID_MODES;

BOOLEAN
EdidBlockIsValid(
    _In_reads_bytes_(EDID_BLOCK_SIZE) const UCHAR *Block,
    _In_ BOOLEAN Base);

BOOLEAN
EdidParse(
    _In_reads_bytes_(Size) const UCHAR *Edid,
    _In_ ULONG Size,
    _Out_ PEDID_MODES Modes);

ULONG
DisplayTimingRefresh(
    _In_ const DISPLAY_TIMING *Timing);
