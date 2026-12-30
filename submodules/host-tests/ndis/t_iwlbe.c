/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Start-up of an Intel Wi-Fi 7 BE201 by iwlbe against a model of the card
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/network/dd/iwlbe/iwlbe.h"
#include <hostrt.h>

static ULONG ReadRegister(volatile ULONG *Register);
static VOID WriteRegister(volatile ULONG *Register, ULONG Value);

#undef READ_REGISTER_ULONG
#undef WRITE_REGISTER_ULONG
#define READ_REGISTER_ULONG ReadRegister
#define WRITE_REGISTER_ULONG WriteRegister

#include "drivers/network/dd/iwlbe/iwlbe_hw.c"
static NTSTATUS NTAPI UnusedDriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath);
#define DriverEntry UnusedDriverEntry
#include "drivers/network/dd/iwlbe/iwlbe.c"
#undef DriverEntry

#define ARENA_SIZE  0x1000000
#define ARENA_PA    0xFFA03000ULL   /* page aligned only, and the blocks run across 4 GB */

static UCHAR Registers[0x4000];
static UCHAR Arena[ARENA_SIZE] __attribute__((aligned(4096)));
static ULONG ArenaUsed;
static LONG SharedBlocks, AllocationsLeft, Mappings, DmaHandles;

static UCHAR File[0x300000];
static ULONG FileLength;

/* The card */
static ULONG Csr[0x4000 / 4], PrphRead, PrphWrite, WfpmControl, Chick, Boots, DmaActive, EarlyDoorbells, OwnAttempts;
static BOOLEAN Booted;
static struct
{
    ULONG HwRev, RfId, CnvId, CrfId, OtpConfig, Strap[2], Otp[2];
    ULONG BusyAttempts;         /* how often the management engine refuses to hand the card over */
    BOOLEAN Dead, NoLoad, NoMessage, OnlyMsix;
    USHORT WrongId, Status;
    ULONG OtherPackets;
} Card;

static WCHAR Report[600], OpenedFile[128];
static CHAR ReportText[600];

static PVOID FromPa(ULONGLONG Pa, ULONG Length)
{
    if (Pa < ARENA_PA || Pa + Length > ARENA_PA + ARENA_SIZE)
        HostFail("the card was given the address %#lx", (unsigned long)Pa);
    HOST_CHECK_MSG(Pa >> 32 == (Pa + Length - 1) >> 32, "a block crosses 4 GB");
    return Arena + (Pa - ARENA_PA);
}

static ULONGLONG Csr64(ULONG Register)
{
    return Csr[Register / 4] | (ULONGLONG)Csr[Register / 4 + 1] << 32;
}

static ULONG File32(ULONG Offset)
{
    ULONG Value;

    memcpy(&Value, File + Offset, 4);
    return Value;
}

/* What the boot ROM does with the context: every section has to be where the scratch area says, as the file has it */
static VOID Boot(VOID)
{
    const UCHAR *Context = FromPa(Csr64(0x118), 104), *Scratch;
    ULONGLONG ScratchPa, Address, Images[3] = { 124 + 512, 124, 124 + 1024 };
    ULONG Offset, Size, Part = 0, Index = 0, Sections = 0, Wrong = 0, i;

    HOST_CHECK(Csr[0] & 0x00400000);
    HOST_CHECK(Csr[0] & 2);
    HOST_CHECK(Csr[0x24 / 4] & 0x00100000);
    HOST_CHECK(Csr[0x2C / 4] == 0x01010101 && Chick == 0x01000000 && !Csr[0x0C / 4]);
    HOST_CHECK(Csr[0xA8 / 4] == 0x800FFFFF && Csr[0x240 / 4] == 0xFFFF0000);

    memcpy(&ScratchPa, Context + 88, 8);
    HOST_CHECK(*(const USHORT *)(Context + 68) == 4 && *(const USHORT *)(Context + 70) == 12);
    HOST_CHECK(*(const ULONG *)(Context + 96) == 124 + 3 * 512);
    for (i = 8; i <= 60; i += i == 40 ? 12 : 8)
    {
        memcpy(&Address, Context + i, 8);
        if (i != 40)
            FromPa(Address, 4096 / 4);
    }
    Scratch = FromPa(ScratchPa, 1724);
    HOST_CHECK(*(const USHORT *)Scratch == (USHORT)(Card.HwRev | 1) && *(const USHORT *)(Scratch + 4) == 1724 / 4);
    HOST_CHECK(*(const ULONG *)(Scratch + 8) == 0x000F0000 && !*(const ULONG *)(Scratch + 12));

    for (Offset = 88; Offset < FileLength; Offset += 8 + ((Size + 3) & ~3))
    {
        Size = File32(Offset + 4);
        if (File32(Offset) == 52)
        {
            HOST_CHECK(Csr[0x128 / 4] == Size && !memcmp(FromPa(Csr64(0x120), Size), File + Offset + 8, Size));
        }
        else if (File32(Offset) == 19)
        {
            if (File32(Offset + 8) == 0xFFFFCCCC || File32(Offset + 8) == 0xAAAABBBB)
            {
                memcpy(&Address, Scratch + Images[Part++] + 8 * Index, 8);
                Wrong += Address != 0;
                Index = 0;
                continue;
            }
            memcpy(&Address, Scratch + Images[Part] + 8 * Index++, 8);
            Wrong += memcmp(FromPa(Address, Size - 4), File + Offset + 12, Size - 4) != 0;
            Sections++;
        }
    }
    HOST_CHECK_MSG(Part == 2 && Sections == 70 && !Wrong, "%u sections, %u wrong", Sections, Wrong);

    Boots++;
    DmaActive = TRUE;
    if (!Card.NoLoad)
    {
        Booted = TRUE;
        Csr[(Card.OnlyMsix ? 0x2808 : 0x08) / 4] |= 1;
    }
}

/* The firmware's messages, once it has buffers to put them in */
static VOID Deliver(ULONG WritePointer)
{
    const UCHAR *Context = FromPa(Csr64(0x118), 104);
    ULONGLONG ScratchPa, FreePa, UsedPa, ClosedPa, BufferPa;
    UCHAR *Buffer;
    ULONG i;

    HOST_CHECK(WritePointer && !(WritePointer & 7) && WritePointer < 4096);
    if (!Booted)
    {
        EarlyDoorbells++;
        return;
    }
    if (Card.NoMessage)
        return;
    memcpy(&ScratchPa, Context + 88, 8);
    memcpy(&ClosedPa, Context + 16, 8);
    memcpy(&UsedPa, Context + 60, 8);
    memcpy(&FreePa, (PUCHAR)FromPa(ScratchPa, 1724) + 48, 8);
    HOST_CHECK(!(FreePa & 0xFFFF) && !(UsedPa & 0x3FFF));

    for (i = 0; i <= Card.OtherPackets; i++)
    {
        const UCHAR *Entry = (const UCHAR *)FromPa(FreePa, 65536) + 16 * i;

        memcpy(&BufferPa, Entry + 8, 8);
        Buffer = FromPa(BufferPa, 4096);
        memset(Buffer, 0xEE, 4096);
        /* A short message comes first in every buffer */
        *(PULONG)Buffer = 4 + 61;
        Buffer[4] = 0x77;
        *(PULONG)(Buffer + 128) = 0x55550000;
        if (i == Card.OtherPackets)
        {
            *(PULONG)(Buffer + 128) = 4 + 152;
            Buffer[128 + 4] = 1;
            Buffer[128 + 5] = i & 1;
            memset(Buffer + 128 + 8, 0, 152);
            *(PUSHORT)(Buffer + 128 + 8) = Card.Status;
            *(PULONG)(Buffer + 128 + 8 + 116) = 0x0520;
            *(PULONG)(Buffer + 320) = 0x55550000;
        }
        /* A driver that trusts a wrong number would find a good message behind its buffers */
        if (Card.WrongId)
            memcpy(FromPa(BufferPa + (Card.WrongId - 1) * 4096, 4096), Buffer, 4096);
        *(PUSHORT)((PUCHAR)FromPa(UsedPa, 16384) + 4 * i) = Card.WrongId ? Card.WrongId : *(const USHORT *)Entry;
    }
    *(PUSHORT)FromPa(ClosedPa, 2) = (USHORT)i;
}

static ULONG ReadPrph(VOID)
{
    HOST_CHECK((Csr[0x24 / 4] & 0x00300000) == 0x00300000);
    switch (PrphRead)
    {
        case 0x03D03030: return WfpmControl;
        case 0x03A2B800: HOST_CHECK(WfpmControl & 0x80000000); return Card.CrfId;
        case 0x03A200B0: HOST_CHECK(WfpmControl & 0x80000000); return Card.CnvId;
        case 0x03D03098: return Card.OtpConfig;
        case 0x03D038C0: return 0x11;
        case 0x03D038C4: return 0x22;
        case 0x03D0338C: return 0x33;
        case 0x03D05C18: return 0x44;
    }
    HostFail("the driver read the unknown address %#x", PrphRead);
}

static ULONG ReadRegister(volatile ULONG *Register)
{
    ULONG Offset = (ULONG)((PUCHAR)Register - Registers);

    if (Card.Dead)
        return 0xFFFFFFFF;
    switch (Offset)
    {
        case 0x28: return Card.HwRev;
        case 0x9C: return Card.RfId;
        case 0x30: case 0x34: return Card.Otp[(Offset - 0x30) / 4];
        case 0x38: case 0x3C: return Card.Strap[(Offset - 0x38) / 4];
        case 0x450: return ReadPrph();
    }
    return Csr[Offset / 4];
}

static VOID WriteRegister(volatile ULONG *Register, ULONG Value)
{
    ULONG Offset = (ULONG)((PUCHAR)Register - Registers);

    if (Card.Dead)
        return;
    switch (Offset)
    {
        case 0x000:
            if ((Value & 0x00400000) && !(Csr[0] & 0x00400000) && OwnAttempts++ < Card.BusyAttempts)
                Value &= ~0x00400000;
            break;
        case 0x008: case 0x010: case 0x2808:
            Csr[Offset / 4] &= ~Value;
            return;
        case 0x024:
            if (Value & 0x80000000)
            {
                memset(Csr, 0, sizeof(Csr));
                Csr[0x24 / 4] = 0x08000000;
                Booted = FALSE;
                DmaActive = FALSE;
                return;
            }
            Value = Value & 0x40 ? Value | 0x00100000 : Value & ~0x00100000;
            if (Value & 0x20000000)
            {
                Value |= 0x10000000;
                DmaActive = FALSE;
            }
            if ((Value & 0x80) && !(Csr[Offset / 4] & 0x80))
            {
                Csr[Offset / 4] = Value;
                Boot();
                return;
            }
            break;
        case 0x130:
            HOST_CHECK(Booted && Value == 3);
            Csr[(Card.OnlyMsix ? 0x2808 : 0x08) / 4] |= 4;
            return;
        case 0x444: PrphWrite = Value; return;
        case 0x448: PrphRead = Value; return;
        case 0x44C:
            HOST_CHECK((Csr[0x24 / 4] & 0x00300000) == 0x00300000);
            if (PrphWrite == 0x03D03030)
                WfpmControl = Value;
            else if (PrphWrite == 0x03D05C00)
                Chick = Value;
            else
                HostFail("the driver wrote the unknown address %#x", PrphWrite);
            return;
        case 0x460:
            HOST_CHECK((Value & 0xFFFF0000) == 512 << 16);
            Deliver(Value & 0xFFFF);
            return;
    }
    Csr[Offset / 4] = Value;
}

/* NDIS and the kernel */
VOID NTAPI NdisMSleep(ULONG Microseconds)
{
    HOST_CHECK(HostIrql == PASSIVE_LEVEL);
}

VOID NTAPI NdisMAllocateSharedMemory(NDIS_HANDLE Adapter, ULONG Length, BOOLEAN Cached, PVOID *Va, PNDIS_PHYSICAL_ADDRESS Pa)
{
    *Va = NULL;
    if (!AllocationsLeft--)
        return;
    if (ArenaUsed + Length > ARENA_SIZE)
        HostFail("the arena is full");
    *Va = Arena + ArenaUsed;
    Pa->QuadPart = ARENA_PA + ArenaUsed;
    ArenaUsed += (Length + 4095) & ~4095;
    SharedBlocks++;
}

VOID NTAPI NdisMFreeSharedMemory(NDIS_HANDLE Adapter, ULONG Length, BOOLEAN Cached, PVOID Va, NDIS_PHYSICAL_ADDRESS Pa)
{
    HOST_CHECK((ULONGLONG)Pa.QuadPart - ARENA_PA == (ULONGLONG)((PUCHAR)Va - Arena));
    HOST_CHECK_MSG(!DmaActive, "memory is freed while the card uses it");
    SharedBlocks--;
}

NDIS_STATUS NTAPI NdisMSetMiniportAttributes(NDIS_HANDLE Adapter, PNDIS_MINIPORT_ADAPTER_ATTRIBUTES Attributes)
{
    return NDIS_STATUS_SUCCESS;
}

NDIS_STATUS NTAPI NdisMRegisterScatterGatherDma(NDIS_HANDLE Adapter, PNDIS_SG_DMA_DESCRIPTION Description, PNDIS_HANDLE Handle)
{
    HOST_CHECK(Description->Flags == NDIS_SG_DMA_64_BIT_ADDRESS);
    *Handle = &DmaHandles;
    DmaHandles++;
    return NDIS_STATUS_SUCCESS;
}

VOID NTAPI NdisMDeregisterScatterGatherDma(NDIS_HANDLE Handle)
{
    HOST_CHECK(Handle == &DmaHandles && !SharedBlocks);
    DmaHandles--;
}

NDIS_STATUS NTAPI NdisMMapIoSpace(PVOID *Va, NDIS_HANDLE Adapter, NDIS_PHYSICAL_ADDRESS Pa, UINT Length)
{
    HOST_CHECK(Pa.QuadPart == 0x6000000000 && Length == sizeof(Registers));
    *Va = Registers;
    Mappings++;
    return NDIS_STATUS_SUCCESS;
}

VOID NTAPI NdisMUnmapIoSpace(NDIS_HANDLE Adapter, PVOID Va, UINT Length)
{
    Mappings--;
}

NDIS_STATUS NTAPI NdisOpenConfigurationEx(PNDIS_CONFIGURATION_OBJECT Object, PNDIS_HANDLE Configuration)
{
    *Configuration = Report;
    return NDIS_STATUS_SUCCESS;
}

VOID NTAPI NdisWriteConfiguration(PNDIS_STATUS Status, NDIS_HANDLE Configuration, PNDIS_STRING Keyword, PNDIS_CONFIGURATION_PARAMETER Value)
{
    ULONG i;

    HOST_CHECK(Value->ParameterType == NdisParameterString && Value->ParameterData.StringData.Length < sizeof(Report));
    for (i = 0; i < Value->ParameterData.StringData.Length / sizeof(WCHAR); i++)
        ReportText[i] = (CHAR)Value->ParameterData.StringData.Buffer[i];
    ReportText[i] = 0;
    *Status = NDIS_STATUS_SUCCESS;
}

VOID NTAPI NdisCloseConfiguration(NDIS_HANDLE Configuration) { }
NDIS_STATUS NTAPI NdisMRegisterMiniportDriver(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath, NDIS_HANDLE Context,
                                              PNDIS_MINIPORT_DRIVER_CHARACTERISTICS Characteristics, PNDIS_HANDLE Handle) { return NDIS_STATUS_FAILURE; }
VOID NTAPI NdisMDeregisterMiniportDriver(NDIS_HANDLE Handle) { }

NTSTATUS NTAPI ZwCreateFile(PHANDLE Handle, ACCESS_MASK Access, POBJECT_ATTRIBUTES Attributes, PIO_STATUS_BLOCK IoStatus, PLARGE_INTEGER AllocationSize,
                            ULONG FileAttributes, ULONG ShareAccess, ULONG Disposition, ULONG Options, PVOID EaBuffer, ULONG EaLength)
{
    static const WCHAR Shipped[] = L"\\SystemRoot\\system32\\drivers\\intel\\iwlwifi-bz-b0-fm-c0-c107.ucode";

    memset(OpenedFile, 0, sizeof(OpenedFile));
    memcpy(OpenedFile, Attributes->ObjectName->Buffer, Attributes->ObjectName->Length);
    *Handle = File;
    return Attributes->ObjectName->Length == sizeof(Shipped) - sizeof(WCHAR) && !memcmp(OpenedFile, Shipped, sizeof(Shipped)) ?
           STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS NTAPI ZwQueryInformationFile(HANDLE Handle, PIO_STATUS_BLOCK IoStatus, PVOID Information, ULONG Length, FILE_INFORMATION_CLASS Class)
{
    ((PFILE_STANDARD_INFORMATION)Information)->EndOfFile.QuadPart = FileLength;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ZwReadFile(HANDLE Handle, HANDLE Event, PIO_APC_ROUTINE Apc, PVOID ApcContext, PIO_STATUS_BLOCK IoStatus, PVOID Buffer, ULONG Length,
                          PLARGE_INTEGER ByteOffset, PULONG Key)
{
    memcpy(Buffer, File, Length);
    IoStatus->Information = Length;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ZwClose(HANDLE Handle) { return STATUS_SUCCESS; }

static VOID NewCard(VOID)
{
    memset(&Card, 0, sizeof(Card));
    memset(Csr, 0, sizeof(Csr));
    Csr[0x24 / 4] = 0x08000000;
    Card.HwRev = 0x460;
    Card.RfId = 0x00112200;
    Card.CnvId = 0x01000900;
    Card.CrfId = 0x02000910;
    Card.Strap[0] = 0x02112233;
    Card.Strap[1] = 0x4455;
    Card.Otp[0] = 0x0600AABB;
    Card.Otp[1] = 0xCCDD;
    Card.Status = 0xCAFE;
    Booted = FALSE;
    WfpmControl = Chick = Boots = DmaActive = EarlyDoorbells = OwnAttempts = ArenaUsed = 0;
    AllocationsLeft = 1000;
}

/* One start of the adapter; whatever happens, nothing may stay behind and the card must be quiet */
static VOID Run(VOID)
{
    struct { NDIS_RESOURCE_LIST List; CM_PARTIAL_RESOURCE_DESCRIPTOR More; } Resources = {0};
    NDIS_MINIPORT_INIT_PARAMETERS Parameters = {0};
    ULONG Pool = HostPoolAllocations - HostPoolFrees;

    Resources.List.Count = 1;
    Resources.List.PartialDescriptors[0].Type = CmResourceTypeMemory;
    Resources.List.PartialDescriptors[0].u.Memory.Start.QuadPart = 0x6000000000;
    Resources.List.PartialDescriptors[0].u.Memory.Length = sizeof(Registers);
    Parameters.AllocatedResources = &Resources.List;
    ReportText[0] = 0;
    HOST_CHECK(IwlBeInitializeEx(&Card, NULL, &Parameters) == NDIS_STATUS_ADAPTER_NOT_FOUND);
    HOST_CHECK(!SharedBlocks && !Mappings && !DmaHandles && HostPoolAllocations - HostPoolFrees == Pool);
    HOST_CHECK(!DmaActive && !Booted && !Csr[0x0C / 4] && !EarlyDoorbells);
}

static VOID Expect(const char *Text)
{
    HOST_CHECK_MSG(strstr(ReportText, Text) != NULL, "\"%s\" is missing in \"%s\"", Text, ReportText);
}

static VOID TestStart(VOID)
{
    NewCard();
    Run();
    HOST_CHECK(Boots == 1);
    Expect("OK, last step");
    Expect("card bz-b0-fm-c0, revision 00000461");
    Expect("radio switch on; firmware status cafe, sku 00000520 00000000 00000000; address 02-11-22-33-44-55");
    printf("%s\n", ReportText);

    /* The other ways a working card can look: only one cause register, a late hand-over, blank identification, no address from the maker */
    NewCard();
    Card.OnlyMsix = TRUE;
    Card.BusyAttempts = 5;
    Card.OtherPackets = 9;
    Card.CnvId = 0x00000930;
    Card.RfId = 0;
    Card.Strap[0] = 0;
    Run();
    HOST_CHECK(Boots == 1);
    Expect("OK, last step");
    Expect("card bz-b0-fm-c0");
    Expect("address 06-00-aa-bb-cc-dd");
}

static VOID TestFailures(VOID)
{
    LONG i;

    NewCard();
    Card.Dead = TRUE;
    Run();
    Expect("FAILED while reading the card's revision");

    NewCard();
    Card.HwRev = 0x370;
    Run();
    HOST_CHECK(!OwnAttempts);
    Expect("FAILED while reading the card's revision");

    NewCard();
    Card.BusyAttempts = MAXULONG;
    Run();
    HOST_CHECK(!Boots);
    Expect("FAILED while taking the card over");

    NewCard();
    Card.RfId = 0x0010D000;
    Run();
    Expect("FAILED while identifying the radio");

    NewCard();
    Card.RfId = 0x00112000;
    Run();
    HOST_CHECK(!Boots);
    Expect("FAILED while reading the firmware file");
    Expect("card bz-b0-fm-a0");

    NewCard();
    Card.NoLoad = TRUE;
    Run();
    Expect("FAILED while loading the firmware");
    Expect("processors 00000011 00000022 00000033 00000044");

    NewCard();
    Card.NoMessage = TRUE;
    Run();
    Expect("FAILED while waiting for the firmware's message");

    NewCard();
    Card.WrongId = 65;
    Run();
    Expect("FAILED while waiting for the firmware's message");

    NewCard();
    Card.Status = 0xDEAD;
    Run();
    Expect("FAILED while checking the firmware's message");
    Expect("firmware status dead");

    NewCard();
    Card.Strap[0] = Card.Otp[0] = Card.Otp[1] = 0;
    Run();
    Expect("FAILED while reading the card's address");

    for (i = 0; i < 79; i++)
    {
        NewCard();
        AllocationsLeft = i;
        Run();
        HOST_CHECK(!Boots);
        Expect("FAILED while reserving memory");
    }
    NewCard();
    AllocationsLeft = 79;
    Run();
    HOST_CHECK(Boots == 1);
}

/* A cut off or damaged file: refused, or read without leaving it (the copy has the exact size, for the address sanitizer) */
static VOID TestDamagedFile(VOID)
{
    IWLBE_FIRMWARE Firmware;
    ULONG Cut, Offset, Part, i;
    PUCHAR Copy;

    HOST_CHECK(IwlBeParseFirmware(File, FileLength, &Firmware));
    HOST_CHECK(Firmware.Count[0] == 29 && Firmware.Count[1] == 20 && Firmware.Count[2] == 21);
    for (Cut = 0; Cut < 1200000; Cut += Cut < 200 ? 1 : 9973)
    {
        Copy = malloc(Cut + !Cut);
        memcpy(Copy, File, Cut);
        HOST_CHECK_MSG(!IwlBeParseFirmware(Copy, Cut, &Firmware) || Cut > 1000000, "%u bytes are accepted", Cut);
        free(Copy);
    }
    Copy = malloc(FileLength);
    for (Offset = 88; Offset < FileLength; Offset += 8 + ((File32(Offset + 4) + 3) & ~3))
    {
        memcpy(Copy, File, FileLength);
        memset(Copy + Offset + 4, 0xFF, 4);
        HOST_CHECK(!IwlBeParseFirmware(Copy, FileLength, &Firmware));
        *(PULONG)(Copy + Offset + 4) = FileLength - Offset - 8;
        if (IwlBeParseFirmware(Copy, FileLength, &Firmware))
        {
            for (Part = 0; Part < 3; Part++)
                for (i = 0; i < Firmware.Count[Part]; i++)
                    HOST_CHECK(Firmware.Sections[Part][i].Data + Firmware.Sections[Part][i].Length <= Copy + FileLength);
        }
    }
    free(Copy);
}

int main(void)
{
    FILE *Input = fopen(SOURCE_ROOT "/drivers/network/dd/iwlbe/fw/iwlwifi-bz-b0-fm-c0-c107.ucode", "rb");

    if (!Input)
        HostFail("the firmware file is missing");
    FileLength = (ULONG)fread(File, 1, sizeof(File), Input);
    fclose(Input);

    TestStart();
    TestFailures();
    TestDamagedFile();
    return HOST_CHECK_DONE();
}
