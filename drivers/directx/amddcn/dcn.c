/*
 * PROJECT:     LiberNT AMD display miniport
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Mode setting on the DCN 2.1 display engine
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include "dcn.h"

/* Register numbers and fields come from AMD's MIT-licensed dcn_2_1_0 and clk_10_0_2 headers */
#define DCN_REGISTER(Index) (0x34C0 + (Index))
#define DCCG_REGISTER(Index) (0xC0 + (Index))
#define CLK_REGISTER(Index) (0x16E00 + (Index))

#define CLK_DISPLAY_COUNT CLK_REGISTER(0x8A)
#define CLK_PIPE_COUNT CLK_REGISTER(0x8B)
#define CLK_FABRIC_COUNT CLK_REGISTER(0x8D)
#define DPPCLK_DTO_PARAM(Pipe) DCCG_REGISTER(0x99 + (Pipe))
#define DPPCLK_DTO_CTRL DCCG_REGISTER(0xB6)
#define FB_LOCATION_BASE DCN_REGISTER(0x0493)
#define GLOBAL_TIMER_CNTL DCN_REGISTER(0x051F)
#define GLOBAL_TIMER_ENABLE 0x00001000
#define VTG_CONTROL(Pipe) DCN_REGISTER(0x0528 + (Pipe))
#define VTG_ENABLE 0x80000000
#define DMCUB_CNTL DCN_REGISTER(0x32A0)
#define DMCUB_ENABLE 0x00010000

#define HUBP(Index, Pipe) DCN_REGISTER((Index) + (Pipe) * 0xDC)
#define HUBP_SURFACE_CONFIG(Pipe) HUBP(0x05E5, Pipe)
#define HUBP_FORMAT_ROTATION_MIRROR 0x0000077F
#define HUBP_FORMAT_ARGB8888 0x00000008
#define HUBP_TILING_CONFIG(Pipe) HUBP(0x05E7, Pipe)
#define HUBP_SWIZZLE_MODE 0x0000001F
#define HUBP_CNTL(Pipe) HUBP(0x05F3, Pipe)
#define HUBP_BLANK_EN 0x00000001
#define HUBP_NO_OUTSTANDING_REQ 0x00000002
#define HUBP_VREADY_AT_OR_AFTER_VSYNC 0x00000100
#define HUBP_TTU_DISABLE 0x00001000
#define HUBP_UNDERFLOW_STATUS 0x70000000
#define HUBP_UNDERFLOW_CLEAR 0x80000000
#define HUBP_ADDRESS(Pipe) HUBP(0x060A, Pipe)
#define HUBP_ADDRESS_HIGH(Pipe) HUBP(0x060B, Pipe)

#define OPTC(Index, Pipe) DCN_REGISTER((Index) + (Pipe) * 0x10)
#define OPTC_INPUT_GLOBAL_CONTROL(Pipe) OPTC(0x1ACA, Pipe)
#define OPTC_UNDERFLOW_OCCURRED 0x00000400
#define OPTC_UNDERFLOW_CLEAR 0x00001000
#define OPTC_DATA_SOURCE_SELECT(Pipe) OPTC(0x1ACB, Pipe)
#define OPTC_SEGMENTS_AND_SOURCE 0x00000F01
#define OPTC_INPUT_CLOCK_CONTROL(Pipe) OPTC(0x1ACF, Pipe)
#define OPTC_CLOCK_ENABLE 0x00000003
#define OPTC_CLOCK_ON 0x00000004

#define OTG(Index, Pipe) DCN_REGISTER((Index) + (Pipe) * 0x80)
#define OTG_H_TIMING_CNTL(Pipe) OTG(0x1B2E, Pipe)
#define OTG_CONTROL(Pipe) OTG(0x1B41, Pipe)
#define OTG_MASTER_EN 0x00000001
#define OTG_DISABLE_POINT 0x00000300
#define OTG_CURRENT_MASTER_EN 0x00010000
#define OTG_BLANK_CONTROL(Pipe) OTG(0x1B42, Pipe)
#define OTG_BLANK_DATA_EN 0x00000100
#define OTG_BLANK_DE_MODE 0x00010000
#define OTG_INTERLACE_CONTROL(Pipe) OTG(0x1B44, Pipe)
#define OTG_STATUS_POSITION(Pipe) OTG(0x1B4A, Pipe)
#define OTG_FRAME_COUNT(Pipe) OTG(0x1B4C, Pipe)
#define OTG_FRAME_COUNT_MASK 0x00FFFFFF
#define OTG_CLOCK_CONTROL(Pipe) OTG(0x1B86, Pipe)
#define OTG_CLOCK_ENABLE 0x00000003
#define OTG_CLOCK_ON 0x00000100
#define OTG_BUSY 0x00010000

#define DIG(Index, Encoder) DCN_REGISTER((Index) + (Encoder) * 0x100)
#define DIG_FE_CNTL(FrontEnd) DIG(0x2068, FrontEnd)
#define DIG_FE_SOURCE 0x00000007
#define HDMI_CONTROL(FrontEnd) DIG(0x2071, FrontEnd)
#define HDMI_CONTROL_MASK 0x3100001F
#define HDMI_CONTROL_PLAIN_24_BIT 0x00000019
#define HDMI_VBI_PACKET_CONTROL(FrontEnd) DIG(0x2075, FrontEnd)
#define HDMI_VBI_MASK 0x00001031
#define HDMI_VBI_NULL_AND_GC 0x00000031
#define HDMI_GC(FrontEnd) DIG(0x207B, FrontEnd)
#define HDMI_GC_AVMUTE 0x00000001
#define DIG_BE_CNTL(Encoder) DIG(0x20AF, Encoder)
#define DIG_MODE_MASK 0x00070000
#define DIG_MODE_DVI 0x00020000
#define DIG_MODE_HDMI 0x00030000
#define DIG_BE_EN_CNTL(Encoder) DIG(0x20B0, Encoder)
#define DIG_ENABLE 0x00000001

#define DDC_MASK(Line) DCN_REGISTER(0x28D0 + (Line) * 4)
#define DDC_A(Line) DCN_REGISTER(0x28D1 + (Line) * 4)
#define DDC_EN(Line) DCN_REGISTER(0x28D2 + (Line) * 4)
#define DDC_Y(Line) DCN_REGISTER(0x28D3 + (Line) * 4)
#define DDC_CLOCK 0x00000001
#define DDC_DATA 0x00000100
#define DDC_AUX_PAD_MODE 0x00010000
#define DDC_LINES 5
#define DDC_HALF_PERIOD 5
#define DDC_STRETCH_LIMIT 2000
#define DDC_EDID_ADDRESS 0xA0

/* Layouts and numbers from AMD's MIT-licensed atomfirmware.h and ObjectID.h */
#define ATOM_DATA_DISPLAY_OBJECTS 22
#define ATOM_DATA_DISPLAY_CONTROLLER 27
#define ATOM_PATH_COUNT 6
#define ATOM_PATHS 8
#define ATOM_PATH_SIZE 16
#define ATOM_RECORD_I2C 1
#define ATOM_RECORD_HPD 2
#define ATOM_RECORD_END 0xFF
#define ATOM_CONNECTOR_DVI_D_SINGLE 0x03
#define ATOM_CONNECTOR_DVI_D_DUAL 0x04
#define ATOM_CONNECTOR_HDMI_A 0x0C
#define ATOM_TRANSMITTER_DISABLE 0
#define ATOM_TRANSMITTER_ENABLE 1
#define ATOM_ENCODER_STREAM_SETUP 0x0F
#define ATOM_ENCODER_MODE_DVI 2
#define ATOM_ENCODER_MODE_HDMI 3
#define ATOM_PANEL_8BIT_PER_COLOR 2
#define ATOM_COMBOPHY_PLL0 20
#define TMDS_LANES 4

/* TODO: DisplayPort, HDMI 2.0 scrambling above 340 MHz and dual-link DVI above 165 MHz */
#define DCN_MAX_HDMI_CLOCK 340000
#define DCN_MAX_DVI_CLOCK 165000
#define DCN_MAX_WIDTH 4096
#define DCN_BYTES_PER_PIXEL 4
#define DCN_FABRIC_BYTES 32
#define DCN_REQUEST_PIXELS 64

/* Delays of AMD's MIT-licensed display mode library for DCN 2.1: clocks, kHz, microseconds, quarter lines */
#define DCN_PIPE_DELAY 101
#define DCN_DISPLAY_DELAY 87
#define DCN_DEEP_SLEEP_CLOCK 8000
#define DCN_FETCH_WAIT 23
#define DCN_PREFETCH_QUARTERS 16
#define DCN_VM_QUARTERS 1
#define DCN_ROW_QUARTERS 2
#define DCN_MAX_VSTARTUP 1023

typedef enum _DCN_MODE_REGISTER
{
    ModeHTotal,
    ModeHBlank,
    ModeHSync,
    ModeHSyncPolarity,
    ModeVTotal,
    ModeVTotalMin,
    ModeVTotalMax,
    ModeVBlank,
    ModeVSync,
    ModeVSyncPolarity,
    ModeVStartup,
    ModeVUpdate,
    ModeVReady,
    ModeVtg,
    ModeSegmentWidth,
    ModeOppWidth,
    ModeScalerHBlank,
    ModeScalerVBlank,
    ModeRecoutStart,
    ModeRecoutSize,
    ModeMpcSize,
    ModeViewportStart,
    ModeViewportSize,
    ModeHubpControl,
    ModePitch,
    ModeQosWatermark,
    ModeGlobalTtu,
    ModeRequestDelivery,
    ModeRequestDeliveryPre,
    ModeBlankOffset0,
    ModeBlankOffset1,
    ModeDstDimensions,
    ModeAfterScaler,
    ModePrefetch,
    ModeVBlankParameters,
    ModeLineDeliveryPre,
    ModeLineDelivery,
    ModeRefToPixel,
    ModeDrqLimit,
    ModeRegisterCount
} DCN_MODE_REGISTER;

C_ASSERT(ModeRegisterCount == DCN_MODE_REGISTERS);

typedef struct _DCN_FIELD
{
    ULONG Index;
    ULONG Stride;
    ULONG Mask;
} DCN_FIELD;

static const DCN_FIELD DcnFields[ModeRegisterCount] =
{
    [ModeHTotal] = { 0x1B2A, 0x80, 0x00007FFF },
    [ModeHBlank] = { 0x1B2B, 0x80, 0x7FFF7FFF },
    [ModeHSync] = { 0x1B2C, 0x80, 0x7FFF7FFF },
    [ModeHSyncPolarity] = { 0x1B2D, 0x80, 0x00000001 },
    [ModeVTotal] = { 0x1B2F, 0x80, 0x00007FFF },
    [ModeVTotalMin] = { 0x1B30, 0x80, 0x00007FFF },
    [ModeVTotalMax] = { 0x1B31, 0x80, 0x00007FFF },
    [ModeVBlank] = { 0x1B36, 0x80, 0x7FFF7FFF },
    [ModeVSync] = { 0x1B37, 0x80, 0x7FFF7FFF },
    [ModeVSyncPolarity] = { 0x1B38, 0x80, 0x00000001 },
    [ModeVStartup] = { 0x1B87, 0x80, 0x000003FF },
    [ModeVUpdate] = { 0x1B88, 0x80, 0x03FFFFFF },
    [ModeVReady] = { 0x1B89, 0x80, 0x0000FFFF },
    [ModeVtg] = { 0x0528, 1, 0x7FFFFFFF },
    [ModeSegmentWidth] = { 0x1ACE, 0x10, 0x00001FFF },
    [ModeOppWidth] = { 0x1884, 0x5A, 0x00003FFF },
    [ModeScalerHBlank] = { 0x0D00, 0x16B, 0x3FFF3FFF },
    [ModeScalerVBlank] = { 0x0D01, 0x16B, 0x3FFF3FFF },
    [ModeRecoutStart] = { 0x0D02, 0x16B, 0x1FFF1FFF },
    [ModeRecoutSize] = { 0x0D03, 0x16B, 0x3FFF3FFF },
    [ModeMpcSize] = { 0x0D04, 0x16B, 0x3FFF3FFF },
    [ModeViewportStart] = { 0x05E9, 0xDC, 0x3FFF3FFF },
    [ModeViewportSize] = { 0x05EA, 0xDC, 0x3FFF3FFF },
    [ModeHubpControl] = { 0x05F3, 0xDC, HUBP_VREADY_AT_OR_AFTER_VSYNC },
    [ModePitch] = { 0x0607, 0xDC, 0x00003FFF },
    [ModeQosWatermark] = { 0x062D, 0xDC, 0x3FFF3FFF },
    [ModeGlobalTtu] = { 0x062E, 0xDC, 0xF0FFFFFF },
    [ModeRequestDelivery] = { 0x062F, 0xDC, 0x1F7FFFFF },
    [ModeRequestDeliveryPre] = { 0x0630, 0xDC, 0x007FFFFF },
    [ModeBlankOffset0] = { 0x0646, 0xDC, 0x7FFF1FFF },
    [ModeBlankOffset1] = { 0x0647, 0xDC, 0x0003FFFF },
    [ModeDstDimensions] = { 0x0648, 0xDC, 0x001FFFFF },
    [ModeAfterScaler] = { 0x0649, 0xDC, 0x00071FFF },
    [ModePrefetch] = { 0x064A, 0xDC, 0xFF3FFFFF },
    [ModeVBlankParameters] = { 0x064C, 0xDC, 0x00003F7F },
    [ModeLineDeliveryPre] = { 0x065C, 0xDC, 0x00001FFF },
    [ModeLineDelivery] = { 0x065D, 0xDC, 0x00001FFF },
    [ModeRefToPixel] = { 0x065F, 0xDC, 0x001FFFFF },
    [ModeDrqLimit] = { 0x0660, 0xDC, 0x00007FFF },
};

static
ULONG
DcnRead(
    _In_ PDCN_DEVICE Dcn,
    _In_ ULONG Register)
{
    return Dcn->Atom.ReadRegister(&Dcn->Atom, Register);
}

static
VOID
DcnWrite(
    _In_ PDCN_DEVICE Dcn,
    _In_ ULONG Register,
    _In_ ULONG Value)
{
    Dcn->Atom.WriteRegister(&Dcn->Atom, Register, Value);
}

static
VOID
DcnUpdate(
    _In_ PDCN_DEVICE Dcn,
    _In_ ULONG Register,
    _In_ ULONG Mask,
    _In_ ULONG Value)
{
    ASSERT((Value & ~Mask) == 0);
    DcnWrite(Dcn, Register, (DcnRead(Dcn, Register) & ~Mask) | Value);
}

static
VOID
DcnDelay(
    _In_ PDCN_DEVICE Dcn,
    _In_ ULONG Microseconds)
{
    Dcn->Atom.Delay(&Dcn->Atom, Microseconds);
}

static
BOOLEAN
DcnWait(
    _In_ PDCN_DEVICE Dcn,
    _In_ ULONG Register,
    _In_ ULONG Mask,
    _In_ ULONG Value,
    _In_ ULONG Milliseconds)
{
    ULONG Tries;

    for (Tries = 0; Tries < Milliseconds * 10; Tries++)
    {
        if ((DcnRead(Dcn, Register) & Mask) == Value)
            return TRUE;
        DcnDelay(Dcn, 100);
    }
    return (DcnRead(Dcn, Register) & Mask) == Value;
}

ULONG
DcnModeRegister(
    _In_ PDCN_DEVICE Dcn,
    _In_ ULONG Index)
{
    ASSERT(Index < ModeRegisterCount);
    ASSERT(Dcn->Pipe < DCN_PIPES);
    return DCN_REGISTER(DcnFields[Index].Index + DcnFields[Index].Stride * Dcn->Pipe);
}

ULONG
DcnModePitch(
    _In_ const DCN_MODE *Mode)
{
    /* Firmware stores 1920 for a pitch of 1920 where 1919 is documented; the hardware takes whole requests */
    return ALIGN_DOWN_BY(Mode->Values[ModePitch] + 1, DCN_REQUEST_PIXELS);
}

ULONG
DcnModeTotalWidth(
    _In_ const DCN_MODE *Mode)
{
    return Mode->Values[ModeHTotal] + 1;
}

ULONG
DcnModeTotalHeight(
    _In_ const DCN_MODE *Mode)
{
    return Mode->Values[ModeVTotal] + 1;
}

static
ULONG
DcnImage(
    _In_ PDCN_DEVICE Dcn,
    _In_ ULONG Offset,
    _In_ ULONG End,
    _In_ ULONG Bytes)
{
    ULONG Value = 0;
    ULONG Index;

    ASSERT(End <= Dcn->Atom.ImageSize);
    if (Offset > End || Bytes > End - Offset)
        return 0;
    for (Index = 0; Index < Bytes; Index++)
        Value |= (ULONG)Dcn->Atom.Image[Offset + Index] << (Index * 8);
    return Value;
}

/* Transmitter that an encoder object of the BIOS drives, or DCN_ENCODERS */
static
ULONG
DcnTransmitter(
    _In_ ULONG EncoderObject)
{
    ULONG Instance = EncoderObject >> 8 & 7;
    ULONG Transmitter;

    switch (EncoderObject & 0xFF)
    {
        case 0x1E: Transmitter = 0; break;
        case 0x20: Transmitter = 2; break;
        case 0x21: Transmitter = 4; break;
        default: return DCN_ENCODERS;
    }
    if (Instance == 0 || Transmitter + Instance > DCN_ENCODERS)
        return DCN_ENCODERS;
    return Transmitter + Instance - 1;
}

static
BOOLEAN
DcnFindConnector(
    _Inout_ PDCN_DEVICE Dcn)
{
    ULONG Size;
    ULONG Table = AtomGetDataTable(&Dcn->Atom, ATOM_DATA_DISPLAY_OBJECTS, &Size);
    ULONG End = Table + Size;
    ULONG Count;
    ULONG Index;
    ULONG Path;
    ULONG Record;
    ULONG Length;
    ULONG Type;

    if (Table == 0)
        return FALSE;

    Count = DcnImage(Dcn, Table + ATOM_PATH_COUNT, End, 1);
    for (Index = 0; Index < Count; Index++)
    {
        Path = Table + ATOM_PATHS + Index * ATOM_PATH_SIZE;
        Dcn->ConnectorObject = DcnImage(Dcn, Path, End, 2);
        Dcn->EncoderObject = DcnImage(Dcn, Path + 6, End, 2);
        if (Dcn->ConnectorObject != 0 && DcnTransmitter(Dcn->EncoderObject) == Dcn->Encoder)
            break;
    }
    if (Index == Count)
        return FALSE;

    Dcn->HotPlugPin = 0;
    Dcn->DdcLine = DDC_LINES;
    for (Record = Table + DcnImage(Dcn, Path + 2, End, 2); ; Record += Length)
    {
        Type = DcnImage(Dcn, Record, End, 1);
        Length = DcnImage(Dcn, Record + 1, End, 1);
        if (Length == 0 || Type == ATOM_RECORD_END)
            break;
        if (Type == ATOM_RECORD_I2C)
            Dcn->DdcLine = DcnImage(Dcn, Record + 2, End, 1) & 0x0F;
        else if (Type == ATOM_RECORD_HPD)
            Dcn->HotPlugPin = DcnImage(Dcn, Record + 2, End, 1);
    }

    Type = Dcn->ConnectorObject & 0xFF;
    return (Type == ATOM_CONNECTOR_DVI_D_SINGLE || Type == ATOM_CONNECTOR_DVI_D_DUAL || Type == ATOM_CONNECTOR_HDMI_A) &&
           Dcn->DdcLine < DDC_LINES && Dcn->HotPlugPin != 0;
}

/* Finds the one path from a surface to a monitor that the firmware lit */
static
BOOLEAN
DcnFindPath(
    _Inout_ PDCN_DEVICE Dcn)
{
    ULONG Active = 0;
    ULONG Index;
    ULONG Value;

    for (Index = 0; Index < DCN_PIPES; Index++)
    {
        if (DcnRead(Dcn, OTG_CONTROL(Index)) & OTG_CURRENT_MASTER_EN)
        {
            Dcn->Pipe = Index;
            Active++;
        }
    }
    if (Active != 1)
        return FALSE;

    Active = 0;
    for (Index = 0; Index < DCN_ENCODERS; Index++)
    {
        if (DcnRead(Dcn, DIG_BE_EN_CNTL(Index)) & DIG_ENABLE)
        {
            Dcn->Encoder = Index;
            Active++;
        }
    }
    if (Active != 1)
        return FALSE;

    Value = DcnRead(Dcn, DIG_BE_CNTL(Dcn->Encoder));
    if ((Value & DIG_MODE_MASK) != DIG_MODE_DVI && (Value & DIG_MODE_MASK) != DIG_MODE_HDMI)
        return FALSE;

    for (Index = 0; Index < DCN_ENCODERS; Index++)
    {
        if ((Value >> 8 & 0x7F) == 1UL << Index)
            break;
    }
    if (Index == DCN_ENCODERS || (DcnRead(Dcn, DIG_FE_CNTL(Index)) & DIG_FE_SOURCE) != Dcn->Pipe)
        return FALSE;
    Dcn->FrontEnd = Index;

    /* Pipe, blender output and timing generator of one number, one segment, a linear progressive picture */
    Value = DcnRead(Dcn, HUBP_CNTL(Dcn->Pipe));
    return (Value & HUBP_BLANK_EN) == 0 && (Value >> 4 & 0xF) == Dcn->Pipe &&
           (DcnRead(Dcn, OPTC_DATA_SOURCE_SELECT(Dcn->Pipe)) & OPTC_SEGMENTS_AND_SOURCE) == Dcn->Pipe << 8 &&
           (DcnRead(Dcn, HUBP_SURFACE_CONFIG(Dcn->Pipe)) & HUBP_FORMAT_ROTATION_MIRROR) == HUBP_FORMAT_ARGB8888 &&
           (DcnRead(Dcn, HUBP_TILING_CONFIG(Dcn->Pipe)) & HUBP_SWIZZLE_MODE) == 0 &&
           (DcnRead(Dcn, OTG_H_TIMING_CNTL(Dcn->Pipe)) & 1) == 0 &&
           (DcnRead(Dcn, OTG_INTERLACE_CONTROL(Dcn->Pipe)) & 1) == 0;
}

static
BOOLEAN
DcnReadClocks(
    _Inout_ PDCN_DEVICE Dcn)
{
    ULONG Size;
    ULONG Table = AtomGetDataTable(&Dcn->Atom, ATOM_DATA_DISPLAY_CONTROLLER, &Size);
    ULONG Timer = DcnRead(Dcn, GLOBAL_TIMER_CNTL);
    ULONG Ratio;
    ULONG Modulo;

    if (Table == 0 || (Timer & GLOBAL_TIMER_ENABLE) == 0)
        return FALSE;
    Dcn->ReferenceClock = DcnImage(Dcn, Table + 12, Table + Size, 2) * 10;
    if ((Timer & 0xF) == 2)
        Dcn->ReferenceClock /= 2;

    /* The counters count in units of 100 kHz */
    Dcn->DisplayClock = DcnRead(Dcn, CLK_DISPLAY_COUNT) * 100;
    Dcn->PipeClock = DcnRead(Dcn, CLK_PIPE_COUNT) * 100;
    Dcn->FabricClock = DcnRead(Dcn, CLK_FABRIC_COUNT) * 100;
    if (DcnRead(Dcn, DPPCLK_DTO_CTRL) >> (Dcn->Pipe * 4) & 1)
    {
        Ratio = DcnRead(Dcn, DPPCLK_DTO_PARAM(Dcn->Pipe));
        Modulo = Ratio >> 16 & 0xFF;
        if (Modulo == 0)
            return FALSE;
        Dcn->PipeClock = Dcn->PipeClock / Modulo * (Ratio & 0xFF);
    }

    return Dcn->ReferenceClock >= 20000 && Dcn->ReferenceClock <= 50000 &&
           Dcn->DisplayClock >= 25000 && Dcn->DisplayClock <= 2000000 &&
           Dcn->PipeClock >= 25000 && Dcn->PipeClock <= 2000000 &&
           Dcn->FabricClock >= 25000 && Dcn->FabricClock <= 2000000;
}

static
ULONGLONG
DcnReadLine(
    _In_ PDCN_DEVICE Dcn,
    _In_ ULONG VTotal,
    _Out_ PULONGLONG Time)
{
    ULONG Frame;
    ULONG Line;
    ULONG Tries = 0;

    do
    {
        Frame = DcnRead(Dcn, OTG_FRAME_COUNT(Dcn->Pipe));
        Line = DcnRead(Dcn, OTG_STATUS_POSITION(Dcn->Pipe)) & 0x7FFF;
        *Time = Dcn->QueryTime(Dcn->Atom.Owner);
        Tries++;
    } while (Tries < 10 && Frame != DcnRead(Dcn, OTG_FRAME_COUNT(Dcn->Pipe)));
    return (ULONGLONG)(Frame & OTG_FRAME_COUNT_MASK) * VTotal + Line;
}

/* The pixel clock the timing generator really runs at, in kHz, or 0 */
static
ULONG
DcnMeasurePixelClock(
    _In_ PDCN_DEVICE Dcn,
    _In_ ULONG HTotal,
    _In_ ULONG VTotal)
{
    ULONGLONG StartTime;
    ULONGLONG EndTime;
    ULONGLONG Start = DcnReadLine(Dcn, VTotal, &StartTime);
    ULONGLONG End;

    DcnDelay(Dcn, 100000);
    End = DcnReadLine(Dcn, VTotal, &EndTime);
    if (EndTime <= StartTime)
        return 0;
    if (End < Start)
        End += ((ULONGLONG)OTG_FRAME_COUNT_MASK + 1) * VTotal;
    return (ULONG)((End - Start) * HTotal * 1000 / (EndTime - StartTime));
}

static
VOID
DcnReadMode(
    _In_ PDCN_DEVICE Dcn,
    _Out_ PDCN_MODE Mode)
{
    ULONG Index;

    RtlZeroMemory(Mode, sizeof(*Mode));
    for (Index = 0; Index < ModeRegisterCount; Index++)
        Mode->Values[Index] = DcnRead(Dcn, DcnModeRegister(Dcn, Index)) & DcnFields[Index].Mask;

    Mode->Width = Mode->Values[ModeViewportSize] & 0x3FFF;
    Mode->Height = Mode->Values[ModeViewportSize] >> 16;
    Mode->Hdmi = (DcnRead(Dcn, DIG_BE_CNTL(Dcn->Encoder)) & DIG_MODE_MASK) == DIG_MODE_HDMI;
}

NTSTATUS
DcnOpen(
    _Inout_ PDCN_DEVICE Dcn)
{
    PDCN_MODE Mode = &Dcn->Firmware;
    ULONGLONG Surface;
    ULONGLONG Base;
    UCHAR Format;
    UCHAR Content;

    /* Firmware running on the display processor would own the transmitters */
    if (DcnRead(Dcn, DMCUB_CNTL) & DMCUB_ENABLE)
        return STATUS_NOT_SUPPORTED;
    if (!AtomGetCommandRevision(&Dcn->Atom, AtomDigEncoderControl, &Format, &Content) || Format != 1 || Content != 5 ||
        !AtomGetCommandRevision(&Dcn->Atom, AtomSetPixelClock, &Format, &Content) || Format != 1 || Content != 7 ||
        !AtomGetCommandRevision(&Dcn->Atom, AtomDig1TransmitterControl, &Format, &Content) || Format != 1 || Content != 6)
    {
        return STATUS_NOT_SUPPORTED;
    }
    if (!DcnFindPath(Dcn) || !DcnFindConnector(Dcn) || !DcnReadClocks(Dcn))
        return STATUS_NOT_SUPPORTED;

    DcnReadMode(Dcn, Mode);
    if (Mode->Width == 0 || Mode->Height == 0 ||
        (Mode->Values[ModeHBlank] & 0x7FFF) - (Mode->Values[ModeHBlank] >> 16) != Mode->Width ||
        (Mode->Values[ModeVBlank] & 0x7FFF) - (Mode->Values[ModeVBlank] >> 16) != Mode->Height ||
        Mode->Values[ModeRecoutSize] != Mode->Values[ModeViewportSize] || Mode->Values[ModeRecoutStart] != 0 ||
        Mode->Values[ModeViewportStart] != 0 || DcnModePitch(Mode) < Mode->Width)
    {
        return STATUS_NOT_SUPPORTED;
    }

    Surface = ((ULONGLONG)(DcnRead(Dcn, HUBP_ADDRESS_HIGH(Dcn->Pipe)) & 0xFFFF) << 32) |
              DcnRead(Dcn, HUBP_ADDRESS(Dcn->Pipe));
    Base = (ULONGLONG)(DcnRead(Dcn, FB_LOCATION_BASE) & 0xFFFFFF) << 24;
    if (Surface < Base)
        return STATUS_NOT_SUPPORTED;
    Dcn->SurfaceOffset = Surface - Base;

    Mode->PixelClock = DcnMeasurePixelClock(Dcn, Mode->Values[ModeHTotal] + 1, Mode->Values[ModeVTotal] + 1);
    if (Mode->PixelClock < 20000 || Mode->PixelClock > 600000)
        return STATUS_NOT_SUPPORTED;

    Dcn->Current = *Mode;
    return STATUS_SUCCESS;
}

/* Lets go of the lines in Released and pulls the others low; FALSE when the monitor holds the clock down too long */
static
BOOLEAN
DcnDdcSet(
    _In_ PDCN_DEVICE Dcn,
    _In_ ULONG Released)
{
    ULONG Waited;

    DcnUpdate(Dcn, DDC_EN(Dcn->DdcLine), DDC_CLOCK | DDC_DATA, (DDC_CLOCK | DDC_DATA) & ~Released);
    DcnDelay(Dcn, DDC_HALF_PERIOD);
    if ((Released & DDC_CLOCK) == 0)
        return TRUE;

    for (Waited = 0; Waited < DDC_STRETCH_LIMIT; Waited += DDC_HALF_PERIOD)
    {
        if (DcnRead(Dcn, DDC_Y(Dcn->DdcLine)) & DDC_CLOCK)
            return TRUE;
        DcnDelay(Dcn, DDC_HALF_PERIOD);
    }
    return FALSE;
}

static
BOOLEAN
DcnDdcBit(
    _In_ PDCN_DEVICE Dcn,
    _In_ BOOLEAN Out,
    _Out_ PBOOLEAN In)
{
    ULONG Data = Out ? DDC_DATA : 0;

    *In = TRUE;
    if (!DcnDdcSet(Dcn, Data) || !DcnDdcSet(Dcn, Data | DDC_CLOCK))
        return FALSE;
    *In = (DcnRead(Dcn, DDC_Y(Dcn->DdcLine)) & DDC_DATA) != 0;
    return DcnDdcSet(Dcn, Data);
}

static
BOOLEAN
DcnDdcSend(
    _In_ PDCN_DEVICE Dcn,
    _In_ UCHAR Byte)
{
    BOOLEAN In;
    LONG Bit;

    for (Bit = 7; Bit >= 0; Bit--)
    {
        if (!DcnDdcBit(Dcn, (Byte >> Bit & 1) != 0, &In))
            return FALSE;
    }
    return DcnDdcBit(Dcn, TRUE, &In) && !In;
}

static
BOOLEAN
DcnDdcReceive(
    _In_ PDCN_DEVICE Dcn,
    _In_ BOOLEAN Last,
    _Out_ PUCHAR Byte)
{
    BOOLEAN In;
    ULONG Bit;

    *Byte = 0;
    for (Bit = 0; Bit < 8; Bit++)
    {
        if (!DcnDdcBit(Dcn, TRUE, &In))
            return FALSE;
        *Byte = (UCHAR)(*Byte << 1 | In);
    }
    return DcnDdcBit(Dcn, Last, &In);
}

static
BOOLEAN
DcnDdcStart(
    _In_ PDCN_DEVICE Dcn)
{
    return DcnDdcSet(Dcn, DDC_DATA) && DcnDdcSet(Dcn, DDC_DATA | DDC_CLOCK) &&
           DcnDdcSet(Dcn, DDC_CLOCK) && DcnDdcSet(Dcn, 0);
}

static
BOOLEAN
DcnDdcReadBlock(
    _In_ PDCN_DEVICE Dcn,
    _In_ UCHAR Offset,
    _Out_writes_bytes_(EDID_BLOCK_SIZE) PUCHAR Block)
{
    BOOLEAN Read;
    ULONG Index;

    Read = DcnDdcStart(Dcn) && DcnDdcSend(Dcn, DDC_EDID_ADDRESS) && DcnDdcSend(Dcn, Offset) &&
           DcnDdcStart(Dcn) && DcnDdcSend(Dcn, DDC_EDID_ADDRESS | 1);
    for (Index = 0; Read && Index < EDID_BLOCK_SIZE; Index++)
        Read = DcnDdcReceive(Dcn, Index == EDID_BLOCK_SIZE - 1, &Block[Index]);

    DcnDdcSet(Dcn, 0);
    DcnDdcSet(Dcn, DDC_CLOCK);
    DcnDdcSet(Dcn, DDC_CLOCK | DDC_DATA);
    return Read;
}

ULONG
DcnReadEdid(
    _In_ PDCN_DEVICE Dcn,
    _Out_writes_bytes_(Size) PUCHAR Edid,
    _In_ ULONG Size)
{
    ULONG SavedMask = DcnRead(Dcn, DDC_MASK(Dcn->DdcLine));
    ULONG SavedA = DcnRead(Dcn, DDC_A(Dcn->DdcLine));
    ULONG SavedEn = DcnRead(Dcn, DDC_EN(Dcn->DdcLine));
    PUCHAR Block;
    ULONG Blocks = 1;
    ULONG Done = 0;
    ULONG Tries;

    ASSERT(Dcn->DdcLine < DDC_LINES);
    DcnUpdate(Dcn, DDC_A(Dcn->DdcLine), DDC_CLOCK | DDC_DATA, 0);
    DcnUpdate(Dcn, DDC_EN(Dcn->DdcLine), DDC_CLOCK | DDC_DATA, 0);
    DcnUpdate(Dcn, DDC_MASK(Dcn->DdcLine), DDC_CLOCK | DDC_DATA | DDC_AUX_PAD_MODE, DDC_CLOCK | DDC_DATA);

    /* TODO: more than two blocks, which needs the segment pointer */
    while (Done < Blocks && (Done + 1) * EDID_BLOCK_SIZE <= Size)
    {
        Block = Edid + Done * EDID_BLOCK_SIZE;
        for (Tries = 0; Tries < 3; Tries++)
        {
            if (DcnDdcReadBlock(Dcn, (UCHAR)(Done * EDID_BLOCK_SIZE), Block) && EdidBlockIsValid(Block, Done == 0))
                break;
        }
        if (Tries == 3)
            break;
        if (Done == 0 && Block[EDID_BLOCK_SIZE - 2] != 0)
            Blocks = 2;
        Done++;
    }

    DcnWrite(Dcn, DDC_EN(Dcn->DdcLine), SavedEn);
    DcnWrite(Dcn, DDC_A(Dcn->DdcLine), SavedA);
    DcnWrite(Dcn, DDC_MASK(Dcn->DdcLine), SavedMask);
    return Done * EDID_BLOCK_SIZE;
}

static
ULONG
DcnRoundUp(
    _In_ ULONGLONG Numerator,
    _In_ ULONG Denominator)
{
    ASSERT(Denominator != 0);
    return (ULONG)((Numerator + Denominator - 1) / Denominator);
}

/* The formulas of AMD's display mode library, reduced to one linear 32-bit surface, unscaled and addressed physically */
BOOLEAN
DcnComputeMode(
    _In_ PDCN_DEVICE Dcn,
    _In_ const DISPLAY_TIMING *Timing,
    _In_ const EDID_MODES *Monitor,
    _Out_ PDCN_MODE Mode)
{
    ULONGLONG Clock = Timing->PixelClock;
    ULONGLONG Reference = Dcn->ReferenceClock;
    PULONG Values = Mode->Values;
    ULONG HTotal = Timing->HTotal;
    ULONG HBlankStart = HTotal - Timing->HFront;
    ULONG HBlankEnd = HBlankStart - Timing->HActive;
    ULONG VBlankStart = Timing->VTotal - Timing->VFront;
    ULONG VBlankEnd = VBlankStart - Timing->VActive;
    ULONG Requests = (Timing->HActive - 1 + DCN_REQUEST_PIXELS - 1) / DCN_REQUEST_PIXELS + 1;
    ULONG VStartup;
    ULONG Repeater;
    ULONG UpdateOffset;
    ULONG UpdateWidth;
    ULONG Ready;
    ULONG Setup;
    ULONG AfterScaler;
    ULONG Lost;
    ULONG Index;

    ASSERT(HTotal > (ULONG)Timing->HActive + Timing->HFront + Timing->HSync);
    ASSERT(Timing->VTotal > (ULONG)Timing->VActive + Timing->VFront + Timing->VSync);

    RtlZeroMemory(Mode, sizeof(*Mode));
    if (Clock < 25000 || Clock > min(Monitor->MaxPixelClock, DCN_MAX_HDMI_CLOCK) || Timing->HActive > DCN_MAX_WIDTH)
        return FALSE;
    if (Clock > DCN_MAX_DVI_CLOCK && (!Monitor->Hdmi || (Dcn->ConnectorObject & 0xFF) != ATOM_CONNECTOR_HDMI_A))
        return FALSE;

    /* TODO: ask the power controller for faster clocks instead of refusing the mode */
    if (Clock * 102 / 100 > min(Dcn->DisplayClock, Dcn->PipeClock) ||
        Clock * DCN_BYTES_PER_PIXEL * 2 > (ULONGLONG)Dcn->FabricClock * DCN_FABRIC_BYTES)
    {
        return FALSE;
    }

    VStartup = min((ULONG)Timing->VTotal - Timing->VActive - 1, DCN_MAX_VSTARTUP);
    Repeater = DcnRoundUp(Clock * 16, Dcn->PipeClock) + DcnRoundUp(Clock * 24, Dcn->DisplayClock);
    UpdateOffset = DcnRoundUp(HTotal, 4);
    UpdateWidth = DcnRoundUp(Clock * 14, DCN_DEEP_SLEEP_CLOCK) + DcnRoundUp(Clock * 12, Dcn->PipeClock) + Repeater;
    Ready = Repeater + DcnRoundUp(Clock * 20, DCN_DEEP_SLEEP_CLOCK) + DcnRoundUp(Clock * 10, Dcn->PipeClock);
    Ready = max(Ready, DcnRoundUp(Clock * 150, Dcn->PipeClock));
    Setup = UpdateOffset + UpdateWidth + Ready;
    AfterScaler = DcnRoundUp(Clock * DCN_PIPE_DELAY, Dcn->PipeClock) +
                  DcnRoundUp(Clock * DCN_DISPLAY_DELAY, Dcn->DisplayClock);
    Lost = DcnRoundUp(4 * (Setup + AfterScaler + Clock * DCN_FETCH_WAIT / 1000), HTotal);
    if (UpdateWidth > 0x3FF || Ready > 0xFFFF || 4 * VStartup < Lost + DCN_PREFETCH_QUARTERS)
        return FALSE;

    Mode->Width = Timing->HActive;
    Mode->Height = Timing->VActive;
    Mode->PixelClock = Timing->PixelClock;
    Mode->Hdmi = Clock > DCN_MAX_DVI_CLOCK;

    Values[ModeHTotal] = HTotal - 1;
    Values[ModeHBlank] = HBlankEnd << 16 | HBlankStart;
    Values[ModeHSync] = (ULONG)Timing->HSync << 16;
    Values[ModeHSyncPolarity] = Timing->HPositive ? 0 : 1;
    Values[ModeVTotal] = Timing->VTotal - 1;
    Values[ModeVTotalMin] = Values[ModeVTotal];
    Values[ModeVTotalMax] = Values[ModeVTotal];
    Values[ModeVBlank] = VBlankEnd << 16 | VBlankStart;
    Values[ModeVSync] = (ULONG)Timing->VSync << 16;
    Values[ModeVSyncPolarity] = Timing->VPositive ? 0 : 1;
    Values[ModeVStartup] = VStartup;
    Values[ModeVUpdate] = UpdateWidth << 16 | UpdateOffset;
    Values[ModeVReady] = Ready;
    Values[ModeVtg] = VBlankStart << 16 | (VStartup > VBlankEnd + 1 ? VStartup - VBlankEnd - 1 : 0);

    Values[ModeSegmentWidth] = Timing->HActive;
    Values[ModeOppWidth] = Timing->HActive;
    Values[ModeScalerHBlank] = Values[ModeHBlank];
    Values[ModeScalerVBlank] = Values[ModeVBlank];
    Values[ModeRecoutSize] = (ULONG)Timing->VActive << 16 | Timing->HActive;
    Values[ModeMpcSize] = Values[ModeRecoutSize];
    Values[ModeViewportSize] = Values[ModeRecoutSize];
    Values[ModePitch] = ALIGN_UP_BY((ULONG)Timing->HActive, DCN_REQUEST_PIXELS) - 1;
    if (VStartup * HTotal <= VBlankEnd * HTotal + Setup)
        Values[ModeHubpControl] = HUBP_VREADY_AT_OR_AFTER_VSYNC;

    Values[ModeQosWatermark] = min((ULONG)(Reference * 4 * HTotal / Clock), 0x3FFF) << 16;
    Values[ModeGlobalTtu] = 14UL << 28 | (ULONG)(Reference * DCN_FETCH_WAIT / 1000);
    Values[ModeRequestDeliveryPre] = (ULONG)((Reference * Timing->HActive << 10) / Clock / Requests);
    Values[ModeRequestDelivery] = 8UL << 24 | Values[ModeRequestDeliveryPre];
    Values[ModeBlankOffset0] = VBlankEnd << 16 | (ULONG)(Reference * HBlankEnd / Clock);
    Values[ModeBlankOffset1] = VBlankStart * 4;
    Values[ModeDstDimensions] = (ULONG)((Reference * HTotal << 8) / Clock);
    Values[ModeAfterScaler] = AfterScaler / HTotal << 16 | (ULONG)(Reference * (AfterScaler % HTotal) / Clock);
    Values[ModePrefetch] = DCN_PREFETCH_QUARTERS << 24 | 1 << 19;
    Values[ModeVBlankParameters] = DCN_ROW_QUARTERS << 8 | DCN_VM_QUARTERS;
    Values[ModeLineDeliveryPre] = (ULONG)(Reference * Timing->HActive / Clock);
    Values[ModeLineDelivery] = Values[ModeLineDeliveryPre];
    Values[ModeRefToPixel] = (ULONG)((Reference << 19) / Clock);
    Values[ModeDrqLimit] = 0x7FFF;

    for (Index = 0; Index < ModeRegisterCount; Index++)
    {
        if ((Values[Index] & ~DcnFields[Index].Mask) != 0)
            return FALSE;
    }
    return TRUE;
}

static
ULONG
DcnEncoderMode(
    _In_ const DCN_MODE *Mode)
{
    return Mode->Hdmi ? ATOM_ENCODER_MODE_HDMI : ATOM_ENCODER_MODE_DVI;
}

static
BOOLEAN
DcnTransmitterControl(
    _In_ PDCN_DEVICE Dcn,
    _In_ ULONG Action,
    _In_ const DCN_MODE *Mode)
{
    ULONG Parameters[4] = { 0 };

    Parameters[0] = Dcn->Encoder | Action << 8 | DcnEncoderMode(Mode) << 16 | TMDS_LANES << 24;
    Parameters[1] = Mode->PixelClock / 10;
    Parameters[2] = Dcn->HotPlugPin | (Dcn->ConnectorObject & 0xFF) << 16;
    return AtomExecute(&Dcn->Atom, AtomDig1TransmitterControl, Parameters, RTL_NUMBER_OF(Parameters));
}

static
BOOLEAN
DcnSetPixelClock(
    _In_ PDCN_DEVICE Dcn,
    _In_ const DCN_MODE *Mode)
{
    ULONG Parameters[4] = { 0 };

    Parameters[0] = Mode->PixelClock * 10;
    Parameters[1] = (ATOM_COMBOPHY_PLL0 + Dcn->Encoder) | (Dcn->EncoderObject & 0xFF) << 8 | DcnEncoderMode(Mode) << 16;
    Parameters[2] = Dcn->Pipe;
    return AtomExecute(&Dcn->Atom, AtomSetPixelClock, Parameters, RTL_NUMBER_OF(Parameters));
}

static
BOOLEAN
DcnSetupEncoder(
    _In_ PDCN_DEVICE Dcn,
    _In_ const DCN_MODE *Mode)
{
    ULONG Parameters[3] = { 0 };

    Parameters[0] = Dcn->FrontEnd | ATOM_ENCODER_STREAM_SETUP << 8 | DcnEncoderMode(Mode) << 16 | TMDS_LANES << 24;
    Parameters[1] = Mode->PixelClock / 10;
    Parameters[2] = ATOM_PANEL_8BIT_PER_COLOR;
    if (!AtomExecute(&Dcn->Atom, AtomDigEncoderControl, Parameters, RTL_NUMBER_OF(Parameters)))
        return FALSE;

    /* TODO: AVI info frame, without which a monitor may assume limited range colour in HDMI mode */
    if (Mode->Hdmi)
    {
        DcnUpdate(Dcn, HDMI_CONTROL(Dcn->FrontEnd), HDMI_CONTROL_MASK, HDMI_CONTROL_PLAIN_24_BIT);
        DcnUpdate(Dcn, HDMI_VBI_PACKET_CONTROL(Dcn->FrontEnd), HDMI_VBI_MASK, HDMI_VBI_NULL_AND_GC);
        DcnUpdate(Dcn, HDMI_GC(Dcn->FrontEnd), HDMI_GC_AVMUTE, 0);
    }
    DcnUpdate(Dcn, DIG_BE_CNTL(Dcn->Encoder), DIG_MODE_MASK, Mode->Hdmi ? DIG_MODE_HDMI : DIG_MODE_DVI);
    return TRUE;
}

VOID
DcnSetBlank(
    _In_ PDCN_DEVICE Dcn,
    _In_ BOOLEAN Blank)
{
    DcnUpdate(Dcn, OTG_BLANK_CONTROL(Dcn->Pipe), OTG_BLANK_DATA_EN | OTG_BLANK_DE_MODE, Blank ? OTG_BLANK_DATA_EN : 0);
}

static
BOOLEAN
DcnStop(
    _In_ PDCN_DEVICE Dcn)
{
    BOOLEAN Drained;
    BOOLEAN Idle;

    DcnSetBlank(Dcn, TRUE);
    DcnUpdate(Dcn, HUBP_CNTL(Dcn->Pipe), HUBP_BLANK_EN | HUBP_TTU_DISABLE, HUBP_BLANK_EN | HUBP_TTU_DISABLE);
    Drained = DcnWait(Dcn, HUBP_CNTL(Dcn->Pipe), HUBP_NO_OUTSTANDING_REQ, HUBP_NO_OUTSTANDING_REQ, 100);

    DcnUpdate(Dcn, OTG_CONTROL(Dcn->Pipe), OTG_MASTER_EN | OTG_DISABLE_POINT, OTG_DISABLE_POINT);
    DcnUpdate(Dcn, VTG_CONTROL(Dcn->Pipe), VTG_ENABLE, 0);
    Idle = DcnWait(Dcn, OTG_CLOCK_CONTROL(Dcn->Pipe), OTG_BUSY, 0, 100);
    return DcnTransmitterControl(Dcn, ATOM_TRANSMITTER_DISABLE, &Dcn->Current) && Drained && Idle;
}

static
BOOLEAN
DcnStart(
    _In_ PDCN_DEVICE Dcn,
    _In_ const DCN_MODE *Mode)
{
    ULONG FrameTime = (ULONG)((ULONGLONG)(Mode->Values[ModeHTotal] + 1) * (Mode->Values[ModeVTotal] + 1) * 1000 /
                              Mode->PixelClock);
    ULONG Frame;
    ULONG Index;

    DcnUpdate(Dcn, OPTC_INPUT_CLOCK_CONTROL(Dcn->Pipe), OPTC_CLOCK_ENABLE, OPTC_CLOCK_ENABLE);
    if (!DcnWait(Dcn, OPTC_INPUT_CLOCK_CONTROL(Dcn->Pipe), OPTC_CLOCK_ON, OPTC_CLOCK_ON, 10))
        return FALSE;
    DcnUpdate(Dcn, OTG_CLOCK_CONTROL(Dcn->Pipe), OTG_CLOCK_ENABLE, OTG_CLOCK_ENABLE);
    if (!DcnWait(Dcn, OTG_CLOCK_CONTROL(Dcn->Pipe), OTG_CLOCK_ON, OTG_CLOCK_ON, 10))
        return FALSE;

    if (!DcnSetPixelClock(Dcn, Mode))
        return FALSE;
    for (Index = 0; Index < ModeRegisterCount; Index++)
        DcnUpdate(Dcn, DcnModeRegister(Dcn, Index), DcnFields[Index].Mask, Mode->Values[Index]);

    /* Writing the address, low half last, makes the pipe take the new surface settings */
    DcnWrite(Dcn, HUBP_ADDRESS_HIGH(Dcn->Pipe), DcnRead(Dcn, HUBP_ADDRESS_HIGH(Dcn->Pipe)));
    DcnWrite(Dcn, HUBP_ADDRESS(Dcn->Pipe), DcnRead(Dcn, HUBP_ADDRESS(Dcn->Pipe)));

    if (!DcnSetupEncoder(Dcn, Mode) || !DcnTransmitterControl(Dcn, ATOM_TRANSMITTER_ENABLE, Mode))
        return FALSE;

    DcnUpdate(Dcn, VTG_CONTROL(Dcn->Pipe), VTG_ENABLE, VTG_ENABLE);
    DcnUpdate(Dcn, OTG_CONTROL(Dcn->Pipe), OTG_MASTER_EN | OTG_DISABLE_POINT, OTG_MASTER_EN | OTG_DISABLE_POINT);
    DcnDelay(Dcn, 2 * FrameTime);

    DcnUpdate(Dcn, HUBP_CNTL(Dcn->Pipe), HUBP_BLANK_EN | HUBP_TTU_DISABLE, 0);
    DcnDelay(Dcn, 2 * FrameTime);
    DcnUpdate(Dcn, HUBP_CNTL(Dcn->Pipe), HUBP_UNDERFLOW_CLEAR, HUBP_UNDERFLOW_CLEAR);
    DcnUpdate(Dcn, HUBP_CNTL(Dcn->Pipe), HUBP_UNDERFLOW_CLEAR, 0);
    DcnUpdate(Dcn, OPTC_INPUT_GLOBAL_CONTROL(Dcn->Pipe), OPTC_UNDERFLOW_CLEAR, OPTC_UNDERFLOW_CLEAR);
    DcnUpdate(Dcn, OPTC_INPUT_GLOBAL_CONTROL(Dcn->Pipe), OPTC_UNDERFLOW_CLEAR, 0);
    DcnSetBlank(Dcn, FALSE);

    Frame = DcnRead(Dcn, OTG_FRAME_COUNT(Dcn->Pipe)) & OTG_FRAME_COUNT_MASK;
    DcnDelay(Dcn, 4 * FrameTime);
    return (DcnRead(Dcn, OTG_FRAME_COUNT(Dcn->Pipe)) & OTG_FRAME_COUNT_MASK) != Frame &&
           (DcnRead(Dcn, DIG_BE_EN_CNTL(Dcn->Encoder)) & DIG_ENABLE) != 0 &&
           (DcnRead(Dcn, HUBP_CNTL(Dcn->Pipe)) & HUBP_UNDERFLOW_STATUS) == 0 &&
           (DcnRead(Dcn, OPTC_INPUT_GLOBAL_CONTROL(Dcn->Pipe)) & OPTC_UNDERFLOW_OCCURRED) == 0;
}

NTSTATUS
DcnSetMode(
    _Inout_ PDCN_DEVICE Dcn,
    _In_ const DCN_MODE *Mode)
{
    ASSERT(Mode->Width != 0);
    ASSERT(Mode->PixelClock != 0);

    if (RtlEqualMemory(Mode, &Dcn->Current, sizeof(*Mode)))
        return STATUS_SUCCESS;

    if (DcnStop(Dcn) && DcnStart(Dcn, Mode))
    {
        Dcn->Current = *Mode;
        return STATUS_SUCCESS;
    }

    DcnStop(Dcn);
    if (!DcnStart(Dcn, &Dcn->Current))
        return STATUS_DEVICE_HARDWARE_ERROR;
    return STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE_MODE;
}
