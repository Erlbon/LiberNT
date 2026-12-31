/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Radeon register report: reads only the right, powered card, skips unpowered pipes and never writes
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include <hostcheck.h>

static ULONG ReadFakeRegister(volatile ULONG *Register);
static VOID WriteFakeRegister(volatile ULONG *Register, ULONG Value);
#undef READ_REGISTER_ULONG
#undef WRITE_REGISTER_ULONG
#define READ_REGISTER_ULONG ReadFakeRegister
#define WRITE_REGISTER_ULONG WriteFakeRegister
#include "modules/rostests/tests/radeonregs/radeonregs.c"

#define CARD_BUS 11
#define CARD_BAR 0xFCB00000

static ULONG Card[DCN_MAP_SIZE / sizeof(ULONG)];
static UCHAR Config[256];
static ULONG Reads, Mapped, Unmapped, Frame;
static CHAR Saved[sizeof(Report) + 1];

static ULONG ReadFakeRegister(volatile ULONG *Register)
{
    ULONG Index = (ULONG)(Register - Card);
    ULONG Pipe;

    HOST_CHECK(Mapped == Unmapped + 1);
    HOST_CHECK(Index < RTL_NUMBER_OF(Card));
    Reads++;
    for (Pipe = 0; Pipe < PIPE_COUNT; Pipe++)
    {
        if (Index >= 0x34C0 + 0x5E5 + Pipe * 0xDC && Index < 0x34C0 + 0x5E5 + (Pipe + 1) * 0xDC)
            HOST_CHECK((Card[0x34C0 + 0x81 + Pipe * 4] >> 30) == 0);
    }
    if (Index == 0x34C0 + 0x1BCC)
        return (0xFFFFF0 + 60 * Frame++) & 0xFFFFFF;
    return Card[Index];
}

static VOID WriteFakeRegister(volatile ULONG *Register, ULONG Value)
{
    HOST_CHECK(FALSE);
}

ULONG NTAPI HalGetBusDataByOffset(BUS_DATA_TYPE Type, ULONG Bus, ULONG Slot, PVOID Data, ULONG Offset, ULONG Length)
{
    HOST_CHECK(Type == PCIConfiguration && Offset + Length <= sizeof(Config));
    if (Bus != CARD_BUS)
        return 0;
    if (Slot != 0)
    {
        RtlFillMemory(Data, Length, 0xFF);
        return sizeof(USHORT);
    }
    RtlCopyMemory(Data, Config + Offset, Length);
    return Length;
}

PVOID NTAPI MmMapIoSpace(PHYSICAL_ADDRESS Address, SIZE_T Size, MEMORY_CACHING_TYPE Type)
{
    HOST_CHECK(Address.QuadPart == CARD_BAR && Size == sizeof(Card) && Type == MmNonCached);
    Mapped++;
    return Card;
}

VOID NTAPI MmUnmapIoSpace(PVOID Address, SIZE_T Size)
{
    HOST_CHECK(Address == Card && Size == sizeof(Card));
    Unmapped++;
}

NTSTATUS NTAPI ZwCreateFile(PHANDLE File, ACCESS_MASK Access, POBJECT_ATTRIBUTES Attributes, PIO_STATUS_BLOCK Result,
                            PLARGE_INTEGER Size, ULONG FileAttributes, ULONG Share, ULONG Disposition, ULONG Options,
                            PVOID Ea, ULONG EaLength)
{
    *File = (HANDLE)1;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ZwWriteFile(HANDLE File, HANDLE Event, PIO_APC_ROUTINE Apc, PVOID Context, PIO_STATUS_BLOCK Result,
                           PVOID Buffer, ULONG Length, PLARGE_INTEGER Offset, PULONG Key)
{
    HOST_CHECK(Length != 0 && Length < sizeof(Saved));
    RtlCopyMemory(Saved, Buffer, Length);
    Saved[Length] = 0;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ZwClose(HANDLE File)
{
    return STATUS_SUCCESS;
}

static VOID Set(ULONG Index, ULONG Value)
{
    Card[0x34C0 + Index] = Value;
}

static VOID BuildCard(VOID)
{
    PPCI_COMMON_HEADER Header = (PPCI_COMMON_HEADER)Config;

    RtlZeroMemory(Config, sizeof(Config));
    Header->VendorID = 0x1002;
    Header->DeviceID = 0x1636;
    Header->Command = PCI_ENABLE_MEMORY_SPACE;
    Header->Status = PCI_STATUS_CAPABILITIES_LIST;
    Header->u.type0.BaseAddresses[5] = CARD_BAR;
    Header->u.type0.CapabilitiesPtr = 0x48;
    Config[0x48] = 9;
    Config[0x49] = 0x50;
    Config[0x50] = PCI_CAPABILITY_ID_POWER_MANAGEMENT;

    RtlZeroMemory(Card, sizeof(Card));
    Set(0x32A0, 0x10000);
    Set(0x1F14 + 2 * 8, 2);
    Set(0x20AF + 2 * 0x100, 0x20030400);
    Set(0x20B0 + 2 * 0x100, 1);
    Set(0x2068 + 2 * 0x100, 1);
    Set(0x1BC1, 1);
    Set(0x1BAA, 2199);
    Set(0x1BAB, (192 << 16) | 2112);
    Set(0x1BAF, 1124);
    Set(0x1BB6, (41 << 16) | 1121);
    Set(0x81, 0x80000000);
    Set(0x85, 0);
    Set(0x89, 0x80000000);
    Set(0x8D, 0x80000000);
    Set(0x5EA + 0xDC, (1080 << 16) | 1920);
    Set(0x5E5 + 0xDC, 8);
    Set(0x60A + 0xDC, 0x00100000);
    Set(0x60B + 0xDC, 0xF4);
}

static NTSTATUS Run(VOID)
{
    DRIVER_OBJECT Driver = { 0 };
    NTSTATUS Status;

    Reads = Mapped = Unmapped = Frame = 0;
    ReportLength = 0;
    Saved[0] = 0;
    Status = DriverEntry(&Driver, NULL);
    HOST_CHECK(Mapped == Unmapped);
    HOST_CHECK(Driver.DriverUnload != NULL);
    HOST_CHECK(Saved[0] != 0);
    return Status;
}

static VOID CheckRefused(VOID)
{
    HOST_CHECK(!NT_SUCCESS(Run()));
    HOST_CHECK(Reads == 0 && Mapped == 0);
    BuildCard();
}

int main(void)
{
    PPCI_COMMON_HEADER Header = (PPCI_COMMON_HEADER)Config;

    BuildCard();
    HOST_CHECK(Run() == STATUS_SUCCESS);
    HOST_CHECK(strstr(Saved, "at 11:0.0") != NULL);
    HOST_CHECK(strstr(Saved, "0x00010000, enabled\r\n") != NULL);
    HOST_CHECK(strstr(Saved, "Hot plug pin 3: 0x00000002, connected") != NULL);
    HOST_CHECK(strstr(Saved, "Output encoder C: on") != NULL);
    HOST_CHECK(strstr(Saved, "HDMI, hot plug pin 3, front end mask 0x04") != NULL);
    HOST_CHECK(strstr(Saved, "Front end C: 0x00000001, fed by timing generator 1") != NULL);
    HOST_CHECK(strstr(Saved, "1920x1080 inside 2200x1125, 60 frames") != NULL);
    HOST_CHECK(strstr(Saved, "Picture pipe 0: powered down") != NULL);
    HOST_CHECK(strstr(Saved, "1920x1080, format 8") != NULL);
    HOST_CHECK(strstr(Saved, "address 0x000000F400100000") != NULL);

    Header->DeviceID = 0x1638;
    CheckRefused();
    Header->Command = 0;
    CheckRefused();
    Header->u.type0.BaseAddresses[5] = 0;
    CheckRefused();
    Header->u.type0.BaseAddresses[5] = CARD_BAR | PCI_TYPE_64BIT;
    CheckRefused();
    Header->u.type0.BaseAddresses[5] = CARD_BAR + 0x10000;
    CheckRefused();
    Config[0x54] = 3;
    CheckRefused();
    Config[0x51] = 0x48;
    Config[0x50] = 9;
    CheckRefused();

    RtlFillMemory(Card, sizeof(Card), 0xFF);
    HOST_CHECK(Run() == STATUS_DEVICE_NOT_CONNECTED);
    HOST_CHECK(Reads == 1);
    return HOST_CHECK_DONE();
}
