/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     AMD display miniport: monitor data, mode values and mode changes against a made-up card
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include <hostcheck.h>
#include "drivers/directx/amddcn/atom.c"
#include "drivers/directx/amddcn/edid.c"
#include "drivers/directx/amddcn/dcn.c"

#define ROM_HEADER 0x50
#define COMMANDS 0x80
#define DATAS 0x140
#define PROGRAMS 0x200
#define OBJECTS 0x300
#define CONTROLLER 0x380
#define IMAGE_SIZE 0x400

/* Where the made-up BIOS programs leave their parameters */
#define SCRATCH_TRANSMITTER 0x10
#define SCRATCH_CLOCK 0x18
#define SCRATCH_ENCODER 0x20

static UCHAR Image[IMAGE_SIZE];
static UCHAR Edid[2 * EDID_BLOCK_SIZE];
static ULONG Registers[0x17000];
static DCN_DEVICE Dcn;
static ULONGLONG Now, RunningSince;
static ULONG PixelClock, Writes, UnderflowClock, Starts, Stops, Disorder;
static BOOLEAN MonitorPresent;

static struct
{
    BOOLEAN Clock, Data, Pull, Active, Sending, Addressed;
    ULONG Bits;
    UCHAR Shift, Offset;
    ULONG Bytes;
} Slave;

static VOID Put(ULONG Offset, ULONG Value, ULONG Bytes)
{
    while (Bytes--)
    {
        Image[Offset++] = (UCHAR)Value;
        Value >>= 8;
    }
}

static BOOLEAN Running(VOID)
{
    return Registers[OTG_CONTROL(0)] & OTG_MASTER_EN;
}

static ULONGLONG Pixels(VOID)
{
    return (Now - RunningSince) * PixelClock / 1000;
}

static VOID SlaveSignal(BOOLEAN Clock, BOOLEAN Master)
{
    BOOLEAN Data = Master && !Slave.Pull;

    if (Slave.Clock && Clock && Slave.Data != Data)
    {
        Slave.Active = !Data && MonitorPresent;
        Slave.Sending = Slave.Addressed = Slave.Pull = FALSE;
        Slave.Bits = 0;
        Slave.Bytes = 0;
    }
    else if (Slave.Active && !Slave.Clock && Clock)
    {
        Slave.Bits++;
        if (!Slave.Sending && Slave.Bits <= 8)
            Slave.Shift = (UCHAR)(Slave.Shift << 1 | Data);
        else if (Slave.Sending && Slave.Bits == 9 && Data)
            Slave.Active = FALSE;
    }
    else if (Slave.Clock && !Clock)
    {
        Slave.Pull = FALSE;
        if (Slave.Active && Slave.Bits == 8 && !Slave.Sending)
        {
            if (Slave.Bytes == 0)
                Slave.Addressed = (Slave.Shift & 0xFE) == 0xA0;
            else
                Slave.Offset = Slave.Shift;
            Slave.Pull = Slave.Addressed;
        }
        if (Slave.Active && Slave.Bits == 9)
        {
            Slave.Bits = 0;
            if (Slave.Bytes++ == 0 && (Slave.Shift & 1))
                Slave.Sending = TRUE;
            if (Slave.Sending)
                Slave.Shift = Edid[Slave.Offset++];
        }
        if (Slave.Active && Slave.Sending && Slave.Bits < 8)
            Slave.Pull = !(Slave.Shift >> (7 - Slave.Bits) & 1);
    }
    Slave.Clock = Clock;
    Slave.Data = Master && !Slave.Pull;
}

static ULONG ReadFake(PATOM_CONTEXT Context, ULONG Register)
{
    ULONG Total = ((Registers[OTG(0x1B2A, 0)] & 0x7FFF) + 1) * ((Registers[OTG(0x1B2F, 0)] & 0x7FFF) + 1);

    HOST_CHECK(Context == &Dcn.Atom);
    HOST_CHECK(Register < RTL_NUMBER_OF(Registers));
    if (Register >= RTL_NUMBER_OF(Registers))
        return MAXULONG;

    if (Register == OTG_CONTROL(0))
        return Registers[Register] | (Running() ? OTG_CURRENT_MASTER_EN : 0);
    if (Register == OTG_FRAME_COUNT(0) && Running())
        return (ULONG)(Pixels() / Total + 0xFFFFFE) & OTG_FRAME_COUNT_MASK;
    if (Register == OTG_STATUS_POSITION(0) && Running())
        return (ULONG)(Pixels() % Total) / ((Registers[OTG(0x1B2A, 0)] & 0x7FFF) + 1);
    if (Register == HUBP_CNTL(0))
        return Registers[Register] | (Registers[Register] & HUBP_BLANK_EN ? HUBP_NO_OUTSTANDING_REQ : 0);
    if (Register == OPTC_INPUT_CLOCK_CONTROL(0))
        return Registers[Register] | (Registers[Register] & 2 ? OPTC_CLOCK_ON : 0);
    if (Register == OTG_CLOCK_CONTROL(0))
        return Registers[Register] | (Registers[Register] & 1 ? OTG_CLOCK_ON : 0) | (Running() ? OTG_BUSY : 0);
    if (Register == OPTC_INPUT_GLOBAL_CONTROL(0) && PixelClock == UnderflowClock)
        return Registers[Register] | OPTC_UNDERFLOW_OCCURRED;
    if (Register == DDC_Y(2))
        return (Slave.Clock ? DDC_CLOCK : 0) | (Slave.Data ? DDC_DATA : 0);
    return Registers[Register];
}

static VOID WriteFake(PATOM_CONTEXT Context, ULONG Register, ULONG Value)
{
    BOOLEAN WasRunning = Running();

    HOST_CHECK(Context == &Dcn.Atom);
    HOST_CHECK(Register < RTL_NUMBER_OF(Registers));
    if (Register >= RTL_NUMBER_OF(Registers))
        return;

    Writes++;
    if (Register == OPTC_INPUT_GLOBAL_CONTROL(0))
        Value &= ~OPTC_UNDERFLOW_OCCURRED;
    Registers[Register] = Value;
    if (!WasRunning && Running())
        RunningSince = Now;

    /* The timing may only change while the generator stands still, and the clock while the transmitter is off */
    if (Running() && Register == OTG(0x1B2A, 0))
        Disorder++;
    if (Register == SCRATCH_CLOCK)
    {
        Disorder += Running() || (Registers[DIG_BE_EN_CNTL(2)] & DIG_ENABLE);
        PixelClock = Value / 10;
    }
    if (Register == SCRATCH_TRANSMITTER)
    {
        Disorder += Running();
        Registers[DIG_BE_EN_CNTL(2)] = Value >> 8 & 0xFF;
        if (Value >> 8 & 0xFF)
            Starts++;
        else
            Stops++;
    }
    if (Register == DDC_EN(2) && (Registers[DDC_MASK(2)] & (DDC_CLOCK | DDC_DATA)) == (DDC_CLOCK | DDC_DATA))
        SlaveSignal(!(Value & DDC_CLOCK), !(Value & DDC_DATA));
}

static VOID DelayFake(PATOM_CONTEXT Context, ULONG Microseconds)
{
    HOST_CHECK(Context == &Dcn.Atom);
    Now += Microseconds;
}

static ULONGLONG TimeFake(PVOID Owner)
{
    HOST_CHECK(Owner == &Now);
    return Now;
}

static VOID PutProgram(ULONG Offset, ULONG Command, ULONG Content, ULONG Scratch)
{
    ULONG Index;
    ULONG Code = Offset + 6;

    Put(COMMANDS + 4 + Command * 2, Offset, 2);
    for (Index = 0; Index < 3; Index++, Code += 5)
    {
        /* Move parameter Index into register Scratch + Index */
        Put(Code, 1 | SpaceParameter << 8, 2);
        Put(Code + 2, Scratch + Index, 2);
        Put(Code + 4, Index, 1);
    }
    Put(Code++, 91, 1);
    Put(Offset, Code - Offset, 2);
    Put(Offset + 2, 1 | Content << 8, 2);
}

/* The state the read-only probe found on a Radeon 1002:1636 rev 0xD9 with a 1080p television on transmitter C */
static VOID SetUpCard(VOID)
{
    RtlZeroMemory(Image, sizeof(Image));
    Put(0, 0xAA55, 2);
    Put(ATOM_ROM_HEADER_POINTER, ROM_HEADER, 2);
    Put(ROM_HEADER + 4, 0x4D4F5441, 4);
    Put(ROM_HEADER + ATOM_ROM_COMMAND_TABLE, COMMANDS, 2);
    Put(ROM_HEADER + ATOM_ROM_DATA_TABLE, DATAS, 2);
    Put(COMMANDS, 4 + 82 * 2, 2);
    Put(DATAS, 4 + 34 * 2, 2);
    PutProgram(PROGRAMS, AtomDigEncoderControl, 5, SCRATCH_ENCODER);
    PutProgram(PROGRAMS + 0x40, AtomSetPixelClock, 7, SCRATCH_CLOCK);
    PutProgram(PROGRAMS + 0x80, AtomDig1TransmitterControl, 6, SCRATCH_TRANSMITTER);

    /* Two outputs: HDMI on transmitter A, HDMI on transmitter C with DDC line 3 and hot plug pin 3 */
    Put(DATAS + 4 + ATOM_DATA_DISPLAY_OBJECTS * 2, OBJECTS, 2);
    Put(OBJECTS, 0x60, 2);
    Put(OBJECTS + 6, 2, 1);
    Put(OBJECTS + 8, 0x320C, 2);
    Put(OBJECTS + 8 + 2, 0x40, 2);
    Put(OBJECTS + 8 + 6, 0x211E, 2);
    Put(OBJECTS + 24, 0x330C, 2);
    Put(OBJECTS + 24 + 2, 0x40, 2);
    Put(OBJECTS + 24 + 6, 0x2120, 2);
    Put(OBJECTS + 0x40, ATOM_RECORD_I2C | 4 << 8 | 0x92 << 16, 4);
    Put(OBJECTS + 0x44, ATOM_RECORD_HPD | 4 << 8 | 3 << 16, 4);
    Put(OBJECTS + 0x48, ATOM_RECORD_END, 2);
    Put(DATAS + 4 + ATOM_DATA_DISPLAY_CONTROLLER * 2, CONTROLLER, 2);
    Put(CONTROLLER, 0x38, 2);
    Put(CONTROLLER + 12, 4800, 2);

    RtlZeroMemory(Registers, sizeof(Registers));
    Registers[DMCUB_CNTL] = 0x00020000;
    Registers[OTG_CONTROL(0)] = 0x80011301;
    Registers[OTG(0x1B2A, 0)] = 2199;
    Registers[OTG(0x1B2B, 0)] = 0x00C00840;
    Registers[OTG(0x1B2C, 0)] = 0x002C0000;
    Registers[OTG(0x1B2F, 0)] = 1124;
    Registers[OTG(0x1B30, 0)] = 1124;
    Registers[OTG(0x1B31, 0)] = 1124;
    Registers[OTG(0x1B36, 0)] = 0x00290461;
    Registers[OTG(0x1B37, 0)] = 0x00050000;
    Registers[OTG_CLOCK_CONTROL(0)] = 3;
    Registers[OPTC_INPUT_CLOCK_CONTROL(0)] = 3;
    Registers[OPTC_DATA_SOURCE_SELECT(0)] = 0x0000F000;
    Registers[HUBP_CNTL(0)] = 0x000F0002;
    Registers[HUBP_SURFACE_CONFIG(0)] = 8;
    Registers[HUBP(0x05EA, 0)] = 1080 << 16 | 1920;
    Registers[HUBP(0x0607, 0)] = 1920;
    Registers[HUBP_ADDRESS_HIGH(0)] = 0xF4;
    Registers[FB_LOCATION_BASE] = 0xF400;
    Registers[DCN_REGISTER(0x0D03)] = 1080 << 16 | 1920;
    Registers[DIG_BE_CNTL(2)] = 0x20020400;
    Registers[DIG_BE_EN_CNTL(2)] = 0x00000101;
    Registers[DIG_FE_CNTL(2)] = 0x01000000;
    Registers[GLOBAL_TIMER_CNTL] = 0x1000;
    Registers[CLK_DISPLAY_COUNT] = 7000;
    Registers[CLK_PIPE_COUNT] = 7000;
    Registers[CLK_FABRIC_COUNT] = 4000;

    Now = 1000000;
    RunningSince = 0;
    PixelClock = 148500;
    UnderflowClock = 0;
    Writes = Starts = Stops = Disorder = 0;
    MonitorPresent = TRUE;
    RtlZeroMemory(&Slave, sizeof(Slave));
    Slave.Clock = Slave.Data = TRUE;

    RtlZeroMemory(&Dcn, sizeof(Dcn));
    HOST_CHECK(AtomInitialize(&Dcn.Atom, Image, sizeof(Image)));
    Dcn.Atom.ReadRegister = ReadFake;
    Dcn.Atom.WriteRegister = WriteFake;
    Dcn.Atom.Delay = DelayFake;
    Dcn.Atom.Owner = &Now;
    Dcn.QueryTime = TimeFake;
}

static VOID Seal(PUCHAR Block)
{
    ULONG Index;

    Block[EDID_BLOCK_SIZE - 1] = 0;
    for (Index = 0; Index < EDID_BLOCK_SIZE - 1; Index++)
        Block[EDID_BLOCK_SIZE - 1] -= Block[Index];
}

/* An HDMI monitor of 2560x1440 whose extension adds 1080p at 60 and 120 Hz and takes 300 MHz */
static VOID SetUpEdid(VOID)
{
    static const UCHAR Header[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    static const UCHAR Native[18] =
        { 0x5E, 0x5E, 0x00, 0xA0, 0xA0, 0xA0, 0x29, 0x50, 0x30, 0x20, 0x35, 0x00, 0x55, 0x50, 0x21, 0x00, 0x00, 0x1A };
    static const UCHAR Blocks[] =
        { 0x42, 0x90, 0x3F, 0x67, 0x03, 0x0C, 0x00, 0x10, 0x00, 0x00, 0x3C };

    RtlZeroMemory(Edid, sizeof(Edid));
    RtlCopyMemory(Edid, Header, sizeof(Header));
    Edid[EDID_ESTABLISHED] = 0x21;
    Edid[EDID_ESTABLISHED + 1] = 0x08;
    RtlFillMemory(&Edid[EDID_STANDARD], 16, 0x01);
    Edid[EDID_STANDARD] = 0x81;
    Edid[EDID_STANDARD + 1] = 0x80;
    RtlCopyMemory(&Edid[EDID_DETAILED], Native, sizeof(Native));
    Edid[EDID_EXTENSIONS] = 1;
    Seal(Edid);

    Edid[128] = CTA_TAG;
    Edid[129] = 3;
    Edid[130] = CTA_DATA_BLOCKS + sizeof(Blocks);
    RtlCopyMemory(&Edid[132], Blocks, sizeof(Blocks));
    Seal(&Edid[128]);
}

static const DISPLAY_TIMING *FindTiming(const EDID_MODES *Modes, ULONG Width, ULONG Height, ULONG Refresh)
{
    ULONG Index;

    for (Index = 0; Index < Modes->Count; Index++)
    {
        if (Modes->Timings[Index].HActive == Width && Modes->Timings[Index].VActive == Height &&
            (DisplayTimingRefresh(&Modes->Timings[Index]) + 500) / 1000 == Refresh)
        {
            return &Modes->Timings[Index];
        }
    }
    return NULL;
}

static VOID TestEdid(VOID)
{
    EDID_MODES Modes;
    const DISPLAY_TIMING *Timing;
    PUCHAR Copy;
    ULONG Index;
    ULONG Bit;

    SetUpEdid();
    HOST_CHECK(EdidParse(Edid, sizeof(Edid), &Modes));
    HOST_CHECK(Modes.Hdmi);
    HOST_CHECK(Modes.MaxPixelClock == 300000);
    HOST_CHECK(Modes.PreferredWidth == 2560 && Modes.PreferredHeight == 1440);
    HOST_CHECK(Modes.Count == 7);
    Timing = FindTiming(&Modes, 2560, 1440, 60);
    HOST_CHECK(Timing != NULL && Timing->PixelClock == 241580 && Timing->HTotal == 2720 && Timing->VTotal == 1481);
    HOST_CHECK(Timing != NULL && Timing->HFront == 48 && Timing->HSync == 32 && Timing->VFront == 3 && Timing->VSync == 5);
    HOST_CHECK(Timing != NULL && Timing->HPositive && !Timing->VPositive);
    HOST_CHECK(FindTiming(&Modes, 1920, 1080, 60) != NULL);
    HOST_CHECK(FindTiming(&Modes, 1920, 1080, 120) != NULL);
    HOST_CHECK(FindTiming(&Modes, 1280, 1024, 60) != NULL);
    HOST_CHECK(FindTiming(&Modes, 1024, 768, 60) != NULL);

    /* Without the extension there is nothing that allows HDMI signals */
    HOST_CHECK(EdidParse(Edid, EDID_BLOCK_SIZE, &Modes));
    HOST_CHECK(!Modes.Hdmi && Modes.MaxPixelClock == 165000);
    HOST_CHECK(!EdidParse(Edid, EDID_BLOCK_SIZE - 1, &Modes));

    /* Any damaged bit is caught by the checksum; with the checksum repaired nothing may be read out of bounds */
    Copy = malloc(sizeof(Edid));
    for (Index = 0; Index < sizeof(Edid); Index++)
    {
        for (Bit = 0; Bit < 8; Bit++)
        {
            RtlCopyMemory(Copy, Edid, sizeof(Edid));
            Copy[Index] ^= 1 << Bit;
            HOST_CHECK(!EdidBlockIsValid(Copy + (Index & 128), Index < 128));
            Seal(Copy);
            Seal(Copy + 128);
            EdidParse(Copy, sizeof(Edid), &Modes);
            HOST_CHECK(Modes.Count <= EDID_MAX_TIMINGS);
            for (Timing = Modes.Timings; Timing < Modes.Timings + Modes.Count; Timing++)
            {
                HOST_CHECK(Timing->HTotal > Timing->HActive + Timing->HFront + Timing->HSync);
                HOST_CHECK(Timing->VTotal > Timing->VActive + Timing->VFront + Timing->VSync);
            }
        }
    }
    free(Copy);
}

static VOID TestOpenAndRead(VOID)
{
    UCHAR Read[sizeof(Edid)];
    EDID_MODES Modes;
    DCN_MODE Mode;
    ULONG Mask;

    SetUpCard();
    SetUpEdid();
    Registers[DDC_MASK(2)] = Mask = 0x0F410040;
    HOST_CHECK(DcnOpen(&Dcn) == STATUS_SUCCESS);
    HOST_CHECK(Writes == 0);
    HOST_CHECK(Dcn.Pipe == 0 && Dcn.Encoder == 2 && Dcn.FrontEnd == 2 && Dcn.DdcLine == 2 && Dcn.HotPlugPin == 3);
    HOST_CHECK(Dcn.ReferenceClock == 48000 && Dcn.DisplayClock == 700000 && Dcn.SurfaceOffset == 0);
    HOST_CHECK(Dcn.Firmware.Width == 1920 && Dcn.Firmware.Height == 1080 && !Dcn.Firmware.Hdmi);
    HOST_CHECK(Dcn.Firmware.PixelClock > 148400 && Dcn.Firmware.PixelClock < 148600);

    HOST_CHECK(DcnReadEdid(&Dcn, Read, sizeof(Read)) == sizeof(Read));
    HOST_CHECK(RtlEqualMemory(Read, Edid, sizeof(Edid)));
    HOST_CHECK(Registers[DDC_MASK(2)] == Mask && Registers[DDC_EN(2)] == 0);
    HOST_CHECK(Slave.Clock && Slave.Data);

    /* The timing values worked out for 1080p60 are the ones the firmware had put in the card */
    HOST_CHECK(EdidParse(Read, sizeof(Read), &Modes));
    HOST_CHECK(DcnComputeMode(&Dcn, FindTiming(&Modes, 1920, 1080, 60), &Modes, &Mode));
    HOST_CHECK(RtlEqualMemory(&Mode.Values[ModeHTotal], &Dcn.Firmware.Values[ModeHTotal],
                              (ModeVSyncPolarity + 1) * sizeof(ULONG)));
    HOST_CHECK(Mode.Values[ModeViewportSize] == Dcn.Firmware.Values[ModeViewportSize]);
    HOST_CHECK(DcnModePitch(&Mode) == 1920);
    HOST_CHECK(DcnModePitch(&Dcn.Firmware) == 1920);
    HOST_CHECK(Mode.Values[ModeHubpControl] == 0);
    HOST_CHECK(!Mode.Hdmi);

    /* 48 MHz over 148.5 MHz: 620.6 reference clocks per picture line, 711.1 per whole line */
    HOST_CHECK(Mode.Values[ModeLineDelivery] == 620);
    HOST_CHECK(Mode.Values[ModeDstDimensions] == 182044);
    HOST_CHECK(Mode.Values[ModeRefToPixel] == 169466);
    HOST_CHECK(Mode.Values[ModeRequestDeliveryPre] == 20500);
    HOST_CHECK(Mode.Values[ModeBlankOffset0] == (41 << 16 | 62));
    HOST_CHECK(Mode.Values[ModeVStartup] == 44);
    HOST_CHECK(Mode.Values[ModeVtg] == (1121 << 16 | 2));

    MonitorPresent = FALSE;
    HOST_CHECK(DcnReadEdid(&Dcn, Read, sizeof(Read)) == 0);
}

static VOID TestLimits(VOID)
{
    DISPLAY_TIMING Uhd60 = { 594000, 3840, 176, 88, 4400, 2160, 8, 10, 2250, TRUE, TRUE };
    DISPLAY_TIMING Tight = { 148500, 1920, 88, 44, 2200, 1080, 1, 1, 1083, TRUE, TRUE };
    EDID_MODES Modes;
    DCN_MODE Mode;
    const DISPLAY_TIMING *Native;

    SetUpCard();
    SetUpEdid();
    HOST_CHECK(DcnOpen(&Dcn) == STATUS_SUCCESS);
    HOST_CHECK(EdidParse(Edid, sizeof(Edid), &Modes));
    Native = FindTiming(&Modes, 2560, 1440, 60);
    HOST_CHECK(DcnComputeMode(&Dcn, Native, &Modes, &Mode) && Mode.Hdmi);
    HOST_CHECK(!DcnComputeMode(&Dcn, &Tight, &Modes, &Mode));

    Modes.MaxPixelClock = 600000;
    HOST_CHECK(!DcnComputeMode(&Dcn, &Uhd60, &Modes, &Mode));
    Modes.MaxPixelClock = 240000;
    HOST_CHECK(!DcnComputeMode(&Dcn, Native, &Modes, &Mode));
    Modes.MaxPixelClock = 300000;
    Modes.Hdmi = FALSE;
    HOST_CHECK(!DcnComputeMode(&Dcn, Native, &Modes, &Mode));
    Modes.Hdmi = TRUE;
    Dcn.DisplayClock = 240000;
    HOST_CHECK(!DcnComputeMode(&Dcn, Native, &Modes, &Mode));
    Dcn.DisplayClock = 700000;
    Dcn.FabricClock = 50000;
    HOST_CHECK(!DcnComputeMode(&Dcn, Native, &Modes, &Mode));
}

static VOID TestSetMode(VOID)
{
    EDID_MODES Modes;
    DCN_MODE Mode;
    DCN_MODE Seen;
    ULONG Before;

    SetUpCard();
    SetUpEdid();
    HOST_CHECK(DcnOpen(&Dcn) == STATUS_SUCCESS);
    HOST_CHECK(EdidParse(Edid, sizeof(Edid), &Modes));
    HOST_CHECK(DcnComputeMode(&Dcn, FindTiming(&Modes, 2560, 1440, 60), &Modes, &Mode));

    HOST_CHECK(DcnSetMode(&Dcn, &Mode) == STATUS_SUCCESS);
    HOST_CHECK(Disorder == 0 && Starts == 1 && Stops == 1);
    HOST_CHECK(PixelClock == 241580);
    DcnReadMode(&Dcn, &Seen);
    HOST_CHECK(RtlEqualMemory(Seen.Values, Mode.Values, sizeof(Mode.Values)) && Seen.Hdmi);
    HOST_CHECK(Running() && (Registers[VTG_CONTROL(0)] & VTG_ENABLE));
    HOST_CHECK((Registers[HUBP_CNTL(0)] & (HUBP_BLANK_EN | HUBP_TTU_DISABLE | HUBP_UNDERFLOW_CLEAR)) == 0);
    HOST_CHECK((Registers[OTG_BLANK_CONTROL(0)] & OTG_BLANK_DATA_EN) == 0);
    HOST_CHECK(Registers[HUBP_ADDRESS_HIGH(0)] == 0xF4 && Registers[HUBP_ADDRESS(0)] == 0);

    /* Transmitter C, HDMI, four lanes, pin 3; then PLL C, object 0x20, generator 0; then front end C, 8 bits a colour */
    HOST_CHECK(Registers[SCRATCH_TRANSMITTER] == 0x04030102 && Registers[SCRATCH_TRANSMITTER + 1] == 24158);
    HOST_CHECK((Registers[SCRATCH_TRANSMITTER + 2] & 0xFFFF) == 3);
    HOST_CHECK(Registers[SCRATCH_CLOCK] == 2415800 && Registers[SCRATCH_CLOCK + 1] == 0x00032016);
    HOST_CHECK(Registers[SCRATCH_CLOCK + 2] == 0);
    HOST_CHECK(Registers[SCRATCH_ENCODER] == 0x04030F02 && Registers[SCRATCH_ENCODER + 1] == 24158);
    HOST_CHECK(Registers[SCRATCH_ENCODER + 2] == 2);

    Before = Writes;
    HOST_CHECK(DcnSetMode(&Dcn, &Mode) == STATUS_SUCCESS);
    HOST_CHECK(Writes == Before);

    /* Back to what the firmware had set, to the last register */
    HOST_CHECK(DcnSetMode(&Dcn, &Dcn.Firmware) == STATUS_SUCCESS);
    DcnReadMode(&Dcn, &Seen);
    HOST_CHECK(RtlEqualMemory(Seen.Values, Dcn.Firmware.Values, sizeof(Seen.Values)) && !Seen.Hdmi);
    HOST_CHECK(Disorder == 0);
}

static VOID TestFailedModeIsUndone(VOID)
{
    EDID_MODES Modes;
    DCN_MODE Mode;
    DCN_MODE Seen;

    SetUpCard();
    SetUpEdid();
    HOST_CHECK(DcnOpen(&Dcn) == STATUS_SUCCESS);
    HOST_CHECK(EdidParse(Edid, sizeof(Edid), &Modes));
    HOST_CHECK(DcnComputeMode(&Dcn, FindTiming(&Modes, 2560, 1440, 60), &Modes, &Mode));

    /* The picture runs dry */
    UnderflowClock = 241580;
    HOST_CHECK(DcnSetMode(&Dcn, &Mode) == STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE_MODE);
    DcnReadMode(&Dcn, &Seen);
    HOST_CHECK(RtlEqualMemory(Seen.Values, Dcn.Firmware.Values, sizeof(Seen.Values)) && !Seen.Hdmi);
    HOST_CHECK(Running() && PixelClock == Dcn.Firmware.PixelClock && Dcn.Current.Width == 1920);
    HOST_CHECK((Registers[OTG_BLANK_CONTROL(0)] & OTG_BLANK_DATA_EN) == 0);
    HOST_CHECK(Disorder == 0);

    /* A BIOS program that cannot be run */
    UnderflowClock = 0;
    Image[PROGRAMS + 0x40 + 6] = 0xFF;
    HOST_CHECK(DcnSetMode(&Dcn, &Mode) == STATUS_DEVICE_HARDWARE_ERROR);
    HOST_CHECK(Dcn.Current.Width == 1920);
}

static VOID TestRefusals(VOID)
{
    static const struct
    {
        ULONG Register;
        ULONG Value;
    } Cases[] =
    {
        { DMCUB_CNTL, DMCUB_ENABLE },
        { OTG_CONTROL(1), OTG_CURRENT_MASTER_EN },
        { OTG_CONTROL(0), 0 },
        { DIG_BE_EN_CNTL(0), DIG_ENABLE },
        { DIG_BE_CNTL(2), 0x20000400 },
        { DIG_BE_CNTL(2), 0x20020600 },
        { DIG_FE_CNTL(2), 0x01000001 },
        { HUBP_CNTL(0), 0x000F0012 },
        { HUBP_SURFACE_CONFIG(0), 10 },
        { HUBP_TILING_CONFIG(0), 9 },
        { OPTC_DATA_SOURCE_SELECT(0), 0x00001001 },
        { DCN_REGISTER(0x0D03), 720 << 16 | 1280 },
        { FB_LOCATION_BASE, 0xF401 },
        { CLK_DISPLAY_COUNT, 0 },
        { GLOBAL_TIMER_CNTL, 0 },
    };
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Cases); Index++)
    {
        SetUpCard();
        Registers[Cases[Index].Register] = Cases[Index].Value;
        HOST_CHECK(DcnOpen(&Dcn) == STATUS_NOT_SUPPORTED);
        HOST_CHECK(Writes == 0);
    }

    /* A BIOS whose picture clock program has another interface, and one that lists no such output */
    SetUpCard();
    Put(PROGRAMS + 0x40 + 3, 8, 1);
    HOST_CHECK(DcnOpen(&Dcn) == STATUS_NOT_SUPPORTED);
    SetUpCard();
    Put(OBJECTS + 24 + 6, 0x2220, 2);
    HOST_CHECK(DcnOpen(&Dcn) == STATUS_NOT_SUPPORTED);
    HOST_CHECK(Writes == 0);
}

int main(void)
{
    TestEdid();
    TestOpenAndRead();
    TestLimits();
    TestSetMode();
    TestFailedModeIsUndone();
    TestRefusals();
    return HOST_CHECK_DONE();
}
