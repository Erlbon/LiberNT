/*
 * PROJECT:     LiberNT AMD display miniport
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads the display timings a monitor lists in its EDID
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include "edid.h"

#define EDID_ESTABLISHED 35
#define EDID_STANDARD 38
#define EDID_STANDARD_COUNT 8
#define EDID_DETAILED 54
#define EDID_DETAILED_SIZE 18
#define EDID_DETAILED_END 126
#define EDID_EXTENSIONS 126

#define CTA_TAG 0x02
#define CTA_DATA_BLOCKS 4
#define CTA_BLOCK_VIDEO 2
#define CTA_BLOCK_VENDOR 3
#define HDMI_VENDOR 0x000C03

#define DVI_MAX_PIXEL_CLOCK 165000

typedef struct _KNOWN_TIMING
{
    UCHAR Vic;
    DISPLAY_TIMING Timing;
} KNOWN_TIMING;

/* VESA DMT and CTA-861 timings; Vic 0 has no CTA-861 code */
static const KNOWN_TIMING KnownTimings[] =
{
    { 1, { 25175, 640, 16, 96, 800, 480, 10, 2, 525, FALSE, FALSE } },
    { 0, { 40000, 800, 40, 128, 1056, 600, 1, 4, 628, TRUE, TRUE } },
    { 0, { 65000, 1024, 24, 136, 1344, 768, 3, 6, 806, FALSE, FALSE } },
    { 4, { 74250, 1280, 110, 40, 1650, 720, 5, 5, 750, TRUE, TRUE } },
    { 0, { 83500, 1280, 72, 128, 1680, 800, 3, 6, 831, FALSE, TRUE } },
    { 0, { 108000, 1280, 48, 112, 1688, 1024, 1, 3, 1066, TRUE, TRUE } },
    { 0, { 106500, 1440, 80, 152, 1904, 900, 3, 6, 934, FALSE, TRUE } },
    { 0, { 146250, 1680, 104, 176, 2240, 1050, 3, 6, 1089, FALSE, TRUE } },
    { 16, { 148500, 1920, 88, 44, 2200, 1080, 4, 5, 1125, TRUE, TRUE } },
    { 0, { 193250, 1920, 136, 200, 2592, 1200, 3, 6, 1245, FALSE, TRUE } },
    { 19, { 74250, 1280, 440, 40, 1980, 720, 5, 5, 750, TRUE, TRUE } },
    { 31, { 148500, 1920, 528, 44, 2640, 1080, 4, 5, 1125, TRUE, TRUE } },
    { 63, { 297000, 1920, 88, 44, 2200, 1080, 4, 5, 1125, TRUE, TRUE } },
    { 64, { 297000, 1920, 528, 44, 2640, 1080, 4, 5, 1125, TRUE, TRUE } },
    { 93, { 297000, 3840, 1276, 88, 5500, 2160, 8, 10, 2250, TRUE, TRUE } },
    { 94, { 297000, 3840, 1056, 88, 5280, 2160, 8, 10, 2250, TRUE, TRUE } },
    { 95, { 297000, 3840, 176, 88, 4400, 2160, 8, 10, 2250, TRUE, TRUE } },
};

/* Frames per 1000 seconds */
ULONG
DisplayTimingRefresh(
    _In_ const DISPLAY_TIMING *Timing)
{
    ULONG Pixels = (ULONG)Timing->HTotal * Timing->VTotal;

    ASSERT(Pixels != 0);
    return (ULONG)(((ULONGLONG)Timing->PixelClock * 1000000 + Pixels / 2) / Pixels);
}

static
VOID
EdidAdd(
    _Inout_ PEDID_MODES Modes,
    _In_ const DISPLAY_TIMING *Timing)
{
    ULONG Index;

    for (Index = 0; Index < Modes->Count; Index++)
    {
        if (RtlEqualMemory(&Modes->Timings[Index], Timing, sizeof(*Timing)))
            return;
    }
    if (Modes->Count < EDID_MAX_TIMINGS)
        Modes->Timings[Modes->Count++] = *Timing;
}

static
VOID
EdidAddStandard(
    _Inout_ PEDID_MODES Modes,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG Refresh)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(KnownTimings); Index++)
    {
        if (KnownTimings[Index].Timing.HActive == Width && KnownTimings[Index].Timing.VActive == Height &&
            (DisplayTimingRefresh(&KnownTimings[Index].Timing) + 500) / 1000 == Refresh)
        {
            EdidAdd(Modes, &KnownTimings[Index].Timing);
            return;
        }
    }
}

static
VOID
EdidAddDetailed(
    _Inout_ PEDID_MODES Modes,
    _In_reads_bytes_(EDID_DETAILED_SIZE) const UCHAR *Entry,
    _In_ BOOLEAN Preferred)
{
    DISPLAY_TIMING Timing;
    ULONG HBlank = Entry[3] | (Entry[4] & 0x0F) << 8;
    ULONG VBlank = Entry[6] | (Entry[7] & 0x0F) << 8;

    RtlZeroMemory(&Timing, sizeof(Timing));
    Timing.PixelClock = (Entry[0] | Entry[1] << 8) * 10;
    if (Timing.PixelClock == 0)
        return;

    Timing.HActive = Entry[2] | (Entry[4] & 0xF0) << 4;
    Timing.VActive = Entry[5] | (Entry[7] & 0xF0) << 4;
    Timing.HFront = Entry[8] | (Entry[11] & 0xC0) << 2;
    Timing.HSync = Entry[9] | (Entry[11] & 0x30) << 4;
    Timing.VFront = Entry[10] >> 4 | (Entry[11] & 0x0C) << 2;
    Timing.VSync = (Entry[10] & 0x0F) | (Entry[11] & 0x03) << 4;
    Timing.HTotal = Timing.HActive + (USHORT)HBlank;
    Timing.VTotal = Timing.VActive + (USHORT)VBlank;
    Timing.HPositive = (Entry[17] & 0x02) != 0;
    Timing.VPositive = (Entry[17] & 0x04) != 0;

    if (Preferred)
    {
        Modes->PreferredWidth = Timing.HActive;
        Modes->PreferredHeight = Timing.VActive;
    }

    /* Only progressive timings with separate digital syncs */
    if ((Entry[17] & 0x98) != 0x18 || Timing.HActive < 640 || Timing.VActive < 480 || (Timing.HActive & 1) != 0 ||
        Timing.HFront == 0 || Timing.HSync == 0 || Timing.VFront == 0 || Timing.VSync == 0 ||
        (ULONG)Timing.HFront + Timing.HSync >= HBlank || (ULONG)Timing.VFront + Timing.VSync >= VBlank)
    {
        return;
    }
    EdidAdd(Modes, &Timing);
}

static
VOID
EdidParseCta(
    _Inout_ PEDID_MODES Modes,
    _In_reads_bytes_(EDID_BLOCK_SIZE) const UCHAR *Block)
{
    ULONG DetailedStart = Block[2];
    ULONG Offset;
    ULONG Length;
    ULONG Index;
    ULONG Known;
    const UCHAR *Data;

    if (DetailedStart < CTA_DATA_BLOCKS || DetailedStart > EDID_BLOCK_SIZE - 1)
        return;

    for (Offset = CTA_DATA_BLOCKS; Offset < DetailedStart; Offset += 1 + Length)
    {
        Length = Block[Offset] & 0x1F;
        if (Length > DetailedStart - Offset - 1)
            break;

        Data = &Block[Offset + 1];
        if (Block[Offset] >> 5 == CTA_BLOCK_VIDEO)
        {
            for (Index = 0; Index < Length; Index++)
            {
                for (Known = 0; Known < RTL_NUMBER_OF(KnownTimings); Known++)
                {
                    if (KnownTimings[Known].Vic != 0 && KnownTimings[Known].Vic == (Data[Index] & 0x7F))
                        EdidAdd(Modes, &KnownTimings[Known].Timing);
                }
            }
        }
        else if (Block[Offset] >> 5 == CTA_BLOCK_VENDOR && Length >= 5 &&
                 (Data[0] | Data[1] << 8 | Data[2] << 16) == HDMI_VENDOR)
        {
            Modes->Hdmi = TRUE;
            if (Length >= 7 && Data[6] != 0)
                Modes->MaxPixelClock = Data[6] * 5000;
        }
    }

    for (Offset = DetailedStart; Offset + EDID_DETAILED_SIZE < EDID_BLOCK_SIZE; Offset += EDID_DETAILED_SIZE)
        EdidAddDetailed(Modes, &Block[Offset], FALSE);
}

BOOLEAN
EdidBlockIsValid(
    _In_reads_bytes_(EDID_BLOCK_SIZE) const UCHAR *Block,
    _In_ BOOLEAN Base)
{
    static const UCHAR Header[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    UCHAR Sum = 0;
    ULONG Index;

    for (Index = 0; Index < EDID_BLOCK_SIZE; Index++)
        Sum += Block[Index];
    return Sum == 0 && (!Base || RtlEqualMemory(Block, Header, sizeof(Header)));
}

BOOLEAN
EdidParse(
    _In_reads_bytes_(Size) const UCHAR *Edid,
    _In_ ULONG Size,
    _Out_ PEDID_MODES Modes)
{
    /* Height per 240 columns: 16:10, 4:3, 5:4 and 16:9 */
    static const UCHAR Aspect[4] = { 150, 180, 192, 135 };
    ULONG Offset;
    ULONG Index;
    ULONG Width;
    const UCHAR *Block;

    RtlZeroMemory(Modes, sizeof(*Modes));
    if (Size < EDID_BLOCK_SIZE || !EdidBlockIsValid(Edid, TRUE))
        return FALSE;

    Modes->MaxPixelClock = DVI_MAX_PIXEL_CLOCK;
    for (Offset = EDID_DETAILED; Offset < EDID_DETAILED_END; Offset += EDID_DETAILED_SIZE)
        EdidAddDetailed(Modes, &Edid[Offset], Offset == EDID_DETAILED);

    for (Index = 1; Index <= Edid[EDID_EXTENSIONS] && (Index + 1) * EDID_BLOCK_SIZE <= Size; Index++)
    {
        Block = &Edid[Index * EDID_BLOCK_SIZE];
        if (Block[0] == CTA_TAG && EdidBlockIsValid(Block, FALSE))
            EdidParseCta(Modes, Block);
    }

    if (Edid[EDID_ESTABLISHED] & 0x20)
        EdidAddStandard(Modes, 640, 480, 60);
    if (Edid[EDID_ESTABLISHED] & 0x01)
        EdidAddStandard(Modes, 800, 600, 60);
    if (Edid[EDID_ESTABLISHED + 1] & 0x08)
        EdidAddStandard(Modes, 1024, 768, 60);
    for (Index = 0; Index < EDID_STANDARD_COUNT; Index++)
    {
        Width = (Edid[EDID_STANDARD + Index * 2] + 31) * 8;
        EdidAddStandard(Modes, Width, Width * Aspect[Edid[EDID_STANDARD + Index * 2 + 1] >> 6] / 240,
                        (Edid[EDID_STANDARD + Index * 2 + 1] & 0x3F) + 60);
    }

    return TRUE;
}
