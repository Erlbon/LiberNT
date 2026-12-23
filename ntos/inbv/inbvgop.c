/*
 * PROJECT:     LiberNT Kernel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     UEFI GOP-specific boot UI helpers
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF (arif.ing@outlook.com)
 */

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>
#include <drivers/bootvid/bootvid.h>
#include "logo.h"
#include "resource.h"
#include "inbvgop.h"
#include <libernt/bootdoor.h>


#define INBV_LOGO_FRAME_MS          15
#define INBV_LOGO_DEFAULT_INCREMENT 100000UL
#define INBV_LOGO_POOL_TAG          'oLbI'
#define INBV_LOGO_PROGRESS_CEILING  9500
#define INBV_LOGO_PROGRESS_SHARE    20
#define INBV_LOGO_PROGRESS_RATE     16000
#define INBV_LOGO_LOOP_CYCLE_MS     2500
#define INBV_LOGO_GLOW_SWING        120
#define INBV_STATUS_TEXT            0xE6E9EF

typedef struct _INBV_LOGO_STATE
{
    BOOTDOOR Door;
    ULONG Red[256];
    ULONG Green[256];
    ULONG Blue[256];
    ULONGLONG FrameInterval;
    PULONG Row;
} INBV_LOGO_STATE;

typedef struct _INBV_STATUS_LINE
{
    ULONG Top;
    ULONG Height;
    ULONG Width;
    ULONG CharWidth;
    ULONG PixelTop;
    ULONG PixelHeight;
    ULONG PixelWidth;
    PUCHAR Coverage;
    PULONG Row;
    ULONG Lut[256];
    BOOLEAN Ready;
} INBV_STATUS_LINE;

static INBV_LOGO_STATE g_Logo;
static INBV_STATUS_LINE g_Status;
static LONG    g_LogoTarget;
static KEVENT  g_LogoStop;
static KEVENT  g_LogoDone;
static BOOLEAN g_LogoReady = FALSE;

static VOID
InbvGopFillStatusBand(VOID)
{
    ULONG x, y;

    if (!g_Status.Row)
    {
        VidSolidColorFill(0, g_Status.Top, g_Status.Width - 1, g_Status.Top + g_Status.Height - 1, BV_COLOR_BLACK);
        return;
    }

    for (x = 0; x < g_Status.PixelWidth; x++)
        g_Status.Row[x] = g_Status.Lut[0];
    for (y = 0; y < g_Status.PixelHeight; y++)
    {
        VidBufferToScreenBlt((PUCHAR)g_Status.Row,
                             0,
                             g_Status.PixelTop + y,
                             g_Status.PixelWidth,
                             1,
                             g_Status.PixelWidth * sizeof(ULONG));
    }
}

static VOID
InbvGopStatusFree(
    _In_opt_ PUCHAR Coverage,
    _In_opt_ PULONG Row)
{
    if (Coverage)
        ExFreePoolWithTag(Coverage, INBV_LOGO_POOL_TAG);
    if (Row)
        ExFreePoolWithTag(Row, INBV_LOGO_POOL_TAG);
    g_Status.Coverage = NULL;
    g_Status.Row = NULL;
}

extern VOID NTAPI InbvAcquireLock(VOID);
extern VOID NTAPI InbvReleaseLock(VOID);

CODE_SEG("INIT")
static
BOOLEAN
InbvGopQueryInfo(
    _Out_ LOADER_PARAMETER_FRAMEBUFFER *FbInfo)
{
    if (!FbInfo)
        return FALSE;

    RtlZeroMemory(FbInfo, sizeof(*FbInfo));

    if (!InbvGetGopFrameBufferInfo(FbInfo))
        return FALSE;

    if (FbInfo->FrameBufferSize == 0 ||
        FbInfo->HorizontalResolution == 0 ||
        FbInfo->VerticalResolution == 0)
    {
        return FALSE;
    }

    return TRUE;
}

static ULONG InbvMaskShift(ULONG Mask)
{
    ULONG Shift = 0;
    if (!Mask) return 0;
    while ((Mask & 1) == 0) { Shift++; Mask >>= 1; }
    return Shift;
}

static ULONG InbvMaskMax(ULONG Mask)
{
    ULONG Value = 0;
    while (Mask) { Value = (Value << 1) | 1; Mask >>= 1; }
    return Value;
}

static ULONG InbvPackColor(ULONG RedMask, ULONG GreenMask, ULONG BlueMask,
                           ULONG RedShift, ULONG GreenShift, ULONG BlueShift,
                           ULONG RedMax, ULONG GreenMax, ULONG BlueMax,
                           UCHAR r, UCHAR g, UCHAR b)
{
    ULONG R = RedMask   ? ((ULONG)r * RedMax   + 127) / 255 : 0;
    ULONG G = GreenMask ? ((ULONG)g * GreenMax + 127) / 255 : 0;
    ULONG B = BlueMask  ? ((ULONG)b * BlueMax  + 127) / 255 : 0;
    return (RedMask   ? ((R << RedShift)   & RedMask)   : 0) |
           (GreenMask ? ((G << GreenShift) & GreenMask) : 0) |
           (BlueMask  ? ((B << BlueShift)  & BlueMask)  : 0);
}

static VOID
InbvGopLogoResetState(VOID)
{
    if (g_Logo.Row)
        ExFreePoolWithTag(g_Logo.Row, INBV_LOGO_POOL_TAG);
    RtlZeroMemory(&g_Logo, sizeof(g_Logo));
}

static ULONG
InbvGopLogoPack(
    _In_ ULONG Color)
{
    return g_Logo.Red[(Color >> 16) & 255] | g_Logo.Green[(Color >> 8) & 255] | g_Logo.Blue[Color & 255];
}

static BOOLEAN
InbvGopLogoDraw(
    _In_ LONG FirstRow,
    _In_ LONG EndRow,
    _In_ ULONG Light,
    _In_ ULONG Glow)
{
    const INBV_LOGO_STATE *S = &g_Logo;
    LONG Row, Column;

    for (Row = FirstRow; Row < min(EndRow, S->Door.Height); Row++)
    {
        BootDoorRow(&S->Door, Row, Light, Glow, S->Row);
        for (Column = 0; Column < S->Door.Width; Column++)
            S->Row[Column] = InbvGopLogoPack(S->Row[Column]);

        InbvAcquireLock();
        if (!InbvIsBootDriverInstalled() ||
            InbvGetDisplayState() != INBV_DISPLAY_STATE_OWNED)
        {
            InbvReleaseLock();
            return FALSE;
        }
        VidBufferToScreenBlt((PUCHAR)S->Row, S->Door.Left, S->Door.Top + Row,
                             S->Door.Width, 1, S->Door.Width * sizeof(ULONG));
        InbvReleaseLock();
    }
    return TRUE;
}

static VOID NTAPI
InbvGopLogoThread(PVOID Context)
{
    const INBV_LOGO_STATE *S = &g_Logo;
    const LONG FloorRow = S->Door.FloorY / 16;
    const ULONGLONG Cycle = (ULONGLONG)INBV_LOGO_LOOP_CYCLE_MS * 10000;
    LARGE_INTEGER Delay;
    ULONGLONG Now, Last, Next, LoopStart = 0;
    ULONG Shown = (ULONG)ReadNoFence(&g_LogoTarget), Glow = Shown * 255 / BOOTDOOR_LIGHT_MAX, NewGlow, Target;
    LONG LitRow;
    BOOLEAN Stopping = FALSE;

    UNREFERENCED_PARAMETER(Context);
    Last = Next = KeQueryInterruptTime();

    InbvGopLogoDraw(0, S->Door.Height, Shown, Glow);

    for (;;)
    {
        Now = KeQueryInterruptTime();
        if (Shown < BOOTDOOR_LIGHT_MAX)
        {
            Target = (ULONG)ReadNoFence(&g_LogoTarget);
            if (Shown < Target)
            {
                LitRow = BootDoorEdge(&S->Door, Shown) + BootDoorSoftRows(&S->Door);
                Shown = (ULONG)min((ULONGLONG)Target,
                                   Shown + (Now - Last) * INBV_LOGO_PROGRESS_RATE / 10000000);
                Glow = Shown * 255 / BOOTDOOR_LIGHT_MAX;
                if (!InbvGopLogoDraw(BootDoorEdge(&S->Door, Shown), min(LitRow, FloorRow), Shown, Glow) ||
                    !InbvGopLogoDraw(FloorRow, S->Door.Height, Shown, Glow))
                {
                    break;
                }
                LoopStart = Now;
            }
        }
        else if (Stopping)
        {
            break;
        }
        else
        {
            /* The light on the floor breathes until a display driver takes the screen */
            NewGlow = (ULONG)(((Now - LoopStart) % Cycle) * (2 * INBV_LOGO_GLOW_SWING) / Cycle);
            NewGlow = 255 - min(NewGlow, 2 * INBV_LOGO_GLOW_SWING - NewGlow);
            if (NewGlow != Glow)
            {
                Glow = NewGlow;
                if (!InbvGopLogoDraw(FloorRow, S->Door.Height, Shown, Glow))
                    break;
            }
        }

        Last = Now;
        Next += S->FrameInterval;
        Now = KeQueryInterruptTime();
        if (Next <= Now)
            Next = Now + S->FrameInterval;
        Delay.QuadPart = (LONGLONG)(Now - Next);
        if (KeWaitForSingleObject(&g_LogoStop,
                                  Executive,
                                  KernelMode,
                                  FALSE,
                                  &Delay) != STATUS_TIMEOUT)
        {
            /* The light still rises to the top, in about 0.1 s; drawing the full door at once shows as a jump */
            Stopping = TRUE;
            KeClearEvent(&g_LogoStop);
            InbvGopLogoComplete();
        }
    }

    InbvGopLogoResetState();
    KeSetEvent(&g_LogoDone, IO_NO_INCREMENT, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

CODE_SEG("INIT")
static BOOLEAN
InbvGopLogoSetup(
    _In_ ULONG ScreenWidth,
    _In_ ULONG ScreenHeight)
{
    INBV_LOGO_STATE *S = &g_Logo;
    LOADER_PARAMETER_FRAMEBUFFER FbInfo;
    ULONG RedShift, GreenShift, BlueShift;
    ULONG RedMax, GreenMax, BlueMax;
    ULONG i, Root, Color;
    ULONG Increment, Frame100ns;

    RtlZeroMemory(S, sizeof(*S));

    if (!InbvGopQueryInfo(&FbInfo))
        return FALSE;

    BootDoorLayoutScreen(&S->Door, ScreenWidth, ScreenHeight);
    if (S->Door.Left < 0)
        return FALSE;

    {
        VID_DISPLAY_INFO DisplayInfo;
        ULONG LogoBottom;

        InbvQueryDisplayInfo(&DisplayInfo);
        if (DisplayInfo.PhysicalHeight && DisplayInfo.Height && DisplayInfo.Width &&
            DisplayInfo.CharacterWidth && DisplayInfo.CharacterHeight < DisplayInfo.Height)
        {
            LogoBottom = DisplayInfo.Height * BOOTDOOR_BOTTOM / BOOTDOOR_SCREEN;
            g_Status.Width = DisplayInfo.Width;
            g_Status.CharWidth = DisplayInfo.CharacterWidth;
            g_Status.Height = DisplayInfo.CharacterHeight;
            g_Status.Top = (LogoBottom + DisplayInfo.Height) / 2 - DisplayInfo.CharacterHeight / 2;
            if (g_Status.Top + g_Status.Height > DisplayInfo.Height)
                g_Status.Top = DisplayInfo.Height - g_Status.Height;
            g_Status.PixelTop = (ULONG)(((ULONGLONG)g_Status.Top * DisplayInfo.PhysicalHeight) /
                                        DisplayInfo.Height);
            g_Status.PixelHeight = (ULONG)(((ULONGLONG)g_Status.Height * DisplayInfo.PhysicalHeight) /
                                           DisplayInfo.Height);
            g_Status.PixelWidth = DisplayInfo.PhysicalWidth;
            if (g_Status.PixelWidth && g_Status.PixelHeight)
            {
                g_Status.Coverage = ExAllocatePoolWithTag(NonPagedPool,
                                                          (SIZE_T)g_Status.PixelWidth *
                                                          g_Status.PixelHeight,
                                                          INBV_LOGO_POOL_TAG);
                g_Status.Row = ExAllocatePoolWithTag(NonPagedPool,
                                                     (SIZE_T)g_Status.PixelWidth * sizeof(ULONG),
                                                     INBV_LOGO_POOL_TAG);
                if (!g_Status.Coverage || !g_Status.Row)
                    InbvGopStatusFree(g_Status.Coverage, g_Status.Row);
            }
            g_Status.Ready = TRUE;
        }
    }

    RedShift   = InbvMaskShift(FbInfo.RedMask);
    GreenShift = InbvMaskShift(FbInfo.GreenMask);
    BlueShift  = InbvMaskShift(FbInfo.BlueMask);
    RedMax     = InbvMaskMax(FbInfo.RedMask   >> RedShift);
    GreenMax   = InbvMaskMax(FbInfo.GreenMask >> GreenShift);
    BlueMax    = InbvMaskMax(FbInfo.BlueMask  >> BlueShift);

    for (i = 0; i < RTL_NUMBER_OF(S->Red); ++i)
    {
        S->Red[i] = InbvPackColor(FbInfo.RedMask, 0, 0, RedShift, 0, 0, RedMax, 0, 0, (UCHAR)i, 0, 0);
        S->Green[i] = InbvPackColor(0, FbInfo.GreenMask, 0, 0, GreenShift, 0, 0, GreenMax, 0, 0, (UCHAR)i, 0);
        S->Blue[i] = InbvPackColor(0, 0, FbInfo.BlueMask, 0, 0, BlueShift, 0, 0, BlueMax, 0, 0, (UCHAR)i);
    }
    for (i = 0; i < RTL_NUMBER_OF(g_Status.Lut); ++i)
    {
        for (Root = 0; (Root + 1) * (Root + 1) <= i * 255; Root++);
        if (i * 255 - Root * Root > Root)
            Root++;
        Color = BootDoorBlend(BOOTDOOR_BACKGROUND, INBV_STATUS_TEXT, Root);
        g_Status.Lut[i] = InbvGopLogoPack(Color);
    }

    Increment = KeQueryTimeIncrement();
    if (Increment == 0)
        Increment = INBV_LOGO_DEFAULT_INCREMENT;

    Frame100ns = (ULONG)INBV_LOGO_FRAME_MS * 10000;
    Frame100ns = ((Frame100ns + Increment - 1) / Increment) * Increment;
    if (Frame100ns == 0)
        Frame100ns = Increment;

    S->FrameInterval = Frame100ns;

    S->Row = ExAllocatePoolWithTag(NonPagedPool,
                                   (SIZE_T)S->Door.Width * sizeof(ULONG),
                                   INBV_LOGO_POOL_TAG);
    if (!S->Row)
        return FALSE;

    return TRUE;
}

CODE_SEG("INIT")
static VOID
InbvGopLogoStart(
    _In_ ULONG ScreenWidth,
    _In_ ULONG ScreenHeight)
{
    HANDLE Thread;
    OBJECT_ATTRIBUTES ObjAttr;

    if (g_LogoReady)
        return;

    if (!InbvGopLogoSetup(ScreenWidth, ScreenHeight))
        return;

    KeInitializeEvent(&g_LogoStop, NotificationEvent, FALSE);
    KeInitializeEvent(&g_LogoDone, NotificationEvent, FALSE);
    g_LogoReady = TRUE;
    if (InitIsWinPEMode)
        g_LogoTarget = BOOTDOOR_LOADED;

    InitializeObjectAttributes(&ObjAttr, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(PsCreateSystemThread(&Thread, 0, &ObjAttr, NULL, NULL,
                                        InbvGopLogoThread, NULL)))
    {
        ZwClose(Thread);
    }
    else
    {
        InbvGopLogoResetState();
        g_LogoReady = FALSE;
    }
}

VOID
NTAPI
InbvIndicateProgress(VOID)
{
    LONG Old, New;

    do
    {
        Old = ReadNoFence(&g_LogoTarget);
        New = Old + (INBV_LOGO_PROGRESS_CEILING - Old) / INBV_LOGO_PROGRESS_SHARE;
        if (New <= Old)
            return;
    } while (InterlockedCompareExchange(&g_LogoTarget, New, Old) != Old);
}

VOID
NTAPI
InbvGopLogoComplete(VOID)
{
    InterlockedExchange(&g_LogoTarget, BOOTDOOR_LIGHT_MAX);
}

VOID
NTAPI
InbvGopLogoStop(VOID)
{
    if (!g_LogoReady)
        return;

    KeSetEvent(&g_LogoStop, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(&g_LogoDone, Executive, KernelMode, FALSE, NULL);
    g_LogoReady = FALSE;
}

BOOLEAN
NTAPI
InbvGopDisplayStatus(
    _In_ PCSTR String)
{
    CHAR Line[128];
    SIZE_T Start, End, Length, MaxChars;
    ULONG Left, x, y;

    if (!g_Status.Ready)
        return FALSE;

    End = strlen(String);
    while (End != 0 && (String[End - 1] == '\r' || String[End - 1] == '\n' || String[End - 1] == ' '))
        End--;
    Start = End;
    while (Start != 0 && String[Start - 1] != '\r' && String[Start - 1] != '\n')
        Start--;
    while (Start < End && String[Start] == ' ')
        Start++;

    MaxChars = g_Status.Width / g_Status.CharWidth;
    MaxChars = (MaxChars > 2) ? (MaxChars - 2) : 0;
    if (MaxChars >= sizeof(Line))
        MaxChars = sizeof(Line) - 1;
    Length = End - Start;
    if (Length > MaxChars)
        Length = MaxChars;
    if (Length == 0)
        return TRUE;
    RtlCopyMemory(Line, String + Start, Length);
    Line[Length] = '\0';

    InbvAcquireLock();
    if (g_Status.Ready &&
        InbvIsBootDriverInstalled() &&
        InbvGetDisplayState() == INBV_DISPLAY_STATE_OWNED)
    {
        if (g_Status.Coverage &&
            VidRenderStatusText(Line, g_Status.Coverage, g_Status.PixelWidth, g_Status.PixelHeight))
        {
            for (y = 0; y < g_Status.PixelHeight; y++)
            {
                const UCHAR *Source = g_Status.Coverage + (SIZE_T)y * g_Status.PixelWidth;

                for (x = 0; x < g_Status.PixelWidth; x++)
                    g_Status.Row[x] = g_Status.Lut[Source[x]];
                VidBufferToScreenBlt((PUCHAR)g_Status.Row,
                                     0,
                                     g_Status.PixelTop + y,
                                     g_Status.PixelWidth,
                                     1,
                                     g_Status.PixelWidth * sizeof(ULONG));
            }
        }
        else
        {
            InbvGopFillStatusBand();
            Left = (g_Status.Width - (ULONG)Length * g_Status.CharWidth + g_Status.CharWidth) /
                   (2 * g_Status.CharWidth) * g_Status.CharWidth;
            VidSetScrollRegion(Left,
                               g_Status.Top,
                               min(Left + ((ULONG)Length + 1) * g_Status.CharWidth, g_Status.Width) - 1,
                               g_Status.Top + g_Status.Height - 1);
            VidDisplayString(Line);
        }
    }
    InbvReleaseLock();
    return TRUE;
}

VOID
NTAPI
InbvGopEraseStatus(VOID)
{
    if (!g_Status.Ready)
        return;

    InbvAcquireLock();
    if (g_Status.Ready &&
        InbvIsBootDriverInstalled() &&
        InbvGetDisplayState() == INBV_DISPLAY_STATE_OWNED)
    {
        InbvGopFillStatusBand();
    }
    InbvReleaseLock();
}

VOID
NTAPI
InbvGopClearStatus(VOID)
{
    PUCHAR Coverage;
    PULONG Row;

    if (!g_Status.Ready)
        return;

    InbvAcquireLock();
    if (InbvIsBootDriverInstalled() && InbvGetDisplayState() == INBV_DISPLAY_STATE_OWNED)
        InbvGopFillStatusBand();
    g_Status.Ready = FALSE;
    Coverage = g_Status.Coverage;
    Row = g_Status.Row;
    InbvReleaseLock();

    InbvGopStatusFree(Coverage, Row);
}

static VOID
NTAPI
InbvGopDisplayFilter(
    _Inout_ PCSTR *String)
{
    InbvGopDisplayStatus(*String);
    *String = "";
}

static UCHAR
InbvGopExtractChannel(ULONG Pixel, ULONG Mask)
{
    ULONG Shift;
    ULONG MaxValue;
    ULONG Value;

    if (!Mask)
        return 0;

    Shift = InbvMaskShift(Mask);
    MaxValue = InbvMaskMax(Mask >> Shift);
    if (!MaxValue)
        return 0;

    Value = (Pixel & Mask) >> Shift;
    return (UCHAR)(((ULONGLONG)Value * 255 + MaxValue / 2) / MaxValue);
}

static PULONG InbvBootScreen;
static ULONG InbvBootScreenWidth;
static ULONG InbvBootScreenHeight;
static EX_PUSH_LOCK InbvBootScreenLock;

static
PULONG
InbvTakeBootScreen(VOID)
{
    PULONG Pixels;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&InbvBootScreenLock);
    Pixels = InterlockedExchangePointer((PVOID *)&InbvBootScreen, NULL);
    ExReleasePushLockExclusive(&InbvBootScreenLock);
    KeLeaveCriticalRegion();
    return Pixels;
}

static
BOOLEAN
InbvGopScreenReadable(
    _Out_ PLOADER_PARAMETER_FRAMEBUFFER FbInfo,
    _Out_ PVID_DISPLAY_INFO DisplayInfo)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL ||
        !InbvIsBootDriverInstalled() ||
        InbvGetDisplayState() != INBV_DISPLAY_STATE_OWNED ||
        !InbvGetGopFrameBufferInfo(FbInfo) ||
        !FbInfo->RedMask || !FbInfo->GreenMask || !FbInfo->BlueMask)
    {
        return FALSE;
    }

    InbvQueryDisplayInfo(DisplayInfo);
    return DisplayInfo->PhysicalWidth && DisplayInfo->PhysicalHeight &&
           DisplayInfo->PhysicalWidth <= MAXULONG / sizeof(ULONG) / DisplayInfo->PhysicalHeight;
}

BOOLEAN
NTAPI
InbvGopCaptureScreen(VOID)
{
    LOADER_PARAMETER_FRAMEBUFFER FbInfo;
    VID_DISPLAY_INFO DisplayInfo;
    PULONG Pixels;
    SIZE_T Count, i;

    if (InbvBootScreen)
        return TRUE;
    if (!InbvGopScreenReadable(&FbInfo, &DisplayInfo))
        return FALSE;

    Count = (SIZE_T)DisplayInfo.PhysicalWidth * DisplayInfo.PhysicalHeight;
    Pixels = ExAllocatePoolWithTag(PagedPool, Count * sizeof(ULONG), INBV_LOGO_POOL_TAG);
    if (!Pixels)
        return FALSE;

    VidScreenToBufferBlt((PUCHAR)Pixels,
                         0,
                         0,
                         DisplayInfo.PhysicalWidth,
                         DisplayInfo.PhysicalHeight,
                         DisplayInfo.PhysicalWidth * sizeof(ULONG));

    if (FbInfo.RedMask == 0x00FF0000 && FbInfo.GreenMask == 0x0000FF00 && FbInfo.BlueMask == 0x000000FF)
    {
        for (i = 0; i < Count; i++)
            Pixels[i] &= 0x00FFFFFF;
    }
    else
    {
        for (i = 0; i < Count; i++)
        {
            ULONG Pixel = Pixels[i];

            Pixels[i] = ((ULONG)InbvGopExtractChannel(Pixel, FbInfo.RedMask) << 16) |
                        ((ULONG)InbvGopExtractChannel(Pixel, FbInfo.GreenMask) << 8) |
                        (ULONG)InbvGopExtractChannel(Pixel, FbInfo.BlueMask);
        }
    }

    InbvBootScreenWidth = DisplayInfo.PhysicalWidth;
    InbvBootScreenHeight = DisplayInfo.PhysicalHeight;
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&InbvBootScreenLock);
    InterlockedExchangePointer((PVOID *)&InbvBootScreen, Pixels);
    ExReleasePushLockExclusive(&InbvBootScreenLock);
    KeLeaveCriticalRegion();
    return TRUE;
}

NTSTATUS
NTAPI
InbvQueryBootScreen(
    _Out_writes_bytes_opt_(*Height * Stride) PVOID Bits,
    _In_ LONG Stride,
    _Inout_ PULONG Width,
    _Inout_ PULONG Height)
{
    LOADER_PARAMETER_FRAMEBUFFER FbInfo;
    VID_DISPLAY_INFO DisplayInfo;
    PULONG Pixels;
    ULONG y;

    if (!Width || !Height)
        return STATUS_INVALID_PARAMETER;

    if (!Bits)
    {
        if (InbvBootScreen)
        {
            *Width = InbvBootScreenWidth;
            *Height = InbvBootScreenHeight;
        }
        else if (InbvGopScreenReadable(&FbInfo, &DisplayInfo))
        {
            *Width = DisplayInfo.PhysicalWidth;
            *Height = DisplayInfo.PhysicalHeight;
        }
        else
        {
            return STATUS_NOT_FOUND;
        }
        return STATUS_BUFFER_TOO_SMALL;
    }

    if (!InbvGopCaptureScreen())
        return STATUS_NOT_FOUND;

    if (*Width != InbvBootScreenWidth ||
        *Height != InbvBootScreenHeight ||
        (ULONG)((Stride < 0) ? -Stride : Stride) < InbvBootScreenWidth * sizeof(ULONG))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Pixels = InbvTakeBootScreen();
    if (!Pixels)
        return STATUS_NOT_FOUND;

    for (y = 0; y < InbvBootScreenHeight; y++)
    {
        RtlCopyMemory((PUCHAR)Bits + (LONG_PTR)y * Stride,
                      Pixels + (SIZE_T)y * InbvBootScreenWidth,
                      InbvBootScreenWidth * sizeof(ULONG));
    }
    ExFreePoolWithTag(Pixels, INBV_LOGO_POOL_TAG);
    return STATUS_SUCCESS;
}

VOID
NTAPI
InbvDiscardBootScreen(VOID)
{
    PVOID Pixels = InbvTakeBootScreen();

    if (Pixels)
        ExFreePoolWithTag(Pixels, INBV_LOGO_POOL_TAG);
}

NTSTATUS
NTAPI
InbvCopyBootScreen(
    _Out_writes_bytes_(Height * Stride) PVOID Bits,
    _In_ LONG Stride,
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    NTSTATUS Status = STATUS_NOT_FOUND;
    ULONG y;

    if (!Bits)
        return STATUS_INVALID_PARAMETER;

    KeEnterCriticalRegion();
    ExAcquirePushLockShared(&InbvBootScreenLock);
    if (InbvBootScreen)
    {
        if (Width != InbvBootScreenWidth ||
            Height != InbvBootScreenHeight ||
            (ULONG)((Stride < 0) ? -Stride : Stride) < InbvBootScreenWidth * sizeof(ULONG))
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        else
        {
            for (y = 0; y < InbvBootScreenHeight; y++)
            {
                RtlCopyMemory((PUCHAR)Bits + (LONG_PTR)y * Stride,
                              InbvBootScreen + (SIZE_T)y * InbvBootScreenWidth,
                              InbvBootScreenWidth * sizeof(ULONG));
            }
            Status = STATUS_SUCCESS;
        }
    }
    ExReleasePushLockShared(&InbvBootScreenLock);
    KeLeaveCriticalRegion();
    return Status;
}

CODE_SEG("INIT")
BOOLEAN
NTAPI
InbvGopHandleBootBitmap(VOID)
{
    LOADER_PARAMETER_FRAMEBUFFER FbInfo;
    VID_DISPLAY_INFO DisplayInfo;
    ULONG Width, Height;

    if (!InbvGopQueryInfo(&FbInfo))
        return FALSE;

    /* Native 32-bit blits use physical dimensions after rotation. */
    InbvQueryDisplayInfo(&DisplayInfo);
    Width = DisplayInfo.PhysicalWidth;
    Height = DisplayInfo.PhysicalHeight;
    if ((Width == 0) || (Height == 0))
        return FALSE;

    InbvSetTextColor(BV_COLOR_WHITE);
    InbvInstallDisplayStringFilter(InbvGopDisplayFilter);

    InbvGopLogoStart(Width, Height);

    InbvEnableDisplayString(FALSE);
    return TRUE;
}
