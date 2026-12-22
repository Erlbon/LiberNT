/*
 * PROJECT:     LiberNT Boot Manager and Kernel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The Ianitor doorway of the start screen, drawn the same by the boot manager and the kernel
 * COPYRIGHT:   Copyright 2026 Erlbon
 */

#pragma once

#define BOOTDOOR_BACKGROUND 0x171C27
#define BOOTDOOR_FRAME      0xE8A33D
#define BOOTDOOR_DARK       0x12171F
#define BOOTDOOR_LIGHT      0xFFF3DC
#define BOOTDOOR_WARM       0xF6CE80
#define BOOTDOOR_FLOOR      0xC79C4E

#define BOOTDOOR_LIGHT_MAX  10000
/* The light when the loader has filled the RAM disk; the kernel goes on from there */
#define BOOTDOOR_LOADED     8000

/* The design is 382 units high; the drawing works in 1/16 pixel. */
#define BOOTDOOR_SCREEN     382
#define BOOTDOOR_TOP        80
#define BOOTDOOR_HEIGHT     206
#define BOOTDOOR_HALF_WIDTH 64
#define BOOTDOOR_NAME_TOP   298
#define BOOTDOOR_NAME_SIZE  24
#define BOOTDOOR_TEXT_TOP   330
#define BOOTDOOR_TEXT_SIZE  14
#define BOOTDOOR_BOTTOM     350

typedef struct _BOOTDOOR
{
    LONG Left, Top;
    LONG Width, Height;
    LONG Unit;          /* 1/16 pixels per unit, times 16 */
    LONG Outer, Inner, Opening;
    LONG ArchY, FloorY;
} BOOTDOOR, *PBOOTDOOR;

static LONG
BootDoorUnits(const BOOTDOOR *Door, LONG Halves)
{
    return Halves * Door->Unit / 32;
}

/* Height is the height that the 382 units of the design take. */
static VOID
BootDoorLayout(PBOOTDOOR Door, LONG CenterX, LONG Top, ULONG Height)
{
    Door->Unit = (LONG)(Height * 256 / BOOTDOOR_SCREEN);
    Door->Width = 2 * ((BOOTDOOR_HALF_WIDTH * Door->Unit + 255) / 256);
    Door->Height = (BOOTDOOR_HEIGHT * Door->Unit + 255) / 256;
    Door->Left = CenterX - Door->Width / 2;
    Door->Top = Top;
    Door->Outer = BootDoorUnits(Door, 115);
    Door->Inner = BootDoorUnits(Door, 101);
    Door->Opening = BootDoorUnits(Door, 80);
    Door->ArchY = BootDoorUnits(Door, 2 * 58);
    Door->FloorY = BootDoorUnits(Door, 2 * 170) & ~15;
}

static VOID
BootDoorLayoutScreen(PBOOTDOOR Door, ULONG Width, ULONG Height)
{
    BootDoorLayout(Door, (LONG)(Width / 2), (LONG)(Height * BOOTDOOR_TOP / BOOTDOOR_SCREEN), Height);
}

static ULONG
BootDoorBlend(ULONG Back, ULONG Front, ULONG Alpha)
{
    ULONG Red = ((Back >> 16) & 255) * (255 - Alpha) + ((Front >> 16) & 255) * Alpha;
    ULONG Green = ((Back >> 8) & 255) * (255 - Alpha) + ((Front >> 8) & 255) * Alpha;
    ULONG Blue = (Back & 255) * (255 - Alpha) + (Front & 255) * Alpha;

    return (((Red + 127) / 255) << 16) | (((Green + 127) / 255) << 8) | ((Blue + 127) / 255);
}

static LONG
BootDoorRoot(ULONG Value)
{
    ULONG Root = 0, Bit;

    for (Bit = 1 << 15; Bit != 0; Bit >>= 1)
    {
        if ((Root + Bit) * (Root + Bit) <= Value)
            Root += Bit;
    }
    return (LONG)Root;
}

/* Half the width of an arch with this radius, Y below the top of the drawing. */
static LONG
BootDoorExtent(const BOOTDOOR *Door, LONG Radius, LONG Y)
{
    LONG Rise = Door->ArchY - Y;

    if (Y >= Door->FloorY || Rise >= Radius)
        return -16;
    if (Rise <= 0)
        return Radius;
    return BootDoorRoot((ULONG)(Radius - Rise) * (ULONG)(Radius + Rise));
}

static ULONG
BootDoorCoverage(const LONG *Extents, LONG X)
{
    LONG Sum = 0, Part;
    ULONG Index;

    for (Index = 0; Index < 4; Index++)
    {
        Part = Extents[Index] - X + 8;
        Sum += max(0, min(Part, 16));
    }
    return (ULONG)Sum * 255 / 64;
}

/* The first row of the opening that the light has reached; it is partly lit up to BootDoorSoftRows below it. */
static LONG
BootDoorEdge(const BOOTDOOR *Door, ULONG Light)
{
    LONG Top = (Door->ArchY - Door->Opening) / 16 - Door->Unit * 12 / 256;
    LONG Bottom = Door->FloorY / 16;

    return Bottom - (LONG)((ULONGLONG)(ULONG)(Bottom - Top) * min(Light, BOOTDOOR_LIGHT_MAX) / BOOTDOOR_LIGHT_MAX);
}

static LONG
BootDoorSoftRows(const BOOTDOOR *Door)
{
    return max(Door->Unit * 12 / 256, 1);
}

/* One row of the drawing, Width pixels of 0x00RRGGBB. Glow (0..255) is the light on the floor. */
static VOID
BootDoorRow(const BOOTDOOR *Door, LONG Row, ULONG Light, ULONG Glow, PULONG Pixels)
{
    LONG Outer[4], Inner[4], Opening[4];
    LONG Edge = BootDoorEdge(Door, Light), Soft = BootDoorSoftRows(Door);
    LONG X, Column, Half, Part;
    ULONG Index, Lit = 0, Fade = 0, Pixel, Warm;

    for (Index = 0; Index < 4; Index++)
    {
        LONG Y = Row * 16 + 2 + (LONG)Index * 4;

        Outer[Index] = BootDoorExtent(Door, Door->Outer, Y);
        Inner[Index] = BootDoorExtent(Door, Door->Inner, Y);
        Opening[Index] = BootDoorExtent(Door, Door->Opening, Y);
    }
    if (Row >= Edge)
        Lit = (ULONG)(min(Row - Edge + 1, Soft) * 255 / Soft);

    Half = 0;
    Part = Row * 16 - Door->FloorY;
    if (Part >= 0)
    {
        LONG Depth = max(Door->Height * 16 - Door->FloorY, 16);

        Part = min(Part, Depth);
        Half = Door->Opening + (LONG)((LONGLONG)(BootDoorUnits(Door, 2 * BOOTDOOR_HALF_WIDTH) - Door->Opening) * Part / Depth);
        Fade = (ULONG)(150 * (Depth - Part) / Depth) * Glow / 255;
    }

    for (Column = 0; Column < Door->Width; Column++)
    {
        X = Column * 16 + 8 - Door->Width * 8;
        X = max(X, -X);
        Pixel = BOOTDOOR_BACKGROUND;

        if (Fade != 0 && X < Half)
        {
            LONG Side = max(Half / 5, 1);

            Pixel = BootDoorBlend(Pixel, BOOTDOOR_FLOOR, Fade * (ULONG)min(Half - X, Side) / (ULONG)Side);
        }
        else if (Row * 16 < Door->FloorY)
        {
            Pixel = BootDoorBlend(Pixel, BOOTDOOR_FRAME, BootDoorCoverage(Outer, X));
            Pixel = BootDoorBlend(Pixel, BOOTDOOR_DARK, BootDoorCoverage(Inner, X));
            if (Lit != 0)
            {
                Warm = (ULONG)(min(X, Door->Opening) * 255 / Door->Opening);
                Warm = BootDoorBlend(BOOTDOOR_LIGHT, BOOTDOOR_WARM, Warm * Warm / 255);
                Pixel = BootDoorBlend(Pixel, Warm, BootDoorCoverage(Opening, X) * Lit / 255);
            }
        }
        Pixels[Column] = Pixel;
    }
}
