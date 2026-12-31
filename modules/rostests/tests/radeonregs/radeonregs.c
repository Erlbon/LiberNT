/*
 * PROJECT:     LiberNT tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads, and never writes, the display registers of a Renoir Radeon and saves what the firmware left running
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include <stdarg.h>
#include <ntstrsafe.h>

#define RADEON_VENDOR 0x1002
#define RADEON_RENOIR 0x1636

/* Register numbers and fields: AMD's MIT-licensed dcn_2_1_0_offset.h, dcn_2_1_0_sh_mask.h and renoir_ip_offset.h */
#define DCN_REGISTER(Index) ((0x34C0 + (Index)) * sizeof(ULONG))
#define DCN_MAP_SIZE 0x20000

#define DC_IP_REQUEST_CNTL DCN_REGISTER(0x00B2)
#define DOMAIN_PG_STATUS(Pipe) DCN_REGISTER(0x0081 + (Pipe) * 4)
#define HUBP_SURFACE_CONFIG(Pipe) DCN_REGISTER(0x05E5 + (Pipe) * 0xDC)
#define HUBP_VIEWPORT_DIMENSION(Pipe) DCN_REGISTER(0x05EA + (Pipe) * 0xDC)
#define HUBP_CNTL(Pipe) DCN_REGISTER(0x05F3 + (Pipe) * 0xDC)
#define HUBP_SURFACE_PITCH(Pipe) DCN_REGISTER(0x0607 + (Pipe) * 0xDC)
#define HUBP_SURFACE_ADDRESS(Pipe) DCN_REGISTER(0x060A + (Pipe) * 0xDC)
#define HUBP_SURFACE_ADDRESS_HIGH(Pipe) DCN_REGISTER(0x060B + (Pipe) * 0xDC)
#define OPTC_DATA_SOURCE_SELECT(Timing) DCN_REGISTER(0x1ACB + (Timing) * 0x10)
#define OTG_H_TOTAL(Timing) DCN_REGISTER(0x1B2A + (Timing) * 0x80)
#define OTG_H_BLANK(Timing) DCN_REGISTER(0x1B2B + (Timing) * 0x80)
#define OTG_H_SYNC(Timing) DCN_REGISTER(0x1B2C + (Timing) * 0x80)
#define OTG_V_TOTAL(Timing) DCN_REGISTER(0x1B2F + (Timing) * 0x80)
#define OTG_V_BLANK(Timing) DCN_REGISTER(0x1B36 + (Timing) * 0x80)
#define OTG_V_SYNC(Timing) DCN_REGISTER(0x1B37 + (Timing) * 0x80)
#define OTG_CONTROL(Timing) DCN_REGISTER(0x1B41 + (Timing) * 0x80)
#define OTG_FRAME_COUNT(Timing) DCN_REGISTER(0x1B4C + (Timing) * 0x80)
#define HPD_INT_STATUS(Pin) DCN_REGISTER(0x1F14 + (Pin) * 8)
#define DIG_FE_CNTL(Encoder) DCN_REGISTER(0x2068 + (Encoder) * 0x100)
#define DIG_BE_CNTL(Encoder) DCN_REGISTER(0x20AF + (Encoder) * 0x100)
#define DIG_BE_EN_CNTL(Encoder) DCN_REGISTER(0x20B0 + (Encoder) * 0x100)
#define DMCUB_CNTL DCN_REGISTER(0x32A0)

#define PIPE_COUNT 4
#define TIMING_COUNT 4
#define ENCODER_COUNT 5

#define PG_STATUS_STATE(Value) ((Value) >> 30)
#define OTG_MASTER_EN 0x00000001
#define OTG_FRAME_COUNT_MASK 0x00FFFFFF
#define LOW_FIELD(Value) ((Value) & 0x7FFF)
#define HIGH_FIELD(Value) (((Value) >> 16) & 0x7FFF)
#define DMCUB_ENABLE 0x00010000
#define DMCUB_SOFT_RESET 0x00020000

C_ASSERT(DMCUB_CNTL + sizeof(ULONG) <= DCN_MAP_SIZE);
C_ASSERT(DIG_BE_EN_CNTL(ENCODER_COUNT - 1) + sizeof(ULONG) <= DCN_MAP_SIZE);

static CHAR Report[8192];
static SIZE_T ReportLength;
static PUCHAR Registers;

static
VOID
Print(
    _In_ PCSTR Format,
    ...)
{
    va_list Arguments;
    size_t Length;

    ASSERT(ReportLength < sizeof(Report));
    va_start(Arguments, Format);
    RtlStringCbVPrintfA(Report + ReportLength, sizeof(Report) - ReportLength, Format, Arguments);
    va_end(Arguments);
    if (NT_SUCCESS(RtlStringCbLengthA(Report + ReportLength, sizeof(Report) - ReportLength, &Length)))
        ReportLength += Length;
}

static
ULONG
ReadRegister(
    _In_ ULONG Offset)
{
    ASSERT(Registers != NULL);
    ASSERT(Offset % sizeof(ULONG) == 0);
    ASSERT(Offset <= DCN_MAP_SIZE - sizeof(ULONG));
    return READ_REGISTER_ULONG((PULONG)(Registers + Offset));
}

static
BOOLEAN
ReadConfig(
    _In_ ULONG Bus,
    _In_ PCI_SLOT_NUMBER Slot,
    _In_ ULONG Offset,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    return HalGetBusDataByOffset(PCIConfiguration, Bus, Slot.u.AsULONG, Buffer, Offset, Length) == Length;
}

static
BOOLEAN
FindCard(
    _Out_ PULONG Bus,
    _Out_ PPCI_SLOT_NUMBER Slot)
{
    ULONG Index;
    USHORT Ids[2];

    for (*Bus = 0; *Bus < PCI_MAX_BRIDGE_NUMBER + 1; (*Bus)++)
    {
        for (Index = 0; Index < PCI_MAX_DEVICES * PCI_MAX_FUNCTION; Index++)
        {
            Slot->u.AsULONG = 0;
            Slot->u.bits.DeviceNumber = Index / PCI_MAX_FUNCTION;
            Slot->u.bits.FunctionNumber = Index % PCI_MAX_FUNCTION;
            if (ReadConfig(*Bus, *Slot, 0, Ids, sizeof(Ids)) && Ids[0] == RADEON_VENDOR && Ids[1] == RADEON_RENOIR)
                return TRUE;
        }
    }

    return FALSE;
}

static
BOOLEAN
IsPoweredOn(
    _In_ ULONG Bus,
    _In_ PCI_SLOT_NUMBER Slot,
    _In_ const PCI_COMMON_HEADER *Config)
{
    PCI_PM_CAPABILITY Power;
    UCHAR Offset = Config->u.type0.CapabilitiesPtr & ~3;
    ULONG Left;

    if (!(Config->Status & PCI_STATUS_CAPABILITIES_LIST))
        return FALSE;

    for (Left = 48; Left != 0 && Offset >= PCI_COMMON_HDR_LENGTH; Left--)
    {
        if (!ReadConfig(Bus, Slot, Offset, &Power.Header, sizeof(Power.Header)))
            return FALSE;
        if (Power.Header.CapabilityID == PCI_CAPABILITY_ID_POWER_MANAGEMENT)
            return ReadConfig(Bus, Slot, Offset, &Power, sizeof(Power)) && Power.PMCSR.ControlStatus.PowerState == 0;
        Offset = Power.Header.Next & ~3;
    }

    return FALSE;
}

static
NTSTATUS
MapCard(VOID)
{
    PCI_COMMON_HEADER Config;
    PCI_SLOT_NUMBER Slot;
    PHYSICAL_ADDRESS Address;
    ULONG Bus;
    ULONG Bar;

    if (!FindCard(&Bus, &Slot))
    {
        Print("There is no Radeon 1002:1636 in this PC. No card was touched.\r\n");
        return STATUS_NO_SUCH_DEVICE;
    }

    if (!ReadConfig(Bus, Slot, 0, &Config, sizeof(Config)))
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    Bar = Config.u.type0.BaseAddresses[5];
    Print("Radeon 1002:1636 at %lu:%lu.%lu, revision 0x%X, command 0x%04X, register BAR 0x%08lX\r\n",
          Bus, (ULONG)Slot.u.bits.DeviceNumber, (ULONG)Slot.u.bits.FunctionNumber, Config.RevisionID, Config.Command, Bar);

    /* The size of a BAR cannot be read without writing to it. A BAR that holds the whole range is aligned to it. */
    if (PCI_CONFIGURATION_TYPE(&Config) != PCI_DEVICE_TYPE || !(Config.Command & PCI_ENABLE_MEMORY_SPACE) ||
        (Bar & (PCI_ADDRESS_IO_SPACE | PCI_ADDRESS_MEMORY_TYPE_MASK)) != 0 || (Bar & PCI_ADDRESS_MEMORY_ADDRESS_MASK) == 0 ||
        (Bar & PCI_ADDRESS_MEMORY_ADDRESS_MASK & (DCN_MAP_SIZE - 1)) != 0)
    {
        Print("The register window is not usable. No register was read.\r\n");
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    if (!IsPoweredOn(Bus, Slot, &Config))
    {
        Print("The card is not known to be fully powered. No register was read.\r\n");
        return STATUS_DEVICE_POWERED_OFF;
    }

    Address.QuadPart = Bar & PCI_ADDRESS_MEMORY_ADDRESS_MASK;
    Registers = MmMapIoSpace(Address, DCN_MAP_SIZE, MmNonCached);
    return Registers != NULL ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static
VOID
ReportOutputs(VOID)
{
    static const PCSTR Modes[] = { "mode 0", "DisplayPort", "DVI", "HDMI", "mode 4", "DisplayPort MST", "mode 6", "mode 7" };
    ULONG Index;
    ULONG Control;
    ULONG Enable;
    ULONG Hpd;

    for (Index = 0; Index < ENCODER_COUNT; Index++)
    {
        Hpd = ReadRegister(HPD_INT_STATUS(Index));
        Print("Hot plug pin %lu: 0x%08lX, %s\r\n", Index + 1, Hpd, (Hpd & 2) ? "connected" : "nothing connected");
    }

    for (Index = 0; Index < ENCODER_COUNT; Index++)
    {
        Control = ReadRegister(DIG_BE_CNTL(Index));
        Enable = ReadRegister(DIG_BE_EN_CNTL(Index));
        Print("Output encoder %c: %s, control 0x%08lX, enable 0x%08lX",
              'A' + (CHAR)Index, (Enable & 1) ? "on" : "off", Control, Enable);
        if (Enable & 1)
        {
            Print(", %s, hot plug pin %lu, front end mask 0x%02lX",
                  Modes[(Control >> 16) & 7], ((Control >> 28) & 7) + 1, (Control >> 8) & 0x7F);
        }
        Print("\r\n");
    }
}

static
VOID
ReportFrontEnds(VOID)
{
    ULONG Used = 0;
    ULONG Index;
    ULONG Value;

    for (Index = 0; Index < ENCODER_COUNT; Index++)
    {
        if (ReadRegister(DIG_BE_EN_CNTL(Index)) & 1)
            Used |= (ReadRegister(DIG_BE_CNTL(Index)) >> 8) & 0x7F;
    }

    for (Index = 0; Index < ENCODER_COUNT; Index++)
    {
        if (!(Used & (1 << Index)))
            continue;
        Value = ReadRegister(DIG_FE_CNTL(Index));
        Print("Front end %c: 0x%08lX, fed by timing generator %lu\r\n", 'A' + (CHAR)Index, Value, Value & 7);
    }
}

static
VOID
ReportTimings(VOID)
{
    ULONG Frames[TIMING_COUNT] = { 0 };
    ULONG Control[TIMING_COUNT];
    ULONGLONG Start[TIMING_COUNT] = { 0 };
    ULONGLONG Elapsed;
    LARGE_INTEGER Second;
    ULONG Index;
    ULONG HTotal, HBlank, HSync, VTotal, VBlank, VSync;

    for (Index = 0; Index < TIMING_COUNT; Index++)
    {
        Control[Index] = ReadRegister(OTG_CONTROL(Index));
        if (Control[Index] & OTG_MASTER_EN)
        {
            Start[Index] = KeQueryInterruptTime();
            Frames[Index] = ReadRegister(OTG_FRAME_COUNT(Index));
        }
    }

    Second.QuadPart = -10000000;
    KeDelayExecutionThread(KernelMode, FALSE, &Second);

    for (Index = 0; Index < TIMING_COUNT; Index++)
    {
        Print("Timing generator %lu: %s, control 0x%08lX\r\n",
              Index, (Control[Index] & OTG_MASTER_EN) ? "on" : "off", Control[Index]);
        if (!(Control[Index] & OTG_MASTER_EN))
            continue;

        Elapsed = KeQueryInterruptTime() - Start[Index];
        Frames[Index] = (ReadRegister(OTG_FRAME_COUNT(Index)) - Frames[Index]) & OTG_FRAME_COUNT_MASK;
        HTotal = ReadRegister(OTG_H_TOTAL(Index));
        HBlank = ReadRegister(OTG_H_BLANK(Index));
        HSync = ReadRegister(OTG_H_SYNC(Index));
        VTotal = ReadRegister(OTG_V_TOTAL(Index));
        VBlank = ReadRegister(OTG_V_BLANK(Index));
        VSync = ReadRegister(OTG_V_SYNC(Index));
        Print("  %lux%lu inside %lux%lu, %lu frames in %lu ms\r\n",
              LOW_FIELD(HBlank) - HIGH_FIELD(HBlank), LOW_FIELD(VBlank) - HIGH_FIELD(VBlank),
              LOW_FIELD(HTotal) + 1, LOW_FIELD(VTotal) + 1, Frames[Index], (ULONG)(Elapsed / 10000));
        Print("  horizontal blank 0x%08lX, sync 0x%08lX; vertical blank 0x%08lX, sync 0x%08lX; source 0x%08lX\r\n",
              HBlank, HSync, VBlank, VSync, ReadRegister(OPTC_DATA_SOURCE_SELECT(Index)));
    }
}

static
VOID
ReportPipes(VOID)
{
    ULONG Index;
    ULONG Power;
    ULONG Size;
    ULONG Format;

    for (Index = 0; Index < PIPE_COUNT; Index++)
    {
        Power = ReadRegister(DOMAIN_PG_STATUS(Index));
        if (PG_STATUS_STATE(Power) != 0)
        {
            Print("Picture pipe %lu: powered down, status 0x%08lX, not read\r\n", Index, Power);
            continue;
        }

        Size = ReadRegister(HUBP_VIEWPORT_DIMENSION(Index));
        Format = ReadRegister(HUBP_SURFACE_CONFIG(Index));
        Print("Picture pipe %lu: powered, control 0x%08lX, %lux%lu, format %lu, pitch 0x%08lX, address 0x%08lX%08lX\r\n",
              Index, ReadRegister(HUBP_CNTL(Index)), Size & 0x3FFF, (Size >> 16) & 0x3FFF, Format & 0x7F,
              ReadRegister(HUBP_SURFACE_PITCH(Index)), ReadRegister(HUBP_SURFACE_ADDRESS_HIGH(Index)),
              ReadRegister(HUBP_SURFACE_ADDRESS(Index)));
    }
}

static
NTSTATUS
ReportCard(VOID)
{
    NTSTATUS Status;
    ULONG Value;

    Status = MapCard();
    if (!NT_SUCCESS(Status))
        return Status;

    Value = ReadRegister(DC_IP_REQUEST_CNTL);
    if (Value == MAXULONG)
    {
        Print("The display registers do not answer. Nothing else was read.\r\n");
        Status = STATUS_DEVICE_NOT_CONNECTED;
    }
    else
    {
        Value = ReadRegister(DMCUB_CNTL);
        Print("Display firmware processor: 0x%08lX, %s%s\r\n", Value, (Value & DMCUB_ENABLE) ? "enabled" : "not enabled",
              (Value & DMCUB_SOFT_RESET) ? ", held in reset" : "");
        ReportOutputs();
        ReportFrontEnds();
        ReportTimings();
        ReportPipes();
    }

    MmUnmapIoSpace(Registers, DCN_MAP_SIZE);
    Registers = NULL;
    return Status;
}

static
NTSTATUS
SaveReport(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\SystemRoot\\radeonregs.txt");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Result;
    NTSTATUS Status;
    HANDLE File;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateFile(&File, GENERIC_WRITE | SYNCHRONIZE, &Attributes, &Result, NULL, FILE_ATTRIBUTE_NORMAL, 0,
                          FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ZwWriteFile(File, NULL, NULL, NULL, &Result, Report, (ULONG)ReportLength, NULL, NULL);
    ZwClose(File);
    return Status;
}

static DRIVER_UNLOAD Unload;

static
VOID
NTAPI
Unload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS Status;
    NTSTATUS SaveStatus;

    UNREFERENCED_PARAMETER(RegistryPath);
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    DriverObject->DriverUnload = Unload;
    Status = ReportCard();
    SaveStatus = SaveReport();
    return NT_SUCCESS(Status) ? SaveStatus : Status;
}
