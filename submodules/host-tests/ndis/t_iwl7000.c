/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Bring-up of an Intel Wireless-AC 9260 and a 7265D by iwl7000 against a model of the card
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/network/dd/iwl7000/iwl7000.h"
#include <hostrt.h>

static ULONG ReadRegister(volatile ULONG *Register);
static VOID WriteRegister(volatile ULONG *Register, ULONG Value);
static LONG Exchange(volatile LONG *Target, LONG Value);

#undef READ_REGISTER_ULONG
#undef WRITE_REGISTER_ULONG
#undef WRITE_REGISTER_UCHAR
#define READ_REGISTER_ULONG ReadRegister
#define WRITE_REGISTER_ULONG WriteRegister
#define WRITE_REGISTER_UCHAR(Register, Value) ((void)(Register), (void)(Value))

#include "drivers/network/dd/iwl7000/iwl7000_fw.c"
#include "drivers/network/dd/iwl7000/iwl7000_hw.c"
#include "drivers/network/dd/iwl7000/iwl7000_load.c"
#include "drivers/network/dd/iwl7000/iwl7000_tx.c"
#include "drivers/network/dd/iwl7000/iwl7000_nvm.c"
#include "drivers/network/dd/iwl7000/iwl7000_sta.c"
#include "drivers/network/dd/iwl7000/iwl7000_calib.c"
#define IwlLe32 LarLe32
#include "drivers/network/dd/iwl7000/iwl7000_lar.c"
#undef IwlLe32
#define IwlScanHandleNotification DriverScanHandleNotification
#include "drivers/network/dd/iwl7000/iwl7000_scan.c"
#undef IwlScanHandleNotification
#include "drivers/network/dd/iwl7000/iwl7000.c"
#include "drivers/network/dd/iwl7000/iwl7000_oid.c"
#define NDIS_NETCX_DRIVER 0x00000010   /* from ndiswdf.h, which does not compile for an NDIS 6.20 miniport */
#include "ndis_miniport_validation_code.h"
#undef InterlockedExchange
#define InterlockedExchange Exchange
#include "drivers/network/dd/iwl7000/iwl7000_rx.c"
#undef InterlockedExchange

#define HW_REV_9260     0x321
#define HW_REV_7265D    0x210
#define ARENA_SIZE      0x800000
#define ARENA_PA        0x123403000ULL
#define SCD_SRAM        0x8000
#define SRAM_CPU1       0x404000
#define SRAM_EXTENDED   0x40000
#define SRAM_CPU2       0x800000

static IWL_DEVICE Dev;
static UCHAR Registers[0x2000];

/* The card */
static ULONG Csr[0x2000 / 4], Prph[0x100000 / 4], PrphRead, PrphWrite;
static UCHAR Arena[ARENA_SIZE] __attribute__((aligned(4096)));
static ULONG ArenaUsed;
static LONG SharedBlocks;
static BOOLEAN Silent, Alive;
static ULONG FreeRead, UsedWrite, WrongVid, BadFreeWrites, CommandRead, ApmgWrites, MqWrites, Resets, Unowned;
static ULONG LoadStatus[16], LoadStatusCount;
static struct { ULONG Address, Length; UCHAR First, Last; } Chunk[16];
static ULONG ChunkCount;
static UCHAR Command[2048];
static ULONG CommandLength, Commands;
static UCHAR PhySku[16], NvmVersion[4], Regulatory[0x508 * 2];
static BOOLEAN Calibrate, Scanning;
static ULONG MccChannels;
static USHORT Sent[64];
static UCHAR ScanConfig[128], ScanRequest[2048], AuxStation[64];
static ULONG ScanConfigLength, ScanRequestLength;
static ULONG ScanPackets;
static BOOLEAN Race;

static PVOID FromPa(ULONGLONG Pa, ULONG Length)
{
    if (Pa < ARENA_PA || Pa + Length > ARENA_PA + ARENA_SIZE)
        HostFail("the card was given the address %#lx", (unsigned long)Pa);
    return Arena + (Pa - ARENA_PA);
}

static ULONGLONG Prph64(ULONG Reg)
{
    return Prph[(Reg & IWL_PRPH_MASK) / 4] | (ULONGLONG)Prph[((Reg & IWL_PRPH_MASK) + 4) / 4] << 32;
}

/* The card puts one packet in the next free buffer and closes it */
static VOID Receive(UCHAR Cmd, UCHAR Group, USHORT Sequence, const VOID *Payload, ULONG Length)
{
    PUCHAR Buffer;

    if (Dev.Is9000)
    {
        ULONGLONG Free = *(PULONGLONG)FromPa(Prph64(0xA08000) + FreeRead * 8, 8);
        ULONG Vid = WrongVid ? WrongVid : (ULONG)(Free & 0xFFF);

        HOST_CHECK_MSG(FreeRead != Csr[0x1C80 / 4], "the card has no free buffer");
        Buffer = FromPa(Free & ~0xFFFULL, IWL_RB_SIZE);
        *(PULONG)FromPa(Prph64(0xA08100) + UsedWrite * 4, 4) = Vid;
        FreeRead = (FreeRead + 1) % 512;
        UsedWrite = (UsedWrite + 1) % 512;
        *(PUSHORT)FromPa(Prph64(0xA08200), 2) = (USHORT)UsedWrite;
    }
    else
    {
        Buffer = FromPa((ULONGLONG)*(PULONG)FromPa(((ULONGLONG)Csr[0x1BC4 / 4] << 8) + FreeRead * 4, 4) << 8, IWL_RB_SIZE);
        FreeRead = (FreeRead + 1) % 256;
        *(PUSHORT)FromPa((ULONGLONG)Csr[0x1BC0 / 4] << 4, 2) = (USHORT)FreeRead;
    }
    memset(Buffer, 0, IWL_RB_SIZE);
    *(PULONG)Buffer = Length + 4;
    Buffer[4] = Cmd;
    Buffer[5] = Group;
    *(PUSHORT)(Buffer + 6) = Sequence;
    if (Length)
        memcpy(Buffer + 8, Payload, Length);
    *(PULONG)(Buffer + 64 * ((8 + Length + 63) / 64)) = IWL_FH_RSCSR_FRAME_INVALID;
    Csr[IWL_CSR_INT / 4] |= IWL_CSR_INT_BIT_FH_RX;
}

static VOID Boot(VOID)
{
    static const UCHAR Status[32] = { 0xFE, 0xCA };

    if (Silent)
        return;
    Alive = TRUE;
    Receive(IWL_UCODE_ALIVE_NTFY, Dev.Is9000, IWL_SEQ_RX_FRAME, Status, sizeof(Status));
}

/* A frame as the 9000 family hands it over: the descriptor, the frame and Trailer bytes the driver has to cut */
static VOID ReceiveFrame(const UCHAR *Frame, ULONG Length, UCHAR Channel, UCHAR EnergyA, UCHAR EnergyB, ULONG Status, UCHAR Trailer)
{
    UCHAR Packet[48 + 256] = {0};

    IwlPut16(Packet, Length + Trailer);
    Packet[2] = (UCHAR)(Trailer / 2 << 4);
    IwlPut32(Packet + 12, Status);
    Packet[32] = EnergyA;
    Packet[33] = EnergyB;
    Packet[34] = Channel;
    IwlPut32(Packet + 36, 0x11223344);
    memcpy(Packet + 48, Frame, Length);
    memset(Packet + 48 + Length, 0xEE, Trailer);
    Receive(0xC1, 0, IWL_SEQ_RX_FRAME, Packet, 48 + Length + Trailer);
}

static ULONG MakeBeacon(PUCHAR Frame, UCHAR Type, UCHAR LastByte, const char *Ssid)
{
    memset(Frame, 0, 36);
    Frame[0] = Type;
    memset(Frame + 4, 0xFF, 6);
    Frame[16] = 0x02;
    Frame[21] = LastByte;
    Frame[32] = 100;
    Frame[37] = (UCHAR)strlen(Ssid);
    Frame[36] = 0;
    memcpy(Frame + 38, Ssid, strlen(Ssid));
    return 38 + (ULONG)strlen(Ssid);
}

static VOID ReceiveScanResults(VOID)
{
    static const UCHAR Complete[16] = { [6] = 1, [7] = 3 };
    UCHAR Frame[128];
    ULONG Length;

    Length = MakeBeacon(Frame, 0x80, 1, "alpha");
    ReceiveFrame(Frame, Length, 6, 50, 40, 3, 4);
    Length = MakeBeacon(Frame, 0x50, 2, "beta");
    ReceiveFrame(Frame, Length, 149, 0, 70, 3, 0);
    /* Not for the list: bad CRC, a FIFO overrun, a data frame, one with padding after its header, and one that claims to be longer than its packet */
    Length = MakeBeacon(Frame, 0x80, 3, "bad");
    ReceiveFrame(Frame, Length, 6, 50, 40, 2, 0);
    ReceiveFrame(Frame, Length, 6, 50, 40, 1, 0);
    Frame[0] = 0x08;
    ReceiveFrame(Frame, Length, 6, 50, 40, 3, 0);
    {
        UCHAR Packet[48 + 41] = { 41, 0, 0, 0x20 };

        Packet[12] = 3;
        MakeBeacon(Packet + 48, 0x80, 4, "pad");
        Receive(0xC1, 0, IWL_SEQ_RX_FRAME, Packet, sizeof(Packet));
    }
    {
        UCHAR Packet[48 + 40] = { 200, 0 };

        Packet[12] = 3;
        Packet[48] = 0x80;
        Receive(0xC1, 0, IWL_SEQ_RX_FRAME, Packet, sizeof(Packet));
        Receive(0xC1, 0, IWL_SEQ_RX_FRAME, Packet, 47);
    }
    Receive(0x0F, 1, IWL_SEQ_RX_FRAME, Complete, sizeof(Complete));
}

/* The firmware fetches the command behind the new write pointer and answers it */
static VOID Execute(ULONG WritePointer)
{
    PUCHAR Tfd = FromPa(((ULONGLONG)Csr[0x19D0 / 4] << 8) + CommandRead * IWL_TFD_SIZE, IWL_TFD_SIZE);
    static UCHAR Response[8 + 2048];
    const UCHAR *Payload = Command + (Dev.Is9000 ? 8 : 4);
    ULONG i, Length = 0;
    USHORT Sequence;

    if (!Alive || WritePointer == CommandRead)
        return;
    CommandLength = 0;
    for (i = 0; i < Tfd[3]; i++)
    {
        PUCHAR Tb = Tfd + 4 + 6 * i;
        USHORT HiAndLength = *(PUSHORT)(Tb + 4);

        memcpy(Command + CommandLength, FromPa(*(PULONG)Tb | (ULONGLONG)(HiAndLength & 0xF) << 32, HiAndLength >> 4), HiAndLength >> 4);
        CommandLength += HiAndLength >> 4;
    }
    CommandRead = WritePointer;
    if (Commands < RTL_NUMBER_OF(Sent))
        Sent[Commands] = (USHORT)(Command[1] << 8 | Command[0]);
    Commands++;
    memset(Response, 0, sizeof(Response));

    Sequence = *(PUSHORT)(Command + 2);
    if (Command[1] > 1)
        goto Answer;
    if (Command[0] == 0x88)
    {
        ULONG Section = IwlGet16(Payload + 2), Offset = IwlGet16(Payload + 4);
        ULONG Size = Section == 12 ? sizeof(PhySku) : Section == 1 ? sizeof(NvmVersion) : Section == 3 ? sizeof(Regulatory) : 0;
        const UCHAR *Data = Section == 12 ? PhySku : Section == 1 ? NvmVersion : Regulatory;

        HOST_CHECK(Offset < Size);
        Length = min(Size - Offset, IwlGet16(Payload + 6));
        IwlPut16(Response, Offset);
        IwlPut16(Response + 2, Length);
        memcpy(Response + 8, Data + Offset, Length);
        Length += 8;
    }
    else if (Command[0] == 0x18)
    {
        memcpy(AuxStation, Payload, 48);
        Response[0] = 1;
        Length = 4;
    }
    else if (Command[0] == 0xC8)
    {
        ULONG i;

        IwlPut16(Response + 4, 0x4E4F);
        IwlPut32(Response + 12, MccChannels);
        for (i = 0; i < MccChannels; i++)
            IwlPut32(Response + 16 + 4 * i, Regulatory[2 * i] | Regulatory[2 * i + 1] << 8);
        Length = 16 + 4 * MccChannels;
    }
    else if (Command[0] == 0x0C)
    {
        ScanConfigLength = CommandLength - 8;
        memcpy(ScanConfig, Payload, min(ScanConfigLength, sizeof(ScanConfig)));
    }
    else if (Command[0] == 0x0D)
    {
        ScanRequestLength = CommandLength - 8;
        memcpy(ScanRequest, Payload, min(ScanRequestLength, sizeof(ScanRequest)));
    }
Answer:
    Receive(Command[0], Command[1], Sequence, Response, Length);
    if (Command[0] == 0x6A && Calibrate)
        Receive(0x04, 0, IWL_SEQ_RX_FRAME, NULL, 0);
    if (Command[0] == 0x0D && Command[1] == 1 && Scanning)
        ReceiveScanResults();
}

static ULONG ReadRegister(volatile ULONG *Register)
{
    ULONG Reg = (ULONG)((PUCHAR)Register - Registers), Value = Csr[Reg / 4];

    if (Reg == IWL_HBUS_TARG_PRPH_RDAT)
        return Prph[PrphRead / 4];
    if (Reg == IWL_CSR_GP_CNTRL && Value & IWL_CSR_GP_CNTRL_REG_FLAG_INIT_DONE)
        Value |= IWL_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY;
    if (Reg == IWL_CSR_RESET && Value & IWL_CSR_RESET_REG_FLAG_STOP_MASTER)
        Value |= IWL_CSR_RESET_REG_FLAG_MASTER_DISABLED;
    return Value;
}

static VOID WriteRegister(volatile ULONG *Register, ULONG Value)
{
    ULONG Reg = (ULONG)((PUCHAR)Register - Registers);

    if (Reg == IWL_CSR_INT)
    {
        Csr[Reg / 4] &= ~Value;
        return;
    }
    if (Reg == IWL_HBUS_TARG_PRPH_WDAT)
    {
        Prph[PrphWrite / 4] = Value;
        ApmgWrites += PrphWrite >= 0x3000 && PrphWrite <= 0x301C && !(Dev.Is9000 && PrphWrite == 0x300C);
        MqWrites += PrphWrite >= 0x08000 && PrphWrite < 0x0A000;
        return;
    }

    Csr[Reg / 4] = Value;
    if (Reg == IWL_HBUS_TARG_PRPH_RADDR || Reg == IWL_HBUS_TARG_PRPH_WADDR)
    {
        HOST_CHECK(Value >> 24 == 3 && (Value & 0xFFFFFF) < sizeof(Prph));
        *(Reg == IWL_HBUS_TARG_PRPH_RADDR ? &PrphRead : &PrphWrite) = Value & IWL_PRPH_MASK;
    }
    else if (Reg == IWL_CSR_RESET && Value & IWL_CSR_RESET_REG_FLAG_SW_RESET)
    {
        /* A reset takes the ownership, the clock request, the ring positions and the running firmware away */
        Resets++;
        Csr[IWL_CSR_RESET / 4] = 0;
        Csr[IWL_CSR_HW_IF_CONFIG_REG / 4] = 0;
        Csr[IWL_CSR_GP_CNTRL / 4] = 0;
        Csr[IWL_CSR_INT / 4] = 0;
        Csr[0x1AF0 / 4] = 0;
        FreeRead = UsedWrite = CommandRead = 0;
        Alive = FALSE;
    }
    else if (Reg == IWL_CSR_RESET && !Value && !Dev.Is9000)
    {
        Boot();
    }
    else if (Reg == 0x1C80)
    {
        BadFreeWrites += Value & 7 || Value >= 512;
    }
    else if (Reg == IWL_FH_TCSR_CHNL_TX_CONFIG_REG(IWL_FH_SRVC_CHNL) && Value & IWL_FH_TCSR_TX_CONFIG_REG_VAL_DMA_CHNL_ENABLE)
    {
        ULONG Control = Csr[IWL_FH_TFDIB_CTRL1_REG(IWL_FH_SRVC_CHNL) / 4], Length = Control & 0xFFFFFFF;
        PUCHAR Data = FromPa(Csr[IWL_FH_TFDIB_CTRL0_REG(IWL_FH_SRVC_CHNL) / 4] | (ULONGLONG)(Control >> 28) << 32, Length);

        Unowned += !(Csr[IWL_CSR_HW_IF_CONFIG_REG / 4] & IWL_CSR_HW_IF_CONFIG_REG_PCI_OWN_SET);
        if (ChunkCount < RTL_NUMBER_OF(Chunk))
        {
            Chunk[ChunkCount].Address = Csr[IWL_FH_SRVC_CHNL_SRAM_ADDR_REG(IWL_FH_SRVC_CHNL) / 4];
            Chunk[ChunkCount].Length = Length;
            Chunk[ChunkCount].First = Data[0];
            Chunk[ChunkCount].Last = Data[Length - 1];
        }
        ChunkCount++;
        Csr[IWL_CSR_INT / 4] |= IWL_CSR_INT_BIT_FH_TX;
    }
    else if (Reg == 0x1AF0)
    {
        if (LoadStatusCount < RTL_NUMBER_OF(LoadStatus))
            LoadStatus[LoadStatusCount] = Value;
        LoadStatusCount++;
        if (Value == 0xFFFFFFFF)
            Boot();
    }
    else if (Reg == IWL_HBUS_TARG_WRPTR && Value >> 8 == IWL_CMD_QUEUE)
    {
        Execute(Value & 0xFF);
    }
}

/* The thread that loads the firmware goes on as soon as the DPC has told it that a chunk is in */
static LONG Exchange(volatile LONG *Target, LONG Value)
{
    LONG Old = *Target;

    *Target = Value;
    if (Race && Target == &Dev.FhTxDone && Value)
    {
        Race = FALSE;
        IwlEnableInterrupts(&Dev);
    }
    return Old;
}

static VOID Interrupt(VOID)
{
    BOOLEAN QueueDpc;
    ULONG Processors, Rounds;

    for (Rounds = 0; Csr[IWL_CSR_INT / 4] & Csr[IWL_CSR_INT_MASK / 4]; Rounds++)
    {
        if (Rounds == 100)
            HostFail("interrupt %#x stays raised", Csr[IWL_CSR_INT / 4]);
        IwlIsr(&Dev, &QueueDpc, &Processors);
        if (QueueDpc)
        {
            HostIrql = DISPATCH_LEVEL;
            IwlInterruptDpc(&Dev, NULL, NULL, NULL);
            HostIrql = PASSIVE_LEVEL;
        }
    }
}

VOID NTAPI NdisMSleep(ULONG Microseconds)
{
    HOST_CHECK(HostIrql == PASSIVE_LEVEL);
    Interrupt();
}

VOID NTAPI NdisMAllocateSharedMemory(NDIS_HANDLE Adapter, ULONG Length, BOOLEAN Cached, PVOID *Va, PNDIS_PHYSICAL_ADDRESS Pa)
{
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
    SharedBlocks--;
}

BOOLEAN IwlScanHandleNotification(IWL_DEVICE *Device, const UCHAR *Packet, ULONG Length)
{
    ScanPackets += Packet[4] == 0x77 && Packet[5] == 0;
    return DriverScanHandleNotification(Device, Packet, Length);
}
VOID IwlMlmeHandleTimeEvent(IWL_DEVICE *Device, const UCHAR *Packet, ULONG Length) { }
VOID IwlMlmeProcess(IWL_DEVICE *Device) { }
VOID IwlIndicateData(IWL_DEVICE *Device, const UCHAR *Frame, ULONG Length, ULONG Status) { HostFail("a data frame was indicated"); }

static VOID NewCard(ULONG HwRev)
{
    memset(&Dev, 0, sizeof(Dev));
    memset(Csr, 0, sizeof(Csr));
    memset(Prph, 0, sizeof(Prph));
    ArenaUsed = 0;
    SharedBlocks = 0;
    Silent = Alive = FALSE;
    FreeRead = UsedWrite = WrongVid = BadFreeWrites = CommandRead = ApmgWrites = MqWrites = Resets = Unowned = 0;
    LoadStatusCount = ChunkCount = Commands = ScanPackets = 0;
    Calibrate = Scanning = FALSE;
    MccChannels = 51;
    memset(Regulatory, 0, sizeof(Regulatory));
    IwlPut32(NvmVersion, 0xE39);
    Regulatory[0x507 * 2] = 7;
    NdisAllocateSpinLock(&Dev.Lock);
    Dev.Registers = Registers;
    NdisAllocateSpinLock(&Dev.NicLock);
    Csr[IWL_CSR_HW_REV / 4] = HwRev;
    Prph[(IWL_SCD_SRAM_BASE_ADDR & IWL_PRPH_MASK) / 4] = SCD_SRAM;
    Prph[(IWL_RFH_GEN_STATUS & IWL_PRPH_MASK) / 4] = IWL_RFH_GEN_STATUS_DMA_IDLE;
}

/* A firmware file */
static UCHAR File[0x180000];
static ULONG FileLength;
static IWL_FIRMWARE Fw;

static VOID AddTlv(ULONG Type, ULONG Length, ULONG Word, UCHAR Fill)
{
    memcpy(File + FileLength, &Type, 4);
    memcpy(File + FileLength + 4, &Length, 4);
    memset(File + FileLength + 8, Fill, Length);
    memcpy(File + FileLength + 8, &Word, 4);
    FileLength += 8 + ((Length + 3) & ~3);
}

static VOID NewFile(VOID)
{
    static const ULONG Magic = 0x0a4c5749;

    memset(File, 0, sizeof(File));
    memcpy(File + 4, &Magic, 4);
    FileLength = 88;
}

static VOID New9260File(ULONG PagingSize, ULONG CssLength, ULONG PagesLength)
{
    ULONG Page;

    NewFile();
    AddTlv(24, 4 + 0x20010, SRAM_CPU1, 0x11);
    AddTlv(24, 4 + 0x100, SRAM_EXTENDED, 0x22);
    AddTlv(24, 8, 0xFFFFCCCC, 0);
    AddTlv(24, 4 + 0x80, SRAM_CPU2, 0x33);
    AddTlv(24, 8, 0xAAAABBBB, 0);
    AddTlv(24, 4 + CssLength, 0, 0xC5);
    AddTlv(24, 4 + PagesLength, 0, 0);
    for (Page = 0; Page < PagesLength / 4096; Page++)
        memset(File + FileLength - PagesLength + Page * 4096, 0x40 + (Page & 0x3F), 4096);
    AddTlv(27, 4, 2, 0);
    AddTlv(32, 4, PagingSize, 0);
}

static VOID TestParser(VOID)
{
    New9260File(0x9000, 0x200, 0x9000);
    HOST_CHECK(!IwlParseFirmware(File, FileLength, &Fw));
    HOST_CHECK(Fw.Images[IwlUcodeRegular].NumSections == 7 && Fw.Images[IwlUcodeRegular].PagingMemSize == 0x9000);
    NewFile();
    AddTlv(25, 8, SRAM_CPU1, 0);
    HOST_CHECK(!IwlParseFirmware(File, FileLength, &Fw) && Fw.Images[IwlUcodeInit].NumSections == 1);
    New9260File(0x9001, 0x200, 0x9000);
    HOST_CHECK(IwlParseFirmware(File, FileLength, &Fw));
    New9260File(0x101000, 0x200, 0x9000);
    HOST_CHECK(IwlParseFirmware(File, FileLength, &Fw));
}

static VOID TestIdentify(VOID)
{
    static const struct { ULONG HwRev; BOOLEAN Is9000; NDIS_STATUS Status; } Cards[] =
    {
        { HW_REV_7265D, FALSE, NDIS_STATUS_SUCCESS }, { 0x220, FALSE, NDIS_STATUS_SUCCESS },
        { HW_REV_9260, TRUE, NDIS_STATUS_SUCCESS }, { 0x322, TRUE, NDIS_STATUS_SUCCESS },
        { 0x320, TRUE, NDIS_STATUS_NOT_SUPPORTED }, { 0x323, TRUE, NDIS_STATUS_NOT_SUPPORTED },
        { 0x312, FALSE, NDIS_STATUS_NOT_SUPPORTED }, { 0x332, FALSE, NDIS_STATUS_NOT_SUPPORTED },
        { 0xFFFFFFFF, FALSE, NDIS_STATUS_NOT_SUPPORTED },
    };
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Cards); i++)
    {
        NDIS_STATUS Status;

        NewCard(Cards[i].HwRev);
        Status = IwlIdentify(&Dev);
        HOST_CHECK_MSG(Status == Cards[i].Status && Dev.Is9000 == Cards[i].Is9000, "HW_REV %#x: status %#x, 9000 family %u",
                       Cards[i].HwRev, (unsigned)Status, Dev.Is9000);
    }
}

static VOID Start9260(ULONG Paging)
{
    NewCard(HW_REV_9260);
    New9260File(Paging, 0x200, Paging);
    HOST_CHECK(!IwlParseFirmware(File, FileLength, &Fw));
    HOST_CHECK(IwlIdentify(&Dev) == NDIS_STATUS_SUCCESS);
    HOST_CHECK(IwlStartFirmware(&Dev, &Fw.Images[IwlUcodeRegular], 0) == NDIS_STATUS_SUCCESS);
}

static VOID TestStart9260(VOID)
{
    static const ULONG Expected[] = { 1, 3, 0xFFFF, 0x1FFFF, 0xFFFFFFFF };
    static const struct { ULONG Address, Length; UCHAR Fill; } Sections[] =
    {
        { SRAM_CPU1, 0x20000, 0x11 }, { SRAM_CPU1 + 0x20000, 0x10, 0x11 }, { SRAM_EXTENDED, 0x100, 0x22 }, { SRAM_CPU2, 0x80, 0x33 },
    };
    ULONG i;

    Start9260(0x9000);
    HOST_CHECK(Dev.AliveStatus == IWL_ALIVE_STATUS_OK && Resets == 1 && !Unowned);
    HOST_CHECK_MSG(!ApmgWrites, "%u writes to the power block this card does not have", ApmgWrites);
    HOST_CHECK(Prph[0x300C / 4] == 0x01000000 && Prph[0x030B4 / 4] == 0x01010101 && Prph[0x05C00 / 4] == 0x01000000);
    HOST_CHECK(!(Csr[IWL_CSR_HW_IF_CONFIG_REG / 4] & IWL_CSR_HW_IF_CONFIG_REG_BIT_RADIO_SI));
    HOST_CHECK(LoadStatusCount == RTL_NUMBER_OF(Expected) && !memcmp(LoadStatus, Expected, sizeof(Expected)));
    HOST_CHECK_MSG(ChunkCount == RTL_NUMBER_OF(Sections), "%u chunks", ChunkCount);
    for (i = 0; i < RTL_NUMBER_OF(Sections); i++)
        HOST_CHECK_MSG(Chunk[i].Address == Sections[i].Address && Chunk[i].Length == Sections[i].Length &&
                       Chunk[i].First == Sections[i].Fill && Chunk[i].Last == Sections[i].Fill,
                       "chunk %u: %u bytes to %#x", i, Chunk[i].Length, Chunk[i].Address);
    HOST_CHECK(Csr[IWL_CSR_INT_MASK / 4] == IWL_CSR_INI_SET_MASK);
    HOST_CHECK(Prph[0x09820 / 4] == 0x87940000 && Prph[0x09800 / 4] == 0x13 && Prph[0x0980C / 4] == 0x10001);

    IwlStopDevice(&Dev);
    HOST_CHECK(!Prph[0x09820 / 4] && !Csr[IWL_CSR_INT_MASK / 4] && !ApmgWrites && Resets == 3 && !Dev.NicAccessCount);
    HOST_CHECK(Csr[IWL_CSR_HW_IF_CONFIG_REG / 4] & IWL_CSR_HW_IF_CONFIG_REG_PCI_OWN_SET);
    HOST_CHECK(IwlStartFirmware(&Dev, &Fw.Images[IwlUcodeRegular], 0) == NDIS_STATUS_SUCCESS);
}

static VOID TestFailedStart9260(VOID)
{
    NewCard(HW_REV_9260);
    IwlIdentify(&Dev);
    Prph[0x03440 / 4] = 0x1010;
    HOST_CHECK(IwlStartHw9000(&Dev) == NDIS_STATUS_SUCCESS && Prph[0x03440 / 4] == 0x10);
    Prph[0x03440 / 4] = 0x1010;
    Prph[0x04CE0 / 4] = 0x1000;
    HOST_CHECK(IwlStartHw9000(&Dev) == NDIS_STATUS_FAILURE && Prph[0x03440 / 4] == 0x1010);

    NewCard(HW_REV_9260);
    IwlIdentify(&Dev);
    Silent = TRUE;
    HOST_CHECK(IwlStartFirmware(&Dev, &Fw.Images[IwlUcodeRegular], 0) == NDIS_STATUS_FAILURE);
    HOST_CHECK(LoadStatusCount == 5 && !Dev.NicAccessCount);
}

static VOID TestCommands(VOID)
{
    static const UCHAR Fused[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 }, Otp[6] = { 0x00, 0x28, 0xF8, 0x01, 0x02, 0x03 };
    static const UCHAR Data[3] = { 0xA1, 0xA2, 0xA3 };

    Start9260(0x9000);
    HOST_CHECK(IwlSendCommand(&Dev, 0x6A, Data, sizeof(Data), NULL, 0, NULL, 0, NULL) == NDIS_STATUS_SUCCESS);
    HOST_CHECK(CommandLength == 11 && Command[0] == 0x6A && Command[1] == 1 && Command[4] == 3 && !Command[5] && !Command[7] &&
               !memcmp(Command + 8, Data, sizeof(Data)));

    PhySku[3] = 0x32;
    Csr[IWL_CSR_MAC_ADDR0_STRAP / 4] = 0x02112233;
    Csr[IWL_CSR_MAC_ADDR1_STRAP / 4] = 0x4455;
    Csr[IWL_CSR_MAC_ADDR0_OTP / 4] = 0x0028F801;
    Csr[IWL_CSR_MAC_ADDR1_OTP / 4] = 0x0203;
    HOST_CHECK(IwlReadNvm(&Dev) == NDIS_STATUS_SUCCESS && !memcmp(Dev.MacAddress, Fused, 6));
    HOST_CHECK(Dev.NvmValidTxAnt == 2 && Dev.NvmValidRxAnt == 3);
    Csr[IWL_CSR_MAC_ADDR0_STRAP / 4] = Csr[IWL_CSR_MAC_ADDR1_STRAP / 4] = 0;
    HOST_CHECK(IwlReadNvm(&Dev) == NDIS_STATUS_SUCCESS && !memcmp(Dev.MacAddress, Otp, 6));
    Csr[IWL_CSR_MAC_ADDR0_OTP / 4] = 0xFFFFFFFF;
    HOST_CHECK(IwlReadNvm(&Dev) == NDIS_STATUS_FAILURE);
    HOST_CHECK(!Dev.NicAccessCount);
}

static VOID TestPaging(ULONG Pages, ULONG Blocks, ULONG InLast)
{
    LONG Before;
    ULONG i, Wrong = 0;

    Start9260(Pages * 4096);
    Before = SharedBlocks;
    ArenaUsed = ((ArenaUsed + 0x7FFF) & ~0x7FFF) + 0x2000;      /* not where a 32 KB block may start */
    HOST_CHECK(IwlInitPaging(&Dev, &Fw.Images[IwlUcodeRegular]) == NDIS_STATUS_SUCCESS);
    HOST_CHECK(CommandLength == 8 + 144 && Command[0] == 0x4F && Command[1] == 1);
    HOST_CHECK(IwlGet32(Command + 8) == (0x300 | InLast) && IwlGet32(Command + 12) == 15 && IwlGet32(Command + 16) == Blocks);
    HOST_CHECK(*(PUCHAR)FromPa((ULONGLONG)IwlGet32(Command + 20) << 12, 4096) == 0xC5);
    for (i = 0; i < Pages; i++)
    {
        ULONGLONG Block = (ULONGLONG)IwlGet32(Command + 24 + 4 * (i / 8)) << 12;
        PUCHAR Page = FromPa(Block + i % 8 * 4096, 4096);

        Wrong += Block & 0x7FFF || Page[0] != 0x40 + (i & 0x3F) || Page[4095] != 0x40 + (i & 0x3F);
    }
    HOST_CHECK_MSG(!Wrong, "%u of %u pages are not where the command says", Wrong, Pages);
    for (i = Blocks; i < 32; i++)
        Wrong += IwlGet32(Command + 24 + 4 * i) != 0;
    HOST_CHECK(!Wrong && SharedBlocks == Before + 1);
    IwlPagingFree(&Dev);
    HOST_CHECK(SharedBlocks == Before && !Dev.Paging.Va);
}

static VOID TestBadPaging(VOID)
{
    ULONG Case;

    Start9260(0x9000);
    for (Case = 0; Case < 3; Case++)
    {
        LONG Before = SharedBlocks;
        ULONG Sent = Commands;

        New9260File(0x9000, Case == 0 ? 0x1001 : 0x200, Case == 1 ? 0x8000 : 0x9000);
        HOST_CHECK(!IwlParseFirmware(File, FileLength, &Fw));
        if (Case == 2)
            Fw.Images[IwlUcodeRegular].NumSections--;
        HOST_CHECK(IwlInitPaging(&Dev, &Fw.Images[IwlUcodeRegular]) == NDIS_STATUS_FAILURE);
        HOST_CHECK(SharedBlocks == Before && Commands == Sent);
    }
}

static VOID LoadShippedFile(VOID)
{
    FILE *Input = fopen(SOURCE_ROOT "/drivers/network/dd/iwl7000/fw/iwlwifi-9260-th-b0-jf-b0-46.ucode", "rb");

    if (!Input)
        HostFail("the 9260 firmware file is missing");
    FileLength = (ULONG)fread(File, 1, sizeof(File), Input);
    fclose(Input);
    HOST_CHECK(!IwlParseFirmware(File, FileLength, &Fw));
}

/* The shipped file: every section reaches the address the file gives, in order, and the paged part ends up in host memory */
static VOID TestShippedFile(VOID)
{
    ULONG Type, i, Offset;

    LoadShippedFile();
    HOST_CHECK(Fw.UcodeVersion == 46 && Fw.PhyConfig == 0x00330018);
    HOST_CHECK(Fw.DefaultCalib[IwlUcodeInit].FlowTrigger && Fw.DefaultCalib[IwlUcodeRegular].FlowTrigger);

    for (Type = 0; Type < IwlUcodeTypeMax; Type++)
    {
        const IWL_FW_IMAGE *Image = &Fw.Images[Type];
        ULONG Loaded = 0, Wrong = 0, Separators = 0;

        NewCard(HW_REV_9260);
        HOST_CHECK(IwlIdentify(&Dev) == NDIS_STATUS_SUCCESS && Image->DualCpu);
        HOST_CHECK(IwlStartFirmware(&Dev, Image, Fw.PhyConfig) == NDIS_STATUS_SUCCESS);
        for (i = 0; i < Image->NumSections && Image->Sections[i].Offset != IWL_PAGING_SEPARATOR_SECTION; i++)
        {
            const IWL_FW_SECTION *Section = &Image->Sections[i];

            if (Section->Offset == IWL_CPU1_CPU2_SEPARATOR_SECTION)
            {
                Separators++;
                continue;
            }
            for (Offset = 0; Offset < Section->Length && Loaded < RTL_NUMBER_OF(Chunk); Offset += 0x20000, Loaded++)
            {
                ULONG Length = min(Section->Length - Offset, 0x20000);

                Wrong += Chunk[Loaded].Address != Section->Offset + Offset || Chunk[Loaded].Length != Length ||
                         Chunk[Loaded].First != Section->Data[Offset] || Chunk[Loaded].Last != Section->Data[Offset + Length - 1];
            }
        }
        HOST_CHECK_MSG(Loaded == ChunkCount && Loaded == 10 && !Wrong, "image %u: %u chunks, %u expected, %u wrong",
                       Type, ChunkCount, Loaded, Wrong);
        /* The file puts the separator of the INIT image into the REGULAR one, so all nine INIT sections count as CPU 1's, as in Linux */
        HOST_CHECK(Separators == (Type == IwlUcodeRegular) && LoadStatusCount == i - Separators + 2);
        HOST_CHECK(LoadStatus[Type == IwlUcodeRegular ? 3 : 8] == (Type == IwlUcodeRegular ? 0xF : 0x1FF));
        HOST_CHECK(LoadStatus[LoadStatusCount - 1] == 0xFFFFFFFF);

        if (Type == IwlUcodeRegular)
        {
            const IWL_FW_SECTION *Pages = &Image->Sections[i + 2];

            HOST_CHECK(Image->PagingMemSize == 59 * 4096 && Pages->Length == Image->PagingMemSize);
            HOST_CHECK(IwlInitPaging(&Dev, Image) == NDIS_STATUS_SUCCESS);
            HOST_CHECK(IwlGet32(Command + 8) == 0x303 && IwlGet32(Command + 16) == 8);
            for (i = 0; i < 59; i++)
                Wrong += memcmp(FromPa(((ULONGLONG)IwlGet32(Command + 24 + 4 * (i / 8)) << 12) + i % 8 * 4096, 4096), Pages->Data + i * 4096, 4096) != 0;
            HOST_CHECK(!Wrong);
            IwlPagingFree(&Dev);
        }
    }
}

static VOID TestReceive(VOID)
{
    ULONG i;

    Start9260(0x9000);
    for (i = 0; i < 1500; i++)
    {
        Receive(0x77, i & 1, IWL_SEQ_RX_FRAME, NULL, 0);
        if (i % 40 == 39)
            Interrupt();
    }
    Interrupt();
    HOST_CHECK_MSG(ScanPackets == 1500, "%u of 1500 packets arrived", ScanPackets);
    HOST_CHECK_MSG(!BadFreeWrites, "%u write pointers the card does not take", BadFreeWrites);

    /* Buffer numbers the driver never gave out */
    for (i = 0; i < 2; i++)
    {
        WrongVid = i ? 0xFFF : IWL_RX_POSTED + 1;
        Receive(0x77, 0, IWL_SEQ_RX_FRAME, NULL, 0);
        Interrupt();
    }
    WrongVid = 0;
    HOST_CHECK(ScanPackets == 1500);
    Receive(0x77, 0, IWL_SEQ_RX_FRAME, NULL, 0);
    Interrupt();
    HOST_CHECK(ScanPackets == 1501);
}

static VOID Test7265(VOID)
{
    static const UCHAR Data[3] = { 0xA1, 0xA2, 0xA3 };
    ULONG i;

    NewCard(HW_REV_7265D);
    NewFile();
    AddTlv(19, 4 + 0x100, 0, 0x11);
    HOST_CHECK(!IwlParseFirmware(File, FileLength, &Fw));
    HOST_CHECK(IwlIdentify(&Dev) == NDIS_STATUS_SUCCESS);
    HOST_CHECK(IwlStartFirmware(&Dev, &Fw.Images[IwlUcodeRegular], 0) == NDIS_STATUS_SUCCESS);
    HOST_CHECK(Dev.AliveStatus == IWL_ALIVE_STATUS_OK && !Resets && ApmgWrites && !MqWrites && !LoadStatusCount);
    HOST_CHECK(Csr[IWL_CSR_HW_IF_CONFIG_REG / 4] & IWL_CSR_HW_IF_CONFIG_REG_BIT_RADIO_SI);
    HOST_CHECK(IwlSendCommand(&Dev, 0x6A, Data, sizeof(Data), NULL, 0, NULL, 0, NULL) == NDIS_STATUS_SUCCESS);
    HOST_CHECK(CommandLength == 7 && Command[0] == 0x6A && !Command[1] && !memcmp(Command + 4, Data, sizeof(Data)));
    for (i = 0; i < 600; i++)
    {
        Receive(0x77, 0, IWL_SEQ_RX_FRAME, NULL, 0);
        if (i % 40 == 39)
            Interrupt();
    }
    HOST_CHECK(ScanPackets == 600);
    IwlStopDevice(&Dev);
    HOST_CHECK(Resets == 1 && !Csr[IWL_CSR_INT_MASK / 4] && Prph[0x3008 / 4] == 0x200);
}

/* The channel flags as the card gives them: valid on 2.4 GHz and in part of 5 GHz, sending allowed on fewer */
static VOID SetChannels(VOID)
{
    ULONG i;

    for (i = 0; i < 51; i++)
        Regulatory[2 * i] = i < 11 ? 0x09 : i < 13 ? 0x01 : i >= 14 && i < 18 ? 0x09 : i == 42 ? 0x09 : i == 50 ? 0x01 : 0;
}

static NDIS_STATUS BringUp9260(VOID)
{
    NDIS_STATUS Status;

    SetChannels();
    HOST_CHECK(IwlIdentify(&Dev) == NDIS_STATUS_SUCCESS);
    PhySku[3] = 0x33;
    Csr[IWL_CSR_MAC_ADDR0_STRAP / 4] = 0x02112233;
    Csr[IWL_CSR_MAC_ADDR1_STRAP / 4] = 0x4455;
    Calibrate = TRUE;
    HOST_CHECK(IwlRunInit(&Dev, &Fw) == NDIS_STATUS_SUCCESS);
    Calibrate = FALSE;
    Commands = 0;
    Status = IwlRunRegular(&Dev, &Fw);
    return Status;
}

/* The whole path of a probe boot with the shipped firmware: both images, the set-up in Linux's order, one scan */
static VOID TestScan9260(VOID)
{
    static const USHORT Expected[] =
    {
        0x14F, 0x198, 0x16C, 0x16C, 0x16A, 0x19B, 0x201, 0x500, 0x11D, 0x118, 0x404, 0x177, 0x1C8, 0x10C, 0x128, 0x1A9, 0x1D2,
    };
    static const UCHAR Scanned[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 36, 40, 44, 48, 149, 181 };
    static const UCHAR Elements[] = { 3, 1, 0 }, Tpc[] = { 0xDD, 7, 0, 0x50, 0xF2, 8, 0, 0, 0 };
    static const UCHAR Mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    IWL_SCAN_PARAMS Params = { 1 };
    const UCHAR *Request = ScanRequest, *Probe = ScanRequest + 52 + 52 * 8 + 12;
    ULONG i, Wrong = 0;

    LoadShippedFile();
    NewCard(HW_REV_9260);
    HOST_CHECK(BringUp9260() == NDIS_STATUS_SUCCESS);
    HOST_CHECK_MSG(Commands == RTL_NUMBER_OF(Expected), "%u commands", Commands);
    for (i = 0; i < RTL_NUMBER_OF(Expected); i++)
        HOST_CHECK_MSG(Sent[i] == Expected[i], "command %u is %#x, not %#x", i, Sent[i], Expected[i]);
    HOST_CHECK(IwlGet32(AuxStation + 4) == 4 && AuxStation[16] == 0 && AuxStation[35] == 4 && IwlGet32(AuxStation + 40) == 2);

    /* struct iwl_scan_config_v1 */
    HOST_CHECK(ScanConfigLength == 88 && IwlGet32(ScanConfig) == (0x2EF09 | 51u << 26));
    HOST_CHECK(IwlGet32(ScanConfig + 4) == 3 && IwlGet32(ScanConfig + 8) == 3 && IwlGet32(ScanConfig + 12) == 0x0FFF0FFF);
    HOST_CHECK(!IwlGet32(ScanConfig + 16) && !IwlGet32(ScanConfig + 20) && IwlGet32(ScanConfig + 24) == 0x5A2C6E0A);
    HOST_CHECK(!memcmp(ScanConfig + 28, Mac, 6) && !ScanConfig[34] && ScanConfig[35] == 0x0F);
    HOST_CHECK(ScanConfig[36] == 1 && ScanConfig[36 + 14] == 36 && ScanConfig[36 + 22] == 68 && ScanConfig[36 + 50] == 181 && !ScanConfig[36 + 51]);

    /* struct iwl_scan_req_umac, version 8, for a wildcard scan */
    Scanning = TRUE;
    HOST_CHECK(IwlScan(&Dev, &Fw, &Params) == NDIS_STATUS_SUCCESS);
    HOST_CHECK_MSG(ScanRequestLength == 1688, "%u bytes", ScanRequestLength);
    HOST_CHECK(!IwlGet32(Request) && !IwlGet32(Request + 4) && IwlGet32(Request + 8) == 6 && IwlGet16(Request + 12) == 0x2004 && !Request[15]);
    HOST_CHECK(Request[16] == 10 && !Request[17] && Request[19] == 2 && Request[20] == 10 && Request[21] == 2 && IwlGet16(Request + 22) == 300);
    HOST_CHECK(!IwlGet32(Request + 24) && !IwlGet32(Request + 32) && IwlGet32(Request + 40) == 6 && Request[44] == 110 && !Request[45]);
    HOST_CHECK(!Request[48] && Request[49] == sizeof(Scanned));
    for (i = 0; i < 52; i++)
    {
        const UCHAR *Channel = Request + 52 + 8 * i;
        ULONG Number = i < sizeof(Scanned) ? Scanned[i] : 0;
        BOOLEAN Active = Number && Number != 12 && Number != 13 && Number != 181;

        Wrong += IwlGet32(Channel) != Active || Channel[4] != Number || Channel[5] != !!Number || IwlGet16(Channel + 6);
    }
    HOST_CHECK_MSG(!Wrong, "%u channel entries are wrong", Wrong);
    HOST_CHECK(!IwlGet16(Request + 468) && Request[470] == 1 && !Request[474] && !IwlGet32(Request + 476));
    HOST_CHECK(!IwlGet16(Probe) && IwlGet16(Probe + 2) == 26 && IwlGet16(Probe + 4) == 26 && IwlGet16(Probe + 6) == 19);
    HOST_CHECK(IwlGet16(Probe + 8) == 45 && IwlGet16(Probe + 10) == 10 && IwlGet16(Probe + 12) == 55 && IwlGet16(Probe + 14) == 9);
    HOST_CHECK(Probe[16] == 0x40 && !memcmp(Probe + 16 + 10, Mac, 6) && !memcmp(Probe + 16 + 42, Elements, 3) && !memcmp(Probe + 16 + 55, Tpc, 9));

    /* What the scan heard */
    HOST_CHECK_MSG(Dev.BssCount == 2, "%u networks", Dev.BssCount);
    HOST_CHECK(Dev.Bss[0].Bssid[5] == 1 && Dev.Bss[0].Channel == 6 && Dev.Bss[0].Rssi == -40 && Dev.Bss[0].IsBeacon);
    HOST_CHECK(Dev.Bss[0].IeLength == 7 && !memcmp(Dev.Bss[0].Ies + 2, "alpha", 5) && Dev.Bss[0].DeviceTime == 0x11223344 && Dev.Bss[0].BeaconPeriod == 100);
    HOST_CHECK(Dev.Bss[1].Bssid[5] == 2 && Dev.Bss[1].Channel == 149 && Dev.Bss[1].Rssi == -70 && !Dev.Bss[1].IsBeacon);
    HOST_CHECK(!Dev.MlmeCount);

    Params.SsidLength[0] = 4;
    memcpy(Params.Ssid[0], "home", 4);
    HOST_CHECK(IwlScan(&Dev, &Fw, &Params) == NDIS_STATUS_SUCCESS);
    HOST_CHECK(IwlGet16(Request + 12) == 0x2014 && IwlGet16(Request + 22) == 100 && IwlGet32(Request + 52) == 1);
    HOST_CHECK(!Request[1008] && Request[1009] == 4 && !memcmp(Request + 1010, "home", 4));
    Params.Passive = TRUE;
    HOST_CHECK(IwlScan(&Dev, &Fw, &Params) == NDIS_STATUS_SUCCESS);
    HOST_CHECK(IwlGet16(Request + 12) == 0x200C && !IwlGet32(Request + 52));

    Scanning = FALSE;
    HOST_CHECK(IwlScan(&Dev, &Fw, &Params) == NDIS_STATUS_FAILURE);
    IwlStopDevice(&Dev);
    IwlPhyDbFree(&Dev);
    HOST_CHECK(!Dev.NicAccessCount);
}

/* Who keeps the channel rules: the firmware (0xC8 is asked) or the NVM, whose switch is in one of two places */
static VOID TestChannelRules(VOID)
{
    ULONG i, Old;

    LoadShippedFile();
    for (Old = 0; Old < 2; Old++)
    {
        BOOLEAN Asked = FALSE;

        NewCard(HW_REV_9260);
        IwlPut32(NvmVersion, Old ? 0xE38 : 0xE39);
        Regulatory[(Old ? 0x507 : 0x4C7) * 2] = 7;
        Regulatory[(Old ? 0x4C7 : 0x507) * 2] = 0;
        HOST_CHECK(BringUp9260() == NDIS_STATUS_SUCCESS && Dev.LarDisabled);
        for (i = 0; i < Commands; i++)
            Asked |= Sent[i] == 0x1C8;
        HOST_CHECK(!Asked && Dev.ChannelFlags[0] == 9 && Dev.ChannelFlags[50] == 1);
        HOST_CHECK(IwlGet32(ScanConfig) >> 26 == 19 && ScanConfig[36 + 13] == 36 && ScanConfig[36 + 18] == 181);
        IwlStopDevice(&Dev);
    }

    NewCard(HW_REV_9260);
    MccChannels = 52;
    HOST_CHECK(BringUp9260() == NDIS_STATUS_FAILURE && Sent[Commands - 1] == 0x1C8);
    IwlStopDevice(&Dev);
}

/* The loader enables every interrupt while the DPC of the last chunk still runs: the DPC must not take that back */
static VOID TestInterruptMaskRace(VOID)
{
    NewCard(HW_REV_9260);
    IwlIdentify(&Dev);
    IwlEnableFwLoadInt(&Dev);
    Csr[IWL_CSR_INT / 4] = IWL_CSR_INT_BIT_FH_TX;
    Race = TRUE;
    Interrupt();
    HOST_CHECK(!Race && Dev.FhTxDone);
    HOST_CHECK_MSG(Csr[IWL_CSR_INT_MASK / 4] == IWL_CSR_INI_SET_MASK, "the mask is %#x", Csr[IWL_CSR_INT_MASK / 4]);
}

/* The speed in units of 500 kbit/s of a rate in a link quality command (enum iwl_rate_plcp and RATE_MCS_CCK in fw/api/rs.h) */
static ULONG RateUnits(ULONG RateNFlags)
{
    static const UCHAR Ofdm[16] = { [13] = 12, [15] = 18, [5] = 24, [7] = 36, [9] = 48, [11] = 72, [1] = 96, [3] = 108 };
    ULONG Plcp = RateNFlags & 0xFF;

    if (RateNFlags & 0x200)
        return Plcp == 10 || Plcp == 20 || Plcp == 55 || Plcp == 110 ? Plcp / 5 : 0;
    return Plcp < 16 ? Ofdm[Plcp] : 0;
}

static VOID TestRates(VOID)
{
    /* SSID, supported rates 1b 2b 5.5b 11b 18 24 36 54, a channel, extended rates 6 9 12 48, and an element cut short */
    static const UCHAR Mixed[] = { 0, 1, 'x', 1, 8, 0x82, 0x84, 0x8B, 0x96, 36, 48, 72, 108, 3, 1, 6, 50, 4, 12, 18, 24, 96, 1, 9, 2 };
    static const UCHAR Old[] = { 1, 2, 0x82, 0x84 }, Unknown[] = { 1, 1, 0xFF };
    static const struct { const UCHAR *Ies; ULONG Length; BOOLEAN Is5Ghz; LONG Rssi; ULONG First, Last, Different; } Cases[] =
    {
        { Mixed, sizeof(Mixed), FALSE, -40, 108, 2, 12 }, { Mixed, sizeof(Mixed), FALSE, -65, 108, 2, 12 },
        { Mixed, sizeof(Mixed), FALSE, -66, 96, 2, 11 }, { Mixed, sizeof(Mixed), FALSE, -72, 48, 2, 9 },
        { Mixed, sizeof(Mixed), FALSE, -82, 12, 2, 4 }, { Mixed, sizeof(Mixed), FALSE, -83, 2, 2, 1 },
        { Mixed, sizeof(Mixed), TRUE, -40, 108, 12, 8 }, { Mixed, sizeof(Mixed), TRUE, -79, 24, 12, 3 },
        { Mixed, sizeof(Mixed), TRUE, -95, 12, 12, 1 }, { Old, sizeof(Old), FALSE, -40, 4, 2, 2 },
    };
    UCHAR Cmd[IWL_LQ_CMD_SIZE];
    ULONG i, Antennas, Try;

    HOST_CHECK(!IwlLegacyRateMask(NULL, 0, FALSE) && !IwlLegacyRateMask(Unknown, sizeof(Unknown), FALSE));
    HOST_CHECK(!IwlLegacyRateMask(Old, sizeof(Old), TRUE) && !IwlLegacyRateMask(Old, sizeof(Old) - 1, FALSE));
    HOST_CHECK(!IwlBuildLqCmd(Cmd, 0, 0, -40, 1));

    for (i = 0; i < RTL_NUMBER_OF(Cases); i++)
    {
        ULONG Mask = IwlLegacyRateMask(Cases[i].Ies, Cases[i].Length, Cases[i].Is5Ghz);

        for (Antennas = 1; Antennas <= 3; Antennas++)
        {
            ULONG Previous = 0, Different = 0, Wrong = 0;

            memset(Cmd, 0xEE, sizeof(Cmd));
            HOST_CHECK(IwlBuildLqCmd(Cmd, 5, Mask, Cases[i].Rssi, Antennas) == 88);
            HOST_CHECK(Cmd[0] == 5 && !IwlGet32(Cmd + 1) && Cmd[6] == (Antennas == 2 ? 2 : 1) && Cmd[7] == 3 && !IwlGet32(Cmd + 8));
            HOST_CHECK(IwlGet32(Cmd + 12) == (4000 | 3 << 16 | 1 << 24) && !IwlGet32(Cmd + 16) && !IwlGet32(Cmd + 84));
            for (Try = 0; Try < 16; Try++)
            {
                ULONG Rate = IwlGet32(Cmd + 20 + 4 * Try), Units = RateUnits(Rate);

                Wrong += !Units || (Try && Units > Previous) || Rate & ~(0xC2FFUL);
                Wrong += Rate >> 14 != (Antennas == 3 ? 1 + Try % 2 : Antennas);
                Different += Units != Previous;
                Previous = Units;
            }
            HOST_CHECK_MSG(!Wrong && Different == Cases[i].Different && Previous == Cases[i].Last &&
                           RateUnits(IwlGet32(Cmd + 20)) == Cases[i].First, "case %u, antennas %u: %u wrong, %u rates, from %u to %u",
                           i, Antennas, Wrong, Different, RateUnits(IwlGet32(Cmd + 20)), Previous);
            HOST_CHECK(IwlLqLinkSpeed(Cmd) == Cases[i].First * 5000);
        }
    }
}

static NDIS_MINIPORT_DRIVER_CHARACTERISTICS Miniport;
static ULONG SendCompletions;
static NDIS_HANDLE SendCompleteAdapter;

NDIS_STATUS NTAPI NdisMRegisterMiniportDriver(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath, NDIS_HANDLE Context,
                                              PNDIS_MINIPORT_DRIVER_CHARACTERISTICS Characteristics, PNDIS_HANDLE Handle)
{
    ULONG CopySize;
    NDIS_STATUS Status = Ndis6ValidateMiniportDriverCharacteristics(Characteristics, &CopySize);

    Miniport = *Characteristics;
    return Status == NDIS_STATUS_SUCCESS ? Ndis6ValidateMiniportDriverEntryPoints(Characteristics, FALSE) : Status;
}

VOID NTAPI NdisMSendNetBufferListsComplete(NDIS_HANDLE Adapter, PNET_BUFFER_LIST NetBufferLists, ULONG Flags)
{
    SendCompletions++;
    SendCompleteAdapter = Adapter;
}

static VOID TestRegistration(VOID)
{
    NTSTATUS Status = DriverEntry(NULL, NULL);

    HOST_CHECK_MSG(Status == NDIS_STATUS_SUCCESS, "NDIS refuses the driver with %#x", (unsigned)Status);
}

/* NDIS halts the adapter after the notification; until then sends and requests get NDIS_STATUS_NOT_ACCEPTED */
static VOID TestSurpriseRemoval(VOID)
{
    NET_DEVICE_PNP_EVENT Event = { .DevicePnPEvent = NdisDevicePnPEventPowerProfileChanged };
    NDIS_HARDWARE_STATUS HardwareStatus;
    NDIS_OID_REQUEST Request = { .RequestType = NdisRequestQueryInformation };
    NET_BUFFER_LIST Lists[2];
    UCHAR Adapter;

    if (!Miniport.DevicePnPEventNotifyHandler || !Miniport.CancelSendHandler)
        return;

    NewCard(HW_REV_7265D);
    Dev.AdapterHandle = &Adapter;
    Request.DATA.QUERY_INFORMATION.Oid = OID_GEN_HARDWARE_STATUS;
    Request.DATA.QUERY_INFORMATION.InformationBuffer = &HardwareStatus;
    Request.DATA.QUERY_INFORMATION.InformationBufferLength = sizeof(HardwareStatus);
    memset(Lists, 0, sizeof(Lists));
    NET_BUFFER_LIST_NEXT_NBL(&Lists[0]) = &Lists[1];

    Miniport.DevicePnPEventNotifyHandler(&Dev, &Event);
    HOST_CHECK(Miniport.OidRequestHandler(&Dev, &Request) == NDIS_STATUS_SUCCESS);
    Miniport.SendNetBufferListsHandler(&Dev, Lists, 0, 0);
    HOST_CHECK(SendCompletions == 1 && NET_BUFFER_LIST_STATUS(&Lists[0]) == NDIS_STATUS_SUCCESS);
    HOST_CHECK_MSG(SendCompleteAdapter == &Adapter, "completed for %p, the adapter is %p",
                   SendCompleteAdapter, (PVOID)&Adapter);
    Miniport.CancelSendHandler(&Dev, NULL);
    HOST_CHECK(SendCompletions == 1);

    Event.DevicePnPEvent = NdisDevicePnPEventSurpriseRemoved;
    Miniport.DevicePnPEventNotifyHandler(&Dev, &Event);
    HOST_CHECK(Miniport.OidRequestHandler(&Dev, &Request) == NDIS_STATUS_NOT_ACCEPTED);
    Miniport.SendNetBufferListsHandler(&Dev, Lists, 0, 0);
    HOST_CHECK(SendCompletions == 2 && NET_BUFFER_LIST_STATUS(&Lists[0]) == NDIS_STATUS_NOT_ACCEPTED &&
               NET_BUFFER_LIST_STATUS(&Lists[1]) == NDIS_STATUS_NOT_ACCEPTED);
}

static VOID TestPause(VOID)
{
    NDIS_MINIPORT_PAUSE_PARAMETERS Pause = {0};
    NDIS_MINIPORT_RESTART_PARAMETERS Restart = {0};
    NET_BUFFER_LIST List = {0};
    UCHAR Adapter;

    NewCard(HW_REV_7265D);
    Dev.AdapterHandle = &Adapter;
    SendCompletions = 0;
    HOST_CHECK(Miniport.PauseHandler(&Dev, &Pause) == NDIS_STATUS_SUCCESS);
    Miniport.SendNetBufferListsHandler(&Dev, &List, 0, 0);
    HOST_CHECK(SendCompletions == 1 && NET_BUFFER_LIST_STATUS(&List) == NDIS_STATUS_PAUSED);
    HOST_CHECK(Miniport.RestartHandler(&Dev, &Restart) == NDIS_STATUS_SUCCESS);
    Miniport.SendNetBufferListsHandler(&Dev, &List, 0, 0);
    HOST_CHECK(SendCompletions == 2 && NET_BUFFER_LIST_STATUS(&List) == NDIS_STATUS_SUCCESS);
}

int main(void)
{
    TestRegistration();
    TestSurpriseRemoval();
    TestPause();
    TestParser();
    TestIdentify();
    TestStart9260();
    TestFailedStart9260();
    TestCommands();
    TestPaging(1, 1, 1);
    TestPaging(9, 2, 1);
    TestPaging(256, 32, 8);
    TestBadPaging();
    TestShippedFile();
    TestReceive();
    Test7265();
    TestInterruptMaskRace();
    TestRates();
    TestScan9260();
    TestChannelRules();
    return HOST_CHECK_DONE();
}
