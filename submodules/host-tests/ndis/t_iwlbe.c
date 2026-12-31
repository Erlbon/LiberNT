/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     An Intel Wi-Fi 7 BE201 driven by iwlbe, from start-up to data in a WPA2 network, against a model of the card
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/network/dd/iwlbe/iwlbe.h"
#include <hostrt.h>
#include <setjmp.h>

static ULONG ReadRegister(volatile ULONG *Register);
static VOID WriteRegister(volatile ULONG *Register, ULONG Value);

#undef READ_REGISTER_ULONG
#undef WRITE_REGISTER_ULONG
#define READ_REGISTER_ULONG ReadRegister
#define WRITE_REGISTER_ULONG WriteRegister

#include "drivers/network/dd/iwlbe/iwlbe_hw.c"
#include "drivers/network/dd/iwlbe/iwlbe_mld.c"
#include "drivers/network/dd/iwl7000/iwl7000_calib.c"
#include "drivers/network/dd/iwl7000/iwl7000_mlme.c"
#include "drivers/network/dd/iwl7000/iwl7000_oid.c"
#include "drivers/network/dd/iwl7000/iwl7000_scan.c"
static VOID NTAPI IwlBeReturn(NDIS_HANDLE MiniportAdapterContext, PNET_BUFFER_LIST NetBufferLists, ULONG ReturnFlags);
static NTSTATUS NTAPI UnusedDriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath);
#define DriverEntry UnusedDriverEntry
#include "drivers/network/dd/iwlbe/iwlbe.c"
#undef DriverEntry

#define ARENA_SIZE  0x2000000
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
    ULONG Sku;
    ULONG Answers;              /* how many commands are answered before the firmware hangs */
    BOOLEAN Unordered;          /* other messages come before the answer to a command */
    BOOLEAN NoAck, RefuseAuth, Hidden, NoQueue, Open, SpeedsOff, NoSession;
    BOOLEAN AirClearsOnSleep;   /* the frames in flight get acknowledged while the driver sleeps */
    BOOLEAN Rekeying;           /* no frame queued before may be unsent when the pairwise key goes */
    ULONG Channel, Skus, Widths;        /* abilities in the card's memory, and the widths its channels may have */
    UCHAR Offer[128], Grant[128];       /* the access point's elements for the newer rates in its beacon and its answer */
    ULONG OfferLength, GrantLength;
} Card;

/* The firmware */
#define QUEUE_A     32          /* its low five bits are the command queue's */
#define QUEUE_B     300
static struct
{
    ULONG CommandRead, FreeRead, FreeWrite, UsedWrite, Commands, Sleeps;
    BOOLEAN Pnvm, Mac, Link, LinkActive, Phy, Station, Session, Flushed;
    ULONG Aid, MacAid, Keys, Width, Control, Sessions;
    struct { ULONG Id, Tid, Read, Done; ULONGLONG Ring, ByteCounts; } Queue[2];
} Fw;
static struct { ULONG Id, Length; UCHAR Data[2048]; } Log[512];
static ULONG Logged;
static UCHAR Sent[IWL_TX_SLOT_SIZE];
static ULONG SentLength, SentFlags, SentFrames, SentQueue, LastSequence[2], SentHeader;
static UCHAR Joined[512];
static ULONG JoinedLength;
static ULONG FrameOrder = 0x7F000000;   /* of the next frame that arrives: the firmware's ordering, and its place in an A-MSDU */
static UCHAR FramePart;

/* The system */
static IWLBE_DEVICE *Device;
static PKSTART_ROUTINE ThreadStart;
static PVOID ThreadContext;
static BOOLEAN InThread;
static jmp_buf ThreadWait;
static ULONG Indicated[64], IndicatedCount, ReceivedLength, ReceivedFrames, CompletedLists;
static UCHAR Received[2048];
static BOOLEAN KeepReceived;
static PNET_BUFFER_LIST Kept;
static NDIS_MINIPORT_DRIVER_CHARACTERISTICS Miniport;
static ULONG Exemption, PauseCompletions;
static BOOLEAN PauseInIndication;
static LONG Pools, InterruptRegistered, WorkItems;
static NDIS_IO_WORKITEM_ROUTINE Work;
static CHAR Order[256];                 /* the first payload byte of the frames that the system got */
static ULONG Ordered;

static const UCHAR Bssid[6] = { 0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0x01 };
static const UCHAR Own[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 }, Burned[6] = { 0x06, 0x00, 0xAA, 0xBB, 0xCC, 0xDD };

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

/* The firmware puts one message in the next free buffer, behind a short one the driver does not know */
static VOID Receive(UCHAR Command, UCHAR Group, USHORT Sequence, const VOID *Payload, ULONG Length)
{
    const UCHAR *Context = FromPa(Csr64(0x118), 104), *Entry;
    ULONGLONG ScratchPa, FreePa, UsedPa, ClosedPa, BufferPa;
    UCHAR *Buffer;
    ULONG End = 128 + ((8 + Length + 63) & ~63);

    HOST_CHECK_MSG(Fw.FreeRead != Fw.FreeWrite, "the card has no free buffer");
    HOST_CHECK(End <= 4096);
    memcpy(&ScratchPa, Context + 88, 8);
    memcpy(&ClosedPa, Context + 16, 8);
    memcpy(&UsedPa, Context + 60, 8);
    memcpy(&FreePa, (PUCHAR)FromPa(ScratchPa, 1724) + 48, 8);
    HOST_CHECK(!(FreePa & 0xFFFF) && !(UsedPa & 0x3FFF));

    Entry = (const UCHAR *)FromPa(FreePa, 65536) + 16 * Fw.FreeRead;
    memcpy(&BufferPa, Entry + 8, 8);
    Buffer = FromPa(BufferPa, 4096);
    memset(Buffer, 0xEE, 4096);
    *(PULONG)Buffer = 4 + 61;
    Buffer[4] = 0x77;
    *(PULONG)(Buffer + 128) = 4 + Length;
    Buffer[128 + 4] = Command;
    Buffer[128 + 5] = Group;
    *(PUSHORT)(Buffer + 128 + 6) = Sequence;
    if (Length)
        memcpy(Buffer + 128 + 8, Payload, Length);
    if (End < 4096)
        *(PULONG)(Buffer + End) = 0x55550000;
    /* A driver that trusts a wrong number would find a good message behind its buffers */
    if (Card.WrongId)
        memcpy(FromPa(BufferPa + (Card.WrongId - 1) * 4096, 4096), Buffer, 4096);
    *(PUSHORT)((PUCHAR)FromPa(UsedPa, 16384) + 4 * Fw.UsedWrite) = Card.WrongId ? Card.WrongId : *(const USHORT *)Entry;
    ((PUCHAR)FromPa(UsedPa, 16384))[4 * Fw.UsedWrite + 2] = 0;
    Fw.FreeRead = (Fw.FreeRead + 1) % 4096;
    Fw.UsedWrite = (Fw.UsedWrite + 1) % 4096;
    *(PUSHORT)FromPa(ClosedPa, 2) = (USHORT)Fw.UsedWrite;
    Csr[0x08 / 4] |= 0x80000000;
}

/* New receive buffers; the first ones let the firmware say that it runs */
static VOID Deliver(ULONG WritePointer)
{
    UCHAR Alive[152] = {0};
    BOOLEAN First = !Fw.FreeWrite && !Fw.FreeRead;
    ULONG i;

    HOST_CHECK(!(WritePointer & 7) && WritePointer < 4096 && WritePointer != Fw.FreeWrite);
    if (!Booted)
    {
        EarlyDoorbells++;
        return;
    }
    Fw.FreeWrite = WritePointer;
    if (Card.NoMessage || !First)
        return;
    for (i = 0; i < Card.OtherPackets; i++)
        Receive(0x77, 0, 0x8000, NULL, 0);
    *(PUSHORT)Alive = Card.Status;
    *(PULONG)(Alive + 116) = Card.Sku;
    Receive(1, i & 1, 0x8000, Alive, sizeof(Alive));
}

/* The driver has put the radio's data for this card in place: two sections of the file, one behind the other */
static VOID LoadPnvm(VOID)
{
    static const ULONG Lengths[] = { 1656, 28292 };
    const UCHAR *Scratch, *Found = File;
    ULONGLONG ScratchPa, ListPa, Address;
    ULONG i;

    memcpy(&ScratchPa, (PUCHAR)FromPa(Csr64(0x118), 104) + 88, 8);
    Scratch = FromPa(ScratchPa, 1724);
    memcpy(&ListPa, Scratch + 16, 8);
    if (Card.Sku == 0x51120)
    {
        HOST_CHECK(*(const ULONG *)(Scratch + 24) == Lengths[0] + Lengths[1]);
        for (i = 0; i < 2 && Found; i++)
        {
            memcpy(&Address, (PUCHAR)FromPa(ListPa, 512) + 8 * i, 8);
            Found = memmem(Found, File + FileLength - Found, FromPa(Address, Lengths[i]), Lengths[i]);
            HOST_CHECK(Found != NULL);
        }
    }
    else
    {
        HOST_CHECK(!ListPa);
    }
    Fw.Pnvm = TRUE;
    Receive(0xFE, 0x0C, 0x8000, NULL, 0);
}

static VOID ReceiveFrame(const UCHAR *Frame, ULONG Length, UCHAR Channel, ULONG Status, UCHAR Flags1, UCHAR Flags2)
{
    static UCHAR Packet[64 + 2048];

    memset(Packet, 0, 64);
    IwlPut16(Packet, Length);
    Packet[2] = Flags1;
    Packet[3] = Flags2;
    IwlPut32(Packet + 12, Status);
    Packet[40] = 50;
    Packet[41] = 45;
    Packet[42] = Channel;
    Packet[4] = FramePart;
    IwlPut32(Packet + 16, FrameOrder);
    FrameOrder = 0x7F000000;
    FramePart = 0;
    IwlPut32(Packet + 44, 0x1000);
    memcpy(Packet + 64, Frame, Length);
    Receive(0xC1, 0, 0x8000, Packet, 64 + Length);
}

static VOID ReceiveBeacon(const UCHAR *Address, const char *Name, UCHAR Channel, BOOLEAN Secure)
{
    static const UCHAR Rates2[] = { 1, 8, 0x82, 0x84, 0x8B, 0x96, 12, 18, 24, 36, 50, 4, 48, 72, 96, 108, 42, 1, 2 };
    static const UCHAR Rates5[] = { 1, 8, 0x8C, 18, 0x98, 36, 0xB0, 72, 96, 108 };
    static const UCHAR Tim[] = { 5, 4, 0, 3, 0, 0 };
    static const UCHAR Rsn[] = { 48, 20, 1, 0, 0, 15, 0xAC, 4, 1, 0, 0, 15, 0xAC, 4, 1, 0, 0, 15, 0xAC, 2, 0, 0 };
    UCHAR Frame[512] = { 0x80 }, *End = Frame + 36;

    memset(Frame + 4, 0xFF, 6);
    memcpy(Frame + 10, Address, 6);
    memcpy(Frame + 16, Address, 6);
    Frame[32] = 100;
    Frame[34] = Secure ? 0x31 : 0x21;
    Frame[35] = 4;
    *End++ = 0;
    *End++ = (UCHAR)strlen(Name);
    End = mempcpy(End, Name, strlen(Name));
    End = Channel > 14 ? mempcpy(End, Rates5, sizeof(Rates5)) : mempcpy(End, Rates2, sizeof(Rates2));
    End = mempcpy(End, Tim, sizeof(Tim));
    if (Secure)
        End = mempcpy(End, Rsn, sizeof(Rsn));
    if (!memcmp(Address, Bssid, 6))
        End = mempcpy(End, Card.Offer, Card.OfferLength);
    ReceiveFrame(Frame, (ULONG)(End - Frame), Channel, 3, 0, 0);
}

static VOID ReceiveNetworks(VOID)
{
    static const UCHAR Other[6] = { 0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0x02 };

    if (!Card.Hidden)
        ReceiveBeacon(Bssid, "home", (UCHAR)Card.Channel, !Card.Open);
    ReceiveBeacon(Other, "cafe", 11, FALSE);
}

/* The access point answers what the station asks */
static VOID AccessPoint(const UCHAR *Frame, ULONG Length)
{
    static const UCHAR Rates[] = { 1, 4, 0x82, 0x84, 0x8B, 0x96 };
    UCHAR Answer[36 + sizeof(Card.Grant)] = {0};

    memcpy(Answer + 4, Own, 6);
    memcpy(Answer + 10, Bssid, 6);
    memcpy(Answer + 16, Bssid, 6);
    if (Frame[0] == 0xB0)
    {
        Answer[0] = 0xB0;
        Answer[26] = 2;
        Answer[28] = Card.RefuseAuth;
        ReceiveFrame(Answer, 30, (UCHAR)Card.Channel, 3, 0, 0);
    }
    else if (Frame[0] == 0x00)
    {
        Answer[0] = 0x10;
        Answer[28] = 5;
        Answer[29] = 0xC0;
        memcpy(Answer + 30, Rates, sizeof(Rates));
        memcpy(Answer + 36, Card.Grant, Card.GrantLength);
        HOST_CHECK(Length <= sizeof(Joined));
        memcpy(Joined, Frame, Length);
        JoinedLength = Length;
        ReceiveFrame(Answer, 36 + Card.GrantLength, (UCHAR)Card.Channel, 3, 0, 0);
    }
}

static VOID Acknowledge(ULONG Use, ULONG Read)
{
    UCHAR Response[48] = { 1 };

    IwlPut16(Response + 36, Fw.Queue[Use].Id);
    Response[40] = 1;
    IwlPut16(Response + 44, Read);
    Fw.Queue[Use].Done = Read;
    Receive(0x1C, 0, (USHORT)((Fw.Queue[Use].Id & 0x1F) << 8 | ((Read - 1) & 0xFF)), Response, sizeof(Response));
}

/* Collects what a transmit descriptor points to */
static ULONG Gather(const UCHAR *Descriptor, PUCHAR Out, ULONG Size)
{
    ULONG i, Length, Total = 0;
    ULONGLONG Address;

    for (i = 0; i < IwlGet16(Descriptor); i++)
    {
        Length = IwlGet16(Descriptor + 2 + 10 * i);
        memcpy(&Address, Descriptor + 4 + 10 * i, 8);
        HOST_CHECK(Total + Length <= Size && (i || Length <= 20));
        memcpy(Out + Total, FromPa(Address, Length), Length);
        Total += Length;
    }
    return Total;
}

static VOID Transmit(ULONG Id, ULONG WritePointer)
{
    ULONG Use = Id == QUEUE_A ? 0 : 1, Index, Total, Pad, Qos;
    UCHAR Data[IWL_TX_SLOT_SIZE];
    const UCHAR *Descriptor;

    HOST_CHECK_MSG(Fw.Queue[Use].Id == Id, "queue %u is not there", Id);
    while (Fw.Queue[Use].Id && Fw.Queue[Use].Read != WritePointer)
    {
        Index = Fw.Queue[Use].Read % 256;
        Descriptor = (PUCHAR)FromPa(Fw.Queue[Use].Ring, 65536) + 256 * Index;
        Total = Gather(Descriptor, Data, sizeof(Data));
        HOST_CHECK(IwlGet16(Descriptor) == 3 && Total > 32 + 24);
        HOST_CHECK(Data[0] == 0x1C && !Data[1] && IwlGet16(Data + 2) == ((Id & 0x1F) << 8 | Index));
        Qos = (Data[32] & 0x8C) == 0x88;
        Pad = Qos ? 2 : 0;
        SentHeader = Qos ? 26 : 24;
        SentLength = Total - 32 - Pad;
        HOST_CHECK(IwlGet16(Data + 4) == SentLength && IwlGet32(Data + 8) == (Qos ? 13 << 8 | 1 << 13 : 12 << 8));
        HOST_CHECK(((PUSHORT)FromPa(Fw.Queue[Use].ByteCounts, 8192))[Index] == SentLength);
        HOST_CHECK(IwlGet16(Descriptor + 2) + IwlGet16(Descriptor + 12) == 32 + SentHeader + Pad);
        memcpy(Sent, Data + 32, SentHeader);
        memcpy(Sent + SentHeader, Data + 32 + SentHeader + Pad, SentLength - SentHeader);
        HOST_CHECK(!Qos || (!IwlGet16(Sent + 24) && Card.GrantLength));
        SentFlags = IwlGet16(Data + 6);
        SentQueue = Id;
        HOST_CHECK(!!(Sent[1] & 0x40) == !(SentFlags & 2));
        HOST_CHECK(!(SentFlags & 2) || !(Fw.Keys & 0xF0) || (Sent[0] & 0x0C) != 0x08 || !memcmp(Sent + SentHeader, IwlEapolSnap, 8));
        HOST_CHECK((Sent[0] & 0x0C) == (Use ? 0x08 : 0x00));
        HOST_CHECK(LastSequence[Qos] == MAXULONG || IwlGet16(Sent + 22) == ((LastSequence[Qos] + 0x10) & 0xFFF0));
        HOST_CHECK(Fw.LinkActive && Fw.Station && (Fw.Session || Fw.MacAid || Sent[0] == 0xC0));
        LastSequence[Qos] = IwlGet16(Sent + 22);
        SentFrames++;
        Fw.Queue[Use].Read = (Fw.Queue[Use].Read + 1) & 0xFFFF;
        if (!Card.NoAck)
            Acknowledge(Use, Fw.Queue[Use].Read);
        AccessPoint(Sent, SentLength);
    }
}

/* What the firmware does with a command. It checks that things are made before they are used and still unused when removed. */
static ULONG Command(ULONG Id, const UCHAR *Data, ULONG Length, PUCHAR Response)
{
    ULONG i, Use;

    switch (Id)
    {
        case 0x203: HOST_CHECK(Length == 4 && IwlGet32(Data) == 4 && Fw.Pnvm); break;
        case 0x16A: HOST_CHECK(Length == 28 && IwlGet32(Data) == 0x00330018 && IwlGet32(Data + 4)); break;
        case 0xC02:
            HOST_CHECK(Length == 4);
            IwlPut32(Response + 8, Card.Skus);
            IwlPut32(Response + 12, 3);
            IwlPut32(Response + 16, 3);
            IwlPut32(Response + 20, 1);
            IwlPut32(Response + 24, 110);
            for (i = 0; i < 110; i++)
                IwlPut32(Response + 28 + 4 * i, 0x0B | Card.Widths);
            return 488;
        case 0x198: HOST_CHECK(Length == 4 && IwlGet32(Data) == 3); break;
        case 0x19B: HOST_CHECK(Length == 8); break;
        case 0x201: HOST_CHECK(Length == 8 && IwlGet32(Data) == 0x0A && IwlGet32(Data + 4) == 12000); break;
        case 0x404: HOST_CHECK(Length == 20); break;
        case 0x10C: HOST_CHECK(Length == 12 && IwlGet32(Data + 4) == 3 && IwlGet32(Data + 8) == 3); break;
        case 0x177: HOST_CHECK(Length == 4); break;
        case 0x1C8:
            HOST_CHECK(Length == 28 && !(Fw.MacAid && Data[2] == 5));
            IwlPut16(Response + 4, IwlGet16(Data) == 0x5A5A ? 0x4E4F : IwlGet16(Data));
            IwlPut32(Response + 20, 110);
            /* Channel 13 is not allowed, and on 5 GHz a station only listens */
            for (i = 0; i < 110; i++)
                IwlPut32(Response + 24 + 4 * i, i == 12 ? 0 : (i < 14 ? 0x0B : 0x03) | Card.Widths);
            return 24 + 4 * 110;
        case 0x1A9: HOST_CHECK(Length == 20 && Fw.Mac && IwlGet16(Data + 6) >= 25); break;
        case 0x308:
            HOST_CHECK(Length == 56 && IwlGet32(Data + 4) == (Fw.Mac ? 2 : 1) && IwlGet32(Data + 8) == 5 && !memcmp(Data + 12, Card.Strap[0] ? Own : Burned, 6));
            Fw.Mac = TRUE;
            Fw.MacAid = Data[36] ? IwlGet16(Data + 40) : 0;
            HOST_CHECK(!Data[36] || (Fw.Station && Fw.MacAid == Fw.Aid));
            break;
        case 0x309:
            HOST_CHECK(Length == 208 && Fw.Mac && IwlGet32(Data) == (Fw.Link ? 2 : 1) && !memcmp(Data + 16, Card.Strap[0] ? Own : Burned, 6));
            HOST_CHECK(IwlGet32(Data + 12) == (Fw.Phy ? 0 : 0xFFFFFFFF));
            Fw.Link = TRUE;
            if (IwlGet32(Data) == 2)
            {
                HOST_CHECK(IwlGet32(Data + 28) == Fw.LinkActive || (IwlGet32(Data + 24) & 1));
                HOST_CHECK(!IwlGet32(Data + 28) || Fw.Phy);
                HOST_CHECK(IwlGet32(Data + 28) || !Fw.Station);
                Fw.LinkActive = !!IwlGet32(Data + 28);
            }
            break;
        case 0x108:
            HOST_CHECK(Length == 32 && !Fw.LinkActive && IwlGet32(Data + 4) == (Fw.Phy ? 2 : 1));
            HOST_CHECK(IwlGet32(Data + 8) == Card.Channel && Data[12] == (Card.Channel <= 14));
            HOST_CHECK((Fw.Phy || !Data[13]) && IwlGet32(Data + 28) == (Data[14] ^ 4));
            Fw.Width = Data[13];
            Fw.Control = Data[14];
            Fw.Phy = TRUE;
            break;
        case 0x305:
            HOST_CHECK(Length == 24 && Fw.LinkActive);
            Fw.Session = IwlGet32(Data + 4) == 1;
            break;
        case 0x30A:
            HOST_CHECK(Length == 112 && Fw.LinkActive && !memcmp(Data + 8, Bssid, 6) && !memcmp(Data + 16, Bssid, 6));
            Fw.Station = TRUE;
            Fw.Flushed = FALSE;
            Fw.Aid = IwlGet32(Data + 28);
            break;
        case 0x30C:
            HOST_CHECK(Length == 4 && Fw.Station && !Fw.Keys && !Fw.Sessions && !Fw.Queue[0].Id && !Fw.Queue[1].Id);
            Fw.Station = FALSE;
            break;
        case 0x50F: HOST_CHECK(Length == 44 && Fw.Station && Data[10] == 3 && IwlGet16(Data + 14) && Data[8] <= Fw.Width); break;
        case 0x516:
            HOST_CHECK(Length == 16 && Fw.Station && Fw.Aid && IwlGet32(Data + 4) == 1 << IWL_AP_STA_ID && Data[8] < 8);
            i = 1 << Data[8];
            HOST_CHECK(!!(Fw.Sessions & i) == (IwlGet32(Data) == 2));
            if (IwlGet32(Data) == 2)
            {
                Fw.Sessions &= ~i;
                break;
            }
            HOST_CHECK(!IwlGet32(Data) && IwlGet16(Data + 14) && IwlGet16(Data + 14) <= 64);
            IwlPut32(Response, Card.NoSession ? 0xFFFFFFFF : 3 + Data[8]);
            if (!Card.NoSession)
                Fw.Sessions |= i;
            break;
        case 0x517:
            HOST_CHECK(Length == 36 && Fw.Station && Data[4] == 1 << IWL_AP_STA_ID);
            Use = Data[8] == 15 ? 0 : 1;
            HOST_CHECK(!!Fw.Queue[Use].Id == (IwlGet32(Data) == 1));
            memset(&Fw.Queue[Use], 0, sizeof(Fw.Queue[Use]));
            if (IwlGet32(Data) == 1)
            {
                HOST_CHECK(Fw.Flushed);
                break;
            }
            if (Use && Card.NoQueue)
                return 8;
            HOST_CHECK(IwlGet32(Data + 16) == 5);
            Fw.Queue[Use].Id = Use ? QUEUE_B : QUEUE_A;
            Fw.Queue[Use].Read = Fw.Queue[Use].Done = 0xFFFA;
            memcpy(&Fw.Queue[Use].ByteCounts, Data + 20, 8);
            memcpy(&Fw.Queue[Use].Ring, Data + 28, 8);
            IwlPut16(Response, Fw.Queue[Use].Id);
            IwlPut16(Response + 4, Fw.Queue[Use].Read);
            return 8;
        case 0x11E:
            HOST_CHECK(Length == 8 && Fw.Station);
            Fw.Flushed = TRUE;
            HOST_CHECK(IwlBeQueueFrame(Device, IwlBeQueueData, File, 100, 2) == NDIS_STATUS_FAILURE);
            IwlPut16(Response + 2, 2);
            for (i = 0; i < 2; i++)
            {
                IwlPut16(Response + 4 + 8 * i + 2, Fw.Queue[i].Id);
                IwlPut16(Response + 4 + 8 * i + 6, Fw.Queue[i].Read);
            }
            return 132;
        case 0x518:
            HOST_CHECK(Length == 80 && Fw.Station && Fw.MacAid && Data[4] == 1 << IWL_AP_STA_ID);
            i = 1 << (Data[8] + (Data[12] & 0x40 ? 0 : 4));
            HOST_CHECK(!!(Fw.Keys & i) == (IwlGet32(Data) == 3) && (Data[12] & 7) == 2);
            HOST_CHECK(!Card.Rekeying || IwlGet32(Data) != 3 || (Data[12] & 0x40) || Fw.Queue[1].Done == Fw.Queue[1].Read);
            Fw.Keys ^= i;
            break;
        case 0x10D: HOST_CHECK(Length == 1948); break;
        default: HostFail("the driver sent the unknown command %#x", Id);
    }
    return 4;
}

static VOID Execute(ULONG WritePointer)
{
    static const UCHAR Complete[16] = { [6] = 1 };
    static const UCHAR Started[16] = { [4] = 1, [8] = 1 };
    const UCHAR *Context = FromPa(Csr64(0x118), 104);
    UCHAR Data[4096], Response[1024] = {0};
    ULONG Id, Length, Total;
    ULONGLONG Ring;

    memcpy(&Ring, Context + 52, 8);
    Total = Gather((PUCHAR)FromPa(Ring, 32768) + 256 * (Fw.CommandRead % 128), Data, sizeof(Data));
    Fw.CommandRead = (Fw.CommandRead + 1) & 0xFFFF;
    HOST_CHECK(Fw.CommandRead == WritePointer);
    HOST_CHECK(Data[2] == (UCHAR)(WritePointer - 1) && !Data[3] && IwlGet16(Data + 4) == Total - 8);
    if (Fw.Commands++ >= Card.Answers)
        return;

    Id = Data[1] << 8 | Data[0];
    HOST_CHECK(Logged < RTL_NUMBER_OF(Log) && Total - 8 <= sizeof(Log[0].Data));
    Log[Logged].Id = Id;
    Log[Logged].Length = Total - 8;
    memcpy(Log[Logged++].Data, Data + 8, Total - 8);

    Length = Command(Id, Data + 8, Total - 8, Response);
    if (Card.Unordered && Fw.Queue[0].Id)
    {
        UCHAR Response2[48] = { 1 };

        /* The response to an old frame of the management queue, which has the number of this command */
        IwlPut16(Response2 + 36, QUEUE_A);
        IwlPut16(Response2 + 44, Fw.Queue[0].Read);
        Receive(0x1C, 0, IwlGet16(Data + 2), Response2, sizeof(Response2));
    }
    if (Id == 0x305 && Fw.Session && Card.Unordered)
        Receive(0xFB, 3, 0x8000, Started, sizeof(Started));
    Receive(Data[0], Data[1], IwlGet16(Data + 2), Response, Length);
    if (Id == 0x305 && Fw.Session && !Card.Unordered)
        Receive(0xFB, 3, 0x8000, Started, sizeof(Started));
    if (Id == 0x16A)
        Receive(0x04, 0, 0x8000, NULL, 0);
    if (Id == 0x10D)
    {
        ReceiveNetworks();
        Receive(0x0F, 1, 0x8000, Complete, sizeof(Complete));
    }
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
                memset(&Fw, 0, sizeof(Fw));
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
            else if (PrphWrite == 0x03D05C04)
                LoadPnvm();
            else
                HostFail("the driver wrote the unknown address %#x", PrphWrite);
            return;
        case 0x460:
            if (Value >> 16 == 512)
                Deliver(Value & 0xFFFF);
            else if (!(Value >> 16))
                Execute(Value);
            else
                Transmit(Value >> 16, Value & 0xFFFF);
            return;
    }
    Csr[Offset / 4] = Value;
}

/* NDIS and the kernel */
static VOID Interrupt(VOID)
{
    BOOLEAN QueueDpc;
    ULONG Processors, Rounds;

    for (Rounds = 0; InterruptRegistered && !Card.Dead && (Csr[0x08 / 4] & Csr[0x0C / 4]); Rounds++)
    {
        if (Rounds == 100)
            HostFail("interrupt %#x stays raised", Csr[0x08 / 4]);
        if (IwlBeInterrupt(Device, &QueueDpc, &Processors) && QueueDpc)
        {
            HostIrql = DISPATCH_LEVEL;
            IwlBeInterruptDpc(Device, NULL, NULL, NULL);
            HostIrql = PASSIVE_LEVEL;
        }
    }
}

VOID NTAPI NdisMSleep(ULONG Microseconds)
{
    HOST_CHECK(HostIrql == PASSIVE_LEVEL);
    HostSetInterruptTime(HostGetInterruptTime() + Microseconds * 10);
    if (Fw.LinkActive && ++Fw.Sleeps % 50 == 0 && !Card.Dead && Fw.Commands <= Card.Answers)
        ReceiveBeacon(Bssid, "home", (UCHAR)Card.Channel, !Card.Open);
    /* The system gives a frame back only after the card has stopped */
    if (Kept && !Device->Owned)
    {
        IwlBeReturn(Device, Kept, 0);
        Kept = NULL;
    }
    if (Card.AirClearsOnSleep)
    {
        Card.AirClearsOnSleep = FALSE;
        Acknowledge(1, Fw.Queue[1].Read);
    }
    Interrupt();
    /* The system's worker runs while the driver's own thread sleeps outside a command */
    if (Work && !Device->CommandBusy)
    {
        NDIS_IO_WORKITEM_ROUTINE Routine = Work;

        Work = NULL;
        Routine(Device, &WorkItems);
    }
}

NDIS_HANDLE NTAPI NdisAllocateIoWorkItem(NDIS_HANDLE Adapter) { WorkItems++; return &WorkItems; }
VOID NTAPI NdisFreeIoWorkItem(NDIS_HANDLE Item) { HOST_CHECK(!Work); WorkItems--; }

VOID NTAPI NdisQueueIoWorkItem(NDIS_HANDLE Item, NDIS_IO_WORKITEM_ROUTINE Routine, PVOID Context)
{
    HOST_CHECK(Item == &WorkItems && !Work && Context == Device);
    Work = Routine;
}

NDIS_STATUS NTAPI NdisMRegisterInterruptEx(NDIS_HANDLE Adapter, NDIS_HANDLE Context, PNDIS_MINIPORT_INTERRUPT_CHARACTERISTICS Characteristics, PNDIS_HANDLE Handle)
{
    HOST_CHECK(Context == Device && Characteristics->InterruptHandler == IwlBeInterrupt);
    *Handle = &InterruptRegistered;
    InterruptRegistered++;
    return NDIS_STATUS_SUCCESS;
}

VOID NTAPI NdisMDeregisterInterruptEx(NDIS_HANDLE Handle)
{
    HOST_CHECK(Handle == &InterruptRegistered && SharedBlocks >= 0);
    InterruptRegistered--;
}

NDIS_HANDLE NTAPI NdisAllocateNetBufferListPool(NDIS_HANDLE Handle, PNET_BUFFER_LIST_POOL_PARAMETERS Parameters)
{
    HOST_CHECK(Parameters->fAllocateNetBuffer && Parameters->ContextSize >= sizeof(IWL_RX_NBL_CONTEXT));
    Pools++;
    return &Pools;
}

VOID NTAPI NdisFreeNetBufferListPool(NDIS_HANDLE Pool) { Pools--; }

PMDL NTAPI NdisAllocateMdl(NDIS_HANDLE Handle, PVOID Address, UINT Length)
{
    PMDL Mdl = IoAllocateMdl(Address, Length, FALSE, FALSE, NULL);

    if (Mdl)
        MmBuildMdlForNonPagedPool(Mdl);
    return Mdl;
}

VOID NTAPI NdisFreeMdl(PMDL Mdl) { IoFreeMdl(Mdl); }

typedef struct { NET_BUFFER_LIST List; NET_BUFFER Buffer; union { NET_BUFFER_LIST_CONTEXT Context; UCHAR Space[256]; }; } LIST;

static VOID MakeList(LIST *Memory, PMDL Mdl, ULONG Offset, ULONG Length)
{
    memset(Memory, 0, sizeof(*Memory));
    NET_BUFFER_LIST_FIRST_NB(&Memory->List) = &Memory->Buffer;
    NET_BUFFER_CURRENT_MDL(&Memory->Buffer) = NET_BUFFER_FIRST_MDL(&Memory->Buffer) = Mdl;
    NET_BUFFER_CURRENT_MDL_OFFSET(&Memory->Buffer) = Offset;
    NET_BUFFER_DATA_LENGTH(&Memory->Buffer) = Length;
    Memory->List.Context = &Memory->Context;
}

PNET_BUFFER_LIST NTAPI NdisAllocateNetBufferAndNetBufferList(NDIS_HANDLE Pool, USHORT ContextSize, USHORT BackFill, PMDL Mdl, ULONG Offset, SIZE_T Length)
{
    LIST *Memory = malloc(sizeof(*Memory));

    HOST_CHECK(Pool == &Pools && Pools == 1);
    MakeList(Memory, Mdl, Offset, (ULONG)Length);
    return &Memory->List;
}

VOID NTAPI NdisFreeNetBufferList(PNET_BUFFER_LIST List)
{
    HOST_CHECK(Pools == 1);
    free(CONTAINING_RECORD(List, LIST, List));
}

VOID NTAPI NdisMPauseComplete(NDIS_HANDLE Adapter)
{
    HOST_CHECK(Adapter == &Card);
    PauseCompletions++;
}

static NDIS_STATUS Pause(VOID)
{
    NDIS_MINIPORT_PAUSE_PARAMETERS Parameters = {0};

    return Miniport.PauseHandler(Device, &Parameters);
}

VOID NTAPI NdisMIndicateReceiveNetBufferLists(NDIS_HANDLE Adapter, PNET_BUFFER_LIST List, NDIS_PORT_NUMBER Port, ULONG Count, ULONG Flags)
{
    PNET_BUFFER Buffer = NET_BUFFER_LIST_FIRST_NB(List);

    HOST_CHECK(Adapter == &Card && Count == 1 && HostIrql == DISPATCH_LEVEL);
    ReceivedLength = NET_BUFFER_DATA_LENGTH(Buffer);
    memcpy(Received, MmGetSystemAddressForMdlSafe(NET_BUFFER_CURRENT_MDL(Buffer), LowPagePriority), ReceivedLength);
    ReceivedFrames++;
    if (Ordered < sizeof(Order) - 1)
        Order[Ordered++] = (CHAR)Received[32];
    if (KeepReceived)
    {
        HOST_CHECK(!Kept);
        Kept = List;
    }
    else if (PauseInIndication)
    {
        /* Another processor pauses the adapter while this frame is on its way up */
        PauseInIndication = FALSE;
        HostIrql = PASSIVE_LEVEL;
        HOST_CHECK(Pause() == NDIS_STATUS_PENDING);
        HostIrql = DISPATCH_LEVEL;
        Count = PauseCompletions;
        IwlBeReturn(Device, List, 0);
        HOST_CHECK(PauseCompletions == Count);
    }
    else
    {
        IwlBeReturn(Device, List, 0);
    }
}

VOID NTAPI NdisMSendNetBufferListsComplete(NDIS_HANDLE Adapter, PNET_BUFFER_LIST List, ULONG Flags)
{
    HOST_CHECK(Adapter == &Card);
    CompletedLists++;
}

VOID NTAPI NdisMIndicateStatusEx(NDIS_HANDLE Adapter, PNDIS_STATUS_INDICATION Indication)
{
    HOST_CHECK(Adapter == &Card && IndicatedCount < RTL_NUMBER_OF(Indicated));
    Indicated[IndicatedCount++] = Indication->StatusCode;
}

NTSTATUS NTAPI PsCreateSystemThread(PHANDLE Handle, ULONG Access, POBJECT_ATTRIBUTES Attributes, HANDLE Process, PCLIENT_ID ClientId, PKSTART_ROUTINE Start, PVOID Context)
{
    ThreadStart = Start;
    ThreadContext = Context;
    *Handle = &ThreadStart;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ObReferenceObjectByHandle(HANDLE Handle, ACCESS_MASK Access, POBJECT_TYPE Type, KPROCESSOR_MODE Mode, PVOID *Object, POBJECT_HANDLE_INFORMATION Information)
{
    *Object = &ThreadStart;
    HostObjectReferences++;
    return STATUS_SUCCESS;
}

/* The driver's thread runs on this one until it has nothing left to do */
static VOID RunThread(VOID)
{
    HOST_CHECK(!InThread);
    InThread = TRUE;
    if (!setjmp(ThreadWait))
        ThreadStart(ThreadContext);
    InThread = FALSE;
}

NTSTATUS NTAPI PsTerminateSystemThread(NTSTATUS Status)
{
    longjmp(ThreadWait, 1);
}

NTSTATUS NTAPI KeWaitForSingleObject(PVOID Object, KWAIT_REASON Reason, KPROCESSOR_MODE Mode, BOOLEAN Alertable, PLARGE_INTEGER Timeout)
{
    PRKEVENT Event = Object;

    HOST_CHECK(HostIrql == PASSIVE_LEVEL);
    if (Object == &Device->Wlan.ScanEvent)
    {
        if (!Event->Header.SignalState)
            longjmp(ThreadWait, 1);
    }
    else
    {
        RunThread();
        if (Object == &ThreadStart)
            return STATUS_SUCCESS;
        HOST_CHECK(Event->Header.SignalState);
    }
    Event->Header.SignalState = 0;
    return STATUS_SUCCESS;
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
    if (Attributes->RegistrationAttributes.Header.Type == NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES)
        Device = Attributes->RegistrationAttributes.MiniportAdapterContext;
    else
        HOST_CHECK(!memcmp(Attributes->GeneralAttributes.CurrentMacAddress, Device->Wlan.MacAddress, 6));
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

VOID NTAPI NdisReadConfiguration(PNDIS_STATUS Status, PNDIS_CONFIGURATION_PARAMETER *Value, NDIS_HANDLE Configuration, PNDIS_STRING Keyword, NDIS_PARAMETER_TYPE Type)
{
    static NDIS_CONFIGURATION_PARAMETER Off = { NdisParameterInteger };

    HOST_CHECK(Type == NdisParameterInteger && Keyword->Length == 18 && Keyword->Buffer[0] == 'F');
    *Value = &Off;
    *Status = Card.SpeedsOff ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE;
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
                                              PNDIS_MINIPORT_DRIVER_CHARACTERISTICS Characteristics, PNDIS_HANDLE Handle)
{
    Miniport = *Characteristics;
    return NDIS_STATUS_SUCCESS;
}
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
    Card.Sku = 0x51120;
    Card.Answers = MAXULONG;
    Card.Channel = 6;
    Card.Skus = 0x0F;
    Work = NULL;
    LastSequence[0] = LastSequence[1] = MAXULONG;
    Ordered = 0;
    memset(&Fw, 0, sizeof(Fw));
    Logged = SentFrames = IndicatedCount = ReceivedFrames = CompletedLists = 0;
    Exemption = PauseCompletions = 0;
    PauseInIndication = FALSE;
    KeepReceived = FALSE;
    Booted = FALSE;
    WfpmControl = Chick = Boots = DmaActive = EarlyDoorbells = OwnAttempts = ArenaUsed = 0;
    AllocationsLeft = 1000;
    HostPoolFailAfter = -1;
}

static ULONG PoolBefore;

static BOOLEAN Start(VOID)
{
    struct { NDIS_RESOURCE_LIST List; CM_PARTIAL_RESOURCE_DESCRIPTOR More; } Resources = {0};
    NDIS_MINIPORT_INIT_PARAMETERS Parameters = {0};

    PoolBefore = HostPoolAllocations - HostPoolFrees;
    Resources.List.Count = 1;
    Resources.List.PartialDescriptors[0].Type = CmResourceTypeMemory;
    Resources.List.PartialDescriptors[0].u.Memory.Start.QuadPart = 0x6000000000;
    Resources.List.PartialDescriptors[0].u.Memory.Length = sizeof(Registers);
    Parameters.AllocatedResources = &Resources.List;
    ReportText[0] = 0;
    return IwlBeInitializeEx(&Card, NULL, &Parameters) == NDIS_STATUS_SUCCESS;
}

/* Nothing may stay behind and the card must be quiet */
static VOID CheckGone(VOID)
{
    HOST_CHECK(!SharedBlocks && !Mappings && !DmaHandles && !Pools && !InterruptRegistered && !HostObjectReferences && !WorkItems && !Work);
    HOST_CHECK_MSG(HostPoolAllocations - HostPoolFrees == PoolBefore, "%u pool blocks stay", HostPoolAllocations - HostPoolFrees - PoolBefore);
    HOST_CHECK(!DmaActive && !Booted && !Csr[0x0C / 4] && !EarlyDoorbells && HostIrql == PASSIVE_LEVEL);
}

static VOID Halt(VOID)
{
    IwlBeHaltEx(Device, NdisHaltDeviceDisabled);
    CheckGone();
}

static VOID Run(VOID)
{
    HOST_CHECK(!Start());
    CheckGone();
}

static const UCHAR *Last(ULONG Id)
{
    ULONG i;

    for (i = Logged; i-- > 0;)
        if (Log[i].Id == Id)
            return Log[i].Data;
    HostFail("command %#x was not sent", Id);
}

static ULONG CountIndicated(ULONG Code)
{
    ULONG i, Count = 0;

    for (i = 0; i < IndicatedCount; i++)
        Count += Indicated[i] == Code;
    return Count;
}

static NDIS_STATUS Oid(NDIS_REQUEST_TYPE Type, NDIS_OID Id, PVOID Buffer, ULONG Length)
{
    NDIS_OID_REQUEST Request = {0};
    NDIS_STATUS Status;

    Request.RequestType = Type;
    Request.DATA.SET_INFORMATION.Oid = Id;
    Request.DATA.SET_INFORMATION.InformationBuffer = Buffer;
    Request.DATA.SET_INFORMATION.InformationBufferLength = Length;
    Status = IwlBeOidRequest(Device, &Request);
    if (ThreadStart && Device->Wlan.ScanEvent.Header.SignalState)
        RunThread();
    return Status;
}

static BOOLEAN Connect(VOID)
{
    memcpy(Device->Wlan.DesiredSsid, "home", 4);
    Device->Wlan.DesiredSsidLength = 4;
    Device->Wlan.AuthAlgorithm = Card.Open ? DOT11_AUTH_ALGO_80211_OPEN : DOT11_AUTH_ALGO_RSNA_PSK;
    HOST_CHECK(Oid(NdisRequestSetInformation, OID_DOT11_CONNECT_REQUEST, NULL, 0) == NDIS_STATUS_SUCCESS);
    return Device->Wlan.MlmeState == IWL_MLME_CONNECTED;
}

static ULONGLONG KeyRsc;    /* up to which packet number the next group key was used before */

static NDIS_STATUS SetKey(BOOLEAN Group, UCHAR KeyId)
{
    memset(&Device->Wlan.KeyRequest, 0x5A, sizeof(Device->Wlan.KeyRequest));
    Device->Wlan.KeyRequest.Rsc = KeyRsc;
    Device->Wlan.KeyRequest.Send = TRUE;
    Device->Wlan.KeyRequest.Group = Group;
    Device->Wlan.KeyRequest.KeyId = KeyId;
    Device->Wlan.KeyPending = 1;
    KeSetEvent(&Device->Wlan.ScanEvent, 0, FALSE);
    RunThread();
    HOST_CHECK(Device->Wlan.KeyDone.Header.SignalState);
    Device->Wlan.KeyDone.Header.SignalState = 0;
    return Device->Wlan.KeyStatus;
}

/* A data frame from the system, in two pieces of memory */
static NDIS_STATUS Send(BOOLEAN Eapol, ULONG Length)
{
    static UCHAR Frame[2048];
    PMDL First = IoAllocateMdl(Frame, 24 + 16, FALSE, FALSE, NULL), Second = IoAllocateMdl(Frame + 40, Length - 40, FALSE, FALSE, NULL);
    static LIST Memory;
    static DOT11_EXTSTA_SEND_CONTEXT Context;
    ULONG i, Before = CompletedLists;

    for (i = 0; i < Length; i++)
        Frame[i] = (UCHAR)(i * 7);
    memset(Frame, 0, 24);
    Frame[0] = 0x08;
    Frame[1] = 0x01;
    memcpy(Frame + 4, Bssid, 6);
    memcpy(Frame + 10, Own, 6);
    memcpy(Frame + 24, IwlEapolSnap, 8);
    if (!Eapol)
        Frame[30] = 0x08, Frame[31] = 0x00;
    MmBuildMdlForNonPagedPool(First);
    MmBuildMdlForNonPagedPool(Second);
    First->Next = Second;
    MakeList(&Memory, First, 0, Length);
    Context.usExemptionActionType = (USHORT)Exemption;
    NET_BUFFER_LIST_INFO(&Memory.List, MediaSpecificInformation) = &Context;
    IwlBeSendLists(Device, &Memory.List, 0, 0);
    HOST_CHECK(CompletedLists == Before + 1);
    if (NET_BUFFER_LIST_STATUS(&Memory.List) == NDIS_STATUS_SUCCESS)
        HOST_CHECK(SentLength - SentHeader == Length - 24 && !memcmp(Sent + SentHeader, Frame + 24, Length - 24) && !memcmp(Sent + 4, Frame + 4, 18) && SentQueue == QUEUE_B);
    IoFreeMdl(First);
    IoFreeMdl(Second);
    return NET_BUFFER_LIST_STATUS(&Memory.List);
}

/* The CCMP header of a frame with this packet number */
static VOID PutCcmp(PUCHAR Header, ULONG Pn, UCHAR KeyId)
{
    memset(Header, 0, 8);
    Header[0] = (UCHAR)Pn;
    Header[1] = (UCHAR)(Pn >> 8);
    Header[3] = (UCHAR)(0x20 | KeyId << 6);
    IwlPut32(Header + 4, Pn >> 16);
}

/*
 * A data frame of the access point: Kind 0 in the clear, 1 encrypted, 2 encrypted with QoS, so with padding behind
 * its header, 3 encrypted for everyone with the group key 1
 */
static VOID ReceivePn(ULONG Kind, USHORT Sequence, ULONG Pn, BOOLEAN Retry, ULONG Status, BOOLEAN Eapol)
{
    UCHAR Frame[200] = {0}, *End = Frame + 24;
    ULONG i;

    Frame[0] = Kind == 2 ? 0x88 : 0x08;
    Frame[1] = (UCHAR)(0x02 | (Kind ? 0x40 : 0) | (Retry ? 0x08 : 0));
    memcpy(Frame + 4, Kind == 3 ? (const UCHAR *)"\xFF\xFF\xFF\xFF\xFF\xFF" : Own, 6);
    memcpy(Frame + 10, Bssid, 6);
    memcpy(Frame + 16, "\x02\x99\x99\x99\x99\x99", 6);
    IwlPut16(Frame + 22, Sequence << 4);
    if (Kind == 2)
        End += 2;
    if (Kind)
    {
        PutCcmp(End, Pn, Kind == 3);
        End += 8;
    }
    if (Kind == 2)
        End = mempcpy(End, "\xDD\xDD", 2);
    End = mempcpy(End, IwlEapolSnap, 8);
    if (!Eapol)
        End[-2] = 0x08, End[-1] = 0;
    for (i = 0; i < 50; i++)
        *End++ = (UCHAR)(i + 1);
    End = mempcpy(End, "\xCC\xCC\xCC\xCC", 4);
    ReceiveFrame(Frame, (ULONG)(End - Frame), (UCHAR)Card.Channel, Status, 2 << 4, Kind == 2 ? 0x20 : 0);
    Interrupt();
}

/* ... as the access point numbers them when no one else interferes */
static VOID ReceiveData(ULONG Kind, USHORT Sequence, BOOLEAN Retry, ULONG Status, BOOLEAN Eapol)
{
    ReceivePn(Kind, Sequence, Sequence + 1, Retry, Status, Eapol);
}

static VOID CheckReceived(ULONG Frames)
{
    ULONG i;

    HOST_CHECK_MSG(ReceivedFrames == Frames, "%u frames instead of %u", ReceivedFrames, Frames);
    HOST_CHECK_MSG(ReceivedLength == 24 + 8 + 50, "%u bytes", ReceivedLength);
    HOST_CHECK(Received[0] == 0x08 && !(Received[1] & 0x40));
    for (i = 0; i < 50; i++)
        HOST_CHECK(Received[32 + i] == i + 1);
}

static VOID Expect(const char *Text)
{
    HOST_CHECK_MSG(strstr(ReportText, Text) != NULL, "\"%s\" is missing in \"%s\"", Text, ReportText);
}

#define ENCRYPTED   (3 | 0x200 | 0x40)      /* received well, CCMP, with the right check value */

static VOID TestConnection(ULONG Channel, BOOLEAN Unordered, BOOLEAN Hidden)
{
    static const UCHAR Snap[] = { 0xAA, 0xAA, 0x03, 0, 0, 0, 0x08, 0 };
    IWL_SCAN_PARAMS Params = { .NumSsids = 1, .SsidLength = { 4 }, .Ssid = { "home" } };
    const UCHAR *Request;
    CHAR Text[64];
    ULONG i;

    NewCard();
    Card.Channel = Channel;
    Card.Unordered = Unordered;
    Card.Hidden = Hidden;
    HOST_CHECK(Start());
    HOST_CHECK(Oid(NdisRequestQueryInformation, OID_GEN_VENDOR_DESCRIPTION, Text, sizeof(Text)) == NDIS_STATUS_SUCCESS && strstr(Text, "BE201"));
    HOST_CHECK(Send(FALSE, 100) != NDIS_STATUS_SUCCESS && !SentFrames);

    IwlQueueScan(&Device->Wlan, &Params);
    RunThread();
    HOST_CHECK(CountIndicated(NDIS_STATUS_DOT11_SCAN_CONFIRM) == 1);
    HOST_CHECK(Device->Wlan.BssCount == (Hidden ? 1 : 2));
    Request = Last(0x10D);
    HOST_CHECK_MSG(Request[45] == 50, "%u channels", Request[45]);
    HOST_CHECK(Request[48 + 4] == 1 && Request[48 + 3] >> 6 == 1 && Request[48 + 8 * 13 + 4] == 36 && !(Request[48 + 8 * 13 + 3] >> 6));
    for (i = 0; i < 50; i++)
        HOST_CHECK(Request[48 + 8 * i + 4] != 13);
    HOST_CHECK(Request[11] == 0xFF);
    HOST_CHECK(Request[604 + 536] == 0 && Request[604 + 536 + 1] == 4 && !memcmp(Request + 604 + 536 + 2, "home", 4));

    if (Hidden)
    {
        HOST_CHECK(!Connect());
        HOST_CHECK(!Fw.Station && !Fw.LinkActive);
        Halt();
        return;
    }
    HOST_CHECK(Connect());
    HOST_CHECK(Fw.Station && Fw.MacAid == 5 && Fw.LinkActive && !Fw.Session && Fw.Queue[0].Id && Fw.Queue[1].Id);
    HOST_CHECK(Device->SessionId && Device->Wlan.TeStartUid == (ULONG)Device->SessionId);
    HOST_CHECK(CountIndicated(NDIS_STATUS_DOT11_ASSOCIATION_COMPLETION) == 1 && CountIndicated(NDIS_STATUS_DOT11_CONNECTION_COMPLETION) == 1);
    HOST_CHECK(IwlGet16(Last(0x50F) + 14) == (Channel > 14 ? 0xFF0 : 0xFFF));
    HOST_CHECK(IwlGet32(Last(0x309) + 136) == 100 && IwlGet32(Last(0x309) + 140) == 300);
    HOST_CHECK(IwlGet32(Last(0x309) + 52) == (Channel > 14 ? 0 : 1));
    HOST_CHECK(IwlGet32(Last(0x30A) + 36) == 1);

    /* The key exchange goes in the clear, other data has to wait for the keys */
    HOST_CHECK(Send(TRUE, 150) == NDIS_STATUS_SUCCESS && (SentFlags & 2));
    ReceiveData(0, 1, FALSE, 3, TRUE);
    CheckReceived(1);
    ReceiveData(0, 2, FALSE, 3, FALSE);
    CheckReceived(1);
    HOST_CHECK(Send(FALSE, 150) != NDIS_STATUS_SUCCESS);
    HOST_CHECK(SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS && SetKey(TRUE, 1) == NDIS_STATUS_SUCCESS && Fw.Keys == 0x12);
    HOST_CHECK(IwlGet32(Last(0x30A) + 36) == 0);
    for (i = 0; i < 16; i++)
        HOST_CHECK(Last(0x518)[16 + i] == 0x5A);
    for (i = 0; i < 8 + 80; i++)
        HOST_CHECK(!Device->CommandBuffer[i]);

    HOST_CHECK(Send(FALSE, 1500) == NDIS_STATUS_SUCCESS && !(SentFlags & 2));
    /* With a pairwise key only what nwifi sends exempt stays in the clear: a rekey is answered encrypted */
    HOST_CHECK(Send(TRUE, 150) == NDIS_STATUS_SUCCESS && !(SentFlags & 2));
    Exemption = DOT11_EXEMPT_ALWAYS;
    HOST_CHECK(Send(TRUE, 150) == NDIS_STATUS_SUCCESS && (SentFlags & 2));
    HOST_CHECK(Send(FALSE, 150) == NDIS_STATUS_SUCCESS && !(SentFlags & 2));
    Exemption = DOT11_EXEMPT_ON_KEY_MAPPING_KEY_UNAVAILABLE;
    HOST_CHECK(Send(TRUE, 150) == NDIS_STATUS_SUCCESS && !(SentFlags & 2));
    Exemption = DOT11_EXEMPT_NO_EXEMPTION;
    ReceiveData(1, 2, FALSE, ENCRYPTED, FALSE);
    CheckReceived(2);
    ReceiveData(2, 3, FALSE, ENCRYPTED, FALSE);
    CheckReceived(3);
    HOST_CHECK(!memcmp(Received + 24, Snap, sizeof(Snap)));
    /* Not for the system: a wrong check value, an old frame played again, one in the clear, one with an error */
    ReceiveData(1, 4, FALSE, ENCRYPTED & ~0x40, FALSE);
    ReceiveData(1, 5, FALSE, ENCRYPTED | 0x80, FALSE);
    ReceiveData(0, 6, FALSE, 3, FALSE);
    ReceiveData(1, 7, FALSE, ENCRYPTED & ~1, FALSE);
    CheckReceived(3);
    /* A frame of which our acknowledgement was lost comes again */
    ReceiveData(1, 8, FALSE, ENCRYPTED, FALSE);
    ReceiveData(1, 8, TRUE, ENCRYPTED, FALSE);
    CheckReceived(4);

    /* Around the ring several times, then with an air so full that nothing gets out */
    for (i = 0; i < 700; i++)
    {
        HOST_CHECK(Send(FALSE, 60 + i) == NDIS_STATUS_SUCCESS);
        Interrupt();
    }
    Card.NoAck = TRUE;
    for (i = 0; Send(FALSE, 100) == NDIS_STATUS_SUCCESS; i++)
        HOST_CHECK(i < 128);
    HOST_CHECK(i == 128);
    Acknowledge(1, (Fw.Queue[1].Read - 10) & 0xFFFF);
    Interrupt();
    for (i = 0; Send(FALSE, 100) == NDIS_STATUS_SUCCESS; i++)
        HOST_CHECK(i < 118);
    HOST_CHECK(i == 118);

    /* New keys replace the old ones, and a scan does not end the connection */
    Acknowledge(1, Fw.Queue[1].Read);
    Interrupt();
    /* Message 4 of a rekey is still queued when the new pairwise key is set: it has to leave with the old one */
    HOST_CHECK(Send(TRUE, 150) == NDIS_STATUS_SUCCESS && !(SentFlags & 2));
    Card.Rekeying = Card.AirClearsOnSleep = TRUE;
    HOST_CHECK(SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS);
    Card.Rekeying = Card.AirClearsOnSleep = FALSE;
    /* A card that sends nothing any more does not keep the new key out */
    HOST_CHECK(Send(TRUE, 150) == NDIS_STATUS_SUCCESS && SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS);
    Card.NoAck = FALSE;
    Acknowledge(1, Fw.Queue[1].Read);
    Interrupt();
    HOST_CHECK(SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS && SetKey(TRUE, 2) == NDIS_STATUS_SUCCESS && Fw.Keys == 0x16);
    IwlQueueScan(&Device->Wlan, &Params);
    RunThread();
    HOST_CHECK(Device->Wlan.MlmeState == IWL_MLME_CONNECTED && IwlGet32(Last(0x10D) + 20) == 120 && !Last(0x10D)[11]);

    HOST_CHECK(Oid(NdisRequestSetInformation, OID_DOT11_DISCONNECT_REQUEST, NULL, 0) == NDIS_STATUS_SUCCESS);
    HOST_CHECK(Sent[0] == 0xC0 && SentQueue == QUEUE_A);
    HOST_CHECK(Device->Wlan.MlmeState == IWL_MLME_IDLE && !Fw.Station && !Fw.LinkActive && !Fw.Keys && !Fw.MacAid && !Fw.Queue[0].Id && !Fw.Queue[1].Id);
    HOST_CHECK(Send(FALSE, 100) != NDIS_STATUS_SUCCESS);

    /* The access point goes away */
    HOST_CHECK(Connect());
    {
        UCHAR Missed[20] = {0};

        Missed[8] = 19;
        Missed[4] = 6;
        Receive(0xF6, 3, 0x8000, Missed, sizeof(Missed));
        Interrupt();
        HOST_CHECK(!Device->Wlan.ScanEvent.Header.SignalState);
        Missed[4] = 7;
        Receive(0xF6, 3, 0x8000, Missed, sizeof(Missed));
        Interrupt();
        RunThread();
        HOST_CHECK(Device->Wlan.MlmeState == IWL_MLME_IDLE && !Fw.Station && CountIndicated(NDIS_STATUS_DOT11_DISASSOCIATION) == 1);
    }

    /* A new country is asked for with the next scan, but not one that an access point named while connected */
    {
        static const UCHAR Country[4] = { 0x45, 0x53, 5 };

        HOST_CHECK(Connect());
        i = Logged;
        Receive(0xC9, 1, 0x8000, Country, sizeof(Country));
        Interrupt();
        IwlQueueScan(&Device->Wlan, &Params);
        RunThread();
        HOST_CHECK(Logged == i + 1 && Device->Wlan.Mcc == 0x4E4F);
        HOST_CHECK(Oid(NdisRequestSetInformation, OID_DOT11_DISCONNECT_REQUEST, NULL, 0) == NDIS_STATUS_SUCCESS);
        Receive(0xC9, 1, 0x8000, Country, sizeof(Country));
        Interrupt();
        IwlQueueScan(&Device->Wlan, &Params);
        RunThread();
        HOST_CHECK(Device->Wlan.Mcc == 0x5345);
    }
    Halt();
}

/* An access point with WMM, and with 802.11n and 802.11ac when Ht and Vht are not 0 */
static VOID OfferSpeeds(ULONG Ht, ULONG Mode, ULONG Protection, ULONG Vht, UCHAR VhtMode, UCHAR Center)
{
    static const UCHAR Wmm[] = { 0xDD, 24, 0x00, 0x50, 0xF2, 0x02, 0x01, 0x01, 0x80, 0x00,
                                 0x03, 0xA4, 0, 0, 0x27, 0xA5, 0, 0, 0x42, 0x43, 0x5E, 0, 0x62, 0x32, 0x2F, 0 };
    PUCHAR End = mempcpy(Card.Offer, Wmm, sizeof(Wmm));

    if (Ht)
    {
        UCHAR HtInfo[28] = { 45, 26, (UCHAR)Ht, (UCHAR)(Ht >> 8), 0x17, 0xFF, 0xFF };
        UCHAR HtMode[24] = { 61, 22, (UCHAR)Card.Channel, (UCHAR)Mode, (UCHAR)Protection };

        End = mempcpy(mempcpy(End, HtInfo, 28), HtMode, 24);
    }
    if (Vht)
    {
        UCHAR VhtInfo[14] = { 191, 12, (UCHAR)Vht, (UCHAR)(Vht >> 8), (UCHAR)(Vht >> 16), (UCHAR)(Vht >> 24), 0xFA, 0xFF, 0, 0, 0xFA, 0xFF };
        UCHAR VhtUse[7] = { 192, 5, VhtMode, Center };

        End = mempcpy(mempcpy(End, VhtInfo, 14), VhtUse, 7);
    }
    Card.OfferLength = Card.GrantLength = (ULONG)(End - Card.Offer);
    memcpy(Card.Grant, Card.Offer, Card.OfferLength);
}

#define HT_ALL      0x19EF
#define VHT_ALL     0x038001B2      /* the longest frames and bundles, every coding, short guard intervals */
#define WIDE        0x700           /* channels may have up to 80 MHz */

static VOID OfferAll(VOID)
{
    Card.Channel = 36;
    Card.Widths = WIDE;
    OfferSpeeds(HT_ALL, 5, 0, VHT_ALL, 1, 42);
}

static const UCHAR *JoinElement(UCHAR Id, ULONG Size)
{
    ULONG i;

    for (i = 28; i + 2 <= JoinedLength; i += 2 + Joined[i + 1])
        if (Joined[i] == Id && Joined[i + 1] == Size)
            return Joined + i + 2;
    HOST_CHECK(i == JoinedLength);
    return NULL;
}

/* What is agreed with different access points: IEEE 802.11 has the rates, struct iwl_tlc_config_cmd and the others the places */
static VOID TestSpeeds(VOID)
{
    static const struct
    {
        ULONG Channel, Widths, Skus, Ht, Mode, Protection, Vht;
        UCHAR VhtMode, Center;
        ULONG Width, Control, RateMode, One, Two, Speed;
    } Cases[] =
    {
        { 36, WIDE, 0x0F, HT_ALL, 5, 0, VHT_ALL, 1, 42, 2, 1, 2, 0x3FF, 0x3FF, 8666666 },
        { 40, WIDE, 0x0F, HT_ALL, 7, 0, VHT_ALL, 1, 42, 2, 0, 2, 0x3FF, 0x3FF, 8666666 },
        { 44, WIDE, 0x0F, HT_ALL, 5, 1, VHT_ALL, 3, 42, 2, 4, 2, 0x3FF, 0x3FF, 8666666 },
        { 48, WIDE, 0x0F, HT_ALL, 7, 2, VHT_ALL, 2, 50, 2, 5, 2, 0x3FF, 0x3FF, 8666666 },
        { 157, WIDE, 0x0F, HT_ALL, 5, 0, VHT_ALL, 1, 155, 2, 4, 2, 0x3FF, 0x3FF, 8666666 },
        { 36, WIDE, 0x2F, HT_ALL, 5, 0, VHT_ALL, 1, 42, 2, 1, 2, 0x3FF, 0, 4333333 },      /* one stream */
        { 36, WIDE, 0x07, HT_ALL, 5, 0, VHT_ALL, 1, 42, 1, 0, 1, 0xFF, 0xFF, 3000000 },    /* a card without 802.11ac */
        { 36, WIDE, 0x03, HT_ALL, 5, 0, VHT_ALL, 1, 42, 0, 0, 0, 0, 0, 540000 },           /* or without either */
        { 36, 0x300, 0x0F, HT_ALL, 5, 0, VHT_ALL, 1, 42, 1, 0, 2, 0x3FF, 0x3FF, 4000000 }, /* 80 MHz is not allowed */
        { 36, 0x100, 0x0F, HT_ALL, 5, 0, VHT_ALL, 1, 42, 0, 0, 2, 0x1FF, 0x1FF, 1733333 }, /* nor 40 */
        { 36, WIDE, 0x0F, HT_ALL, 5, 0, VHT_ALL, 1, 58, 1, 0, 2, 0x3FF, 0x3FF, 4000000 },  /* the 80 MHz are elsewhere */
        { 36, WIDE, 0x0F, HT_ALL, 7, 0, VHT_ALL, 1, 42, 0, 0, 2, 0x1FF, 0x1FF, 1733333 },  /* on the side where no channel is */
        { 36, WIDE, 0x0F, HT_ALL, 1, 0, VHT_ALL, 1, 42, 0, 0, 2, 0x1FF, 0x1FF, 1733333 },  /* only 20 MHz for now */
        { 6, WIDE, 0x0F, HT_ALL, 5, 3, VHT_ALL, 1, 42, 1, 0, 1, 0xFF, 0xFF, 3000000 },     /* no 802.11ac at 2.4 GHz */
        { 11, WIDE, 0x0F, HT_ALL, 7, 0, 0, 0, 0, 1, 4, 1, 0xFF, 0xFF, 3000000 },
        { 11, WIDE, 0x0F, HT_ALL, 5, 0, 0, 0, 0, 0, 0, 1, 0xFF, 0xFF, 1444444 },
        { 6, WIDE, 0x0F, 0x000C, 0, 2, 0, 0, 0, 0, 0, 1, 0xFF, 0xFF, 1300000 },            /* no short guard interval */
        { 6, WIDE, 0x0F, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 540000 },                        /* WMM only */
    };
    static const UCHAR BestEffort[8] = { 15, 0, 0xFF, 3, 3, 2 }, Background[8] = { 31, 0, 0xFF, 3, 7, 1 };
    static const UCHAR Video[8] = { 7, 0, 15, 0, 2, 4, 0xC0, 0x0B }, Voice[8] = { 3, 0, 7, 0, 2, 8, 0xE0, 0x05 };
    const UCHAR *Command, *Element;
    ULONG i, Protect;

    for (i = 0; i < RTL_NUMBER_OF(Cases); i++)
    {
        NewCard();
        Card.Channel = Cases[i].Channel;
        Card.Widths = Cases[i].Widths;
        Card.Skus = Cases[i].Skus;
        OfferSpeeds(Cases[i].Ht, Cases[i].Mode, Cases[i].Protection, Cases[i].Vht, Cases[i].VhtMode, Cases[i].Center);
        HOST_CHECK(Start() && Connect());
        HOST_CHECK_MSG(Fw.Width == Cases[i].Width && Fw.Control == Cases[i].Control, "case %u: width %u, position %u", i, Fw.Width, Fw.Control);
        HOST_CHECK_MSG(Device->Wlan.LinkSpeed == Cases[i].Speed, "case %u: speed %u", i, (ULONG)Device->Wlan.LinkSpeed);

        /* The full width only once the station is let in */
        HOST_CHECK(!Last(0x50F)[8]);
        HOST_CHECK(SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS);
        Command = Last(0x50F);
        HOST_CHECK(Command[8] == Cases[i].Width && Command[9] == Cases[i].RateMode);
        HOST_CHECK_MSG(IwlGet32(Command + 16) == Cases[i].One && IwlGet32(Command + 28) == Cases[i].Two, "case %u: %x %x", i, IwlGet32(Command + 16), IwlGet32(Command + 28));
        HOST_CHECK(IwlGet16(Command + 14) == (Card.Channel > 14 ? 0xFF0 : 0xFFF));
        if (Cases[i].Ht == HT_ALL && Cases[i].RateMode)
            HOST_CHECK(Command[11] == (Cases[i].RateMode == 2 ? 7 : 3) && IwlGet16(Command + 12) == (Cases[i].Two ? 3 : 2) &&
                       IwlGet16(Command + 40) == (Cases[i].RateMode == 2 ? 11454 : 7935));

        Command = Last(0x30A);
        HOST_CHECK(IwlGet32(Command + 40) == !!Cases[i].Two && IwlGet32(Command + 64) == 128);
        HOST_CHECK(IwlGet32(Command + 56) == (Cases[i].RateMode ? 5 : 0) && IwlGet32(Command + 60) == (Cases[i].RateMode == 2 ? 7 : Cases[i].RateMode ? 3 : 0));
        Command = Last(0x309);
        Protect = Cases[i].RateMode && ((Cases[i].Protection & 1) || (Cases[i].Protection == 2 && Cases[i].Width)) ? 6 : 0;
        HOST_CHECK_MSG(IwlGet32(Command + 52) == (Protect | (Card.Channel <= 14)), "case %u: protection %x", i, IwlGet32(Command + 52));
        HOST_CHECK(IwlGet32(Command + 56) == (Cases[i].RateMode ? 3 : 1));
        HOST_CHECK(!memcmp(Command + 60, Background, 8) && !memcmp(Command + 68, BestEffort, 8) && !memcmp(Command + 76, Video, 8) && !memcmp(Command + 84, Voice, 8));

        /* The request has just what is used afterwards */
        HOST_CHECK((Element = JoinElement(0xDD, 7)) != NULL && !memcmp(Element, "\x00\x50\xF2\x02\x00\x01\x00", 7));
        Element = JoinElement(45, 26);
        HOST_CHECK(!Element == !Cases[i].RateMode);
        if (Element)
            HOST_CHECK(!(IwlGet16(Element) & 0x42) == !Cases[i].Width && !(IwlGet16(Element) & 0x800) && Element[3] == 0xFF && Element[4] == (Cases[i].Skus & 0x20 ? 0 : 0xFF));
        Element = JoinElement(191, 12);
        HOST_CHECK(!Element == (Cases[i].RateMode != 2));
        if (Element)
            HOST_CHECK(!(Element[0] & 0x0F) && IwlGet16(Element + 4) == (Cases[i].Skus & 0x20 ? 0xFFFE : 0xFFFA));

        HOST_CHECK(Send(FALSE, 1500) == NDIS_STATUS_SUCCESS && SentHeader == 26);
        Halt();
    }

    /* The access point does not grant them, it has no WMM, they are turned off, or the beacon was meant for the next channel */
    for (i = 0; i < 5; i++)
    {
        NewCard();
        OfferAll();
        if (i == 0)
            Card.GrantLength = 0;
        else if (i == 1)
            Card.GrantLength = 26;
        else if (i == 2)
            Card.Offer[0] = Card.Grant[0] = 0xDC;
        else if (i == 3)
            Card.SpeedsOff = TRUE;
        else
            Card.Offer[26 + 28 + 2] = 40;
        HOST_CHECK(Start() && Connect() && SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS);
        HOST_CHECK(!Last(0x50F)[8] && !Last(0x50F)[9] && !IwlGet32(Last(0x50F) + 16) && Device->Wlan.LinkSpeed == 540000);
        HOST_CHECK(IwlGet32(Last(0x309) + 56) == (i == 1 || i == 4) && !IwlGet32(Last(0x30A) + 60));
        HOST_CHECK(!JoinElement(45, 26) == (i >= 2) && !JoinElement(0xDD, 7) == (i == 2 || i == 3));
        HOST_CHECK(Send(FALSE, 1500) == NDIS_STATUS_SUCCESS && SentHeader == (i == 1 || i == 4 ? 26 : 24));
        Halt();
        Expect(i == 3 ? "fast rates off" : "fast rates on");
    }

    /* A network without a password: nothing waits for keys */
    NewCard();
    OfferAll();
    Card.Open = TRUE;
    HOST_CHECK(Start() && Connect());
    HOST_CHECK(!IwlGet32(Last(0x30A) + 36) && Last(0x50F)[8] == 2);
    HOST_CHECK(Send(FALSE, 1500) == NDIS_STATUS_SUCCESS && (SentFlags & 2) && !(Sent[1] & 0x40));
    ReceiveData(0, 1, FALSE, 3, FALSE);
    CheckReceived(1);
    Halt();
}

static ULONG BundlePn;      /* of the next bundled frame, 0: after its sequence number */

/* A frame of the session for Tid. Part is its place in an A-MSDU, with 0x80 on the last. Again: sent again. */
static VOID Bundled(ULONG Tid, ULONG Sequence, ULONG Next, ULONG Status, ULONG Old, UCHAR Part, CHAR Mark, BOOLEAN Again)
{
    UCHAR Frame[24 + 2 + 8 + 2 + 8 + 20 + 4] = { 0x88, Again ? 0x4A : 0x42 };

    memcpy(Frame + 4, Own, 6);
    memcpy(Frame + 10, Bssid, 6);
    memcpy(Frame + 16, "\x02\x99\x99\x99\x99\x99", 6);
    IwlPut16(Frame + 22, Sequence << 4);
    Frame[24] = (UCHAR)(Tid | (Part ? 0x80 : 0));
    PutCcmp(Frame + 26, BundlePn ? BundlePn : ((Sequence + 16) & 0xFFF) + 1, 0);
    memcpy(Frame + 36, IwlEapolSnap, 8);
    Frame[42] = 0x08, Frame[43] = 0;
    Frame[44] = Mark;
    FrameOrder = Next | Sequence << 12 | (3 + Tid) << 24 | Old << 31;
    FramePart = Part;
    ReceiveFrame(Frame, sizeof(Frame), (UCHAR)Card.Channel, ENCRYPTED ^ Status, 2 << 4, 0x20 | (Part ? 0x40 : 0));
    Interrupt();
}

static VOID CheckOrder(const char *Marks)
{
    Order[Ordered] = 0;
    HOST_CHECK_MSG(!strcmp(Order, Marks), "the system got \"%s\" instead of \"%s\"", Order, Marks);
    Ordered = 0;
}

static VOID ReceiveRequest(BOOLEAN Protected, UCHAR Action, ULONG Parameters, ULONG Start)
{
    UCHAR Frame[33] = { 0xD0, Protected ? 0x40 : 0 };

    memcpy(Frame + 4, Own, 6);
    memcpy(Frame + 10, Bssid, 6);
    memcpy(Frame + 16, Bssid, 6);
    Frame[24] = 3;
    Frame[25] = Action;
    if (Action == 0)
    {
        Frame[26] = 0x77;
        IwlPut16(Frame + 27, Parameters);
        IwlPut16(Frame + 31, Start << 4);
    }
    else
    {
        IwlPut16(Frame + 26, Parameters);
    }
    ReceiveFrame(Frame, Action ? 30 : 33, (UCHAR)Card.Channel, 3, 0, 0);
    Interrupt();
}

static VOID AskSession(BOOLEAN Protected, UCHAR Action, ULONG Parameters, ULONG Start)
{
    ReceiveRequest(Protected, Action, Parameters, Start);
    NdisMSleep(1);
    HOST_CHECK(!Work);
}

static VOID CheckAnswer(ULONG Frames, ULONG Code, ULONG Parameters)
{
    HOST_CHECK(SentFrames == Frames && Sent[0] == 0xD0 && SentLength == 33 && SentQueue == QUEUE_A && !memcmp(Sent + 4, Bssid, 6) && !memcmp(Sent + 10, Own, 6));
    HOST_CHECK_MSG(Sent[24] == 3 && Sent[25] == 1 && Sent[26] == 0x77 && IwlGet16(Sent + 27) == Code && IwlGet16(Sent + 29) == Parameters,
                   "answer %u, parameters %x", IwlGet16(Sent + 27), IwlGet16(Sent + 29));
}

static VOID Release(BOOLEAN Bar, ULONG Id, ULONG Next)
{
    UCHAR Data[8] = {0};

    if (Bar)
        IwlPut32(Data + 4, Next | Id << 24);
    else
        IwlPut32(Data, Id | Next << 16);
    Receive(Bar ? 0xC2 : 0xC3, 0, 0x8000, Data, Bar ? 8 : 4);
    Interrupt();
}

#define PARAMETERS(Tid, Size)   (2 | (Tid) << 2 | (Size) << 6)

/* Bundled frames arrive as iwl_mld_reorder has them: in order, once each, and a lost one holds the rest up only until the firmware says so */
static VOID TestBundles(VOID)
{
    ULONG Frames, i;

    NewCard();
    OfferAll();
    HOST_CHECK(Start() && Connect() && SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS);

    Frames = SentFrames;
    AskSession(TRUE, 0, PARAMETERS(0, 64), 100);
    AskSession(FALSE, 0, PARAMETERS(9, 64), 100);
    HOST_CHECK(SentFrames == Frames && !Fw.Sessions);
    AskSession(FALSE, 0, PARAMETERS(0, 64) & ~2, 100);
    CheckAnswer(++Frames, 38, PARAMETERS(0, 64) & ~2);
    Card.NoSession = TRUE;
    AskSession(FALSE, 0, PARAMETERS(0, 64), 100);
    CheckAnswer(++Frames, 37, PARAMETERS(0, 64));
    HOST_CHECK(!Fw.Sessions);
    Card.NoSession = FALSE;
    HOST_CHECK(Send(FALSE, 100) == NDIS_STATUS_SUCCESS);
    Frames++;
    AskSession(FALSE, 0, PARAMETERS(0, 256), 100);
    CheckAnswer(++Frames, 0, PARAMETERS(0, 64));
    HOST_CHECK(Fw.Sessions == 1 && IwlGet16(Last(0x516) + 12) == 100);
    AskSession(FALSE, 0, PARAMETERS(5, 0), 4094);
    CheckAnswer(++Frames, 0, PARAMETERS(5, 64));
    HOST_CHECK(Fw.Sessions == 0x21);

    HOST_CHECK(Send(FALSE, 100) == NDIS_STATUS_SUCCESS);

    /* In order, a gap that closes, a repeated and an old frame */
    Bundled(0, 100, 101, 0, 0, 0, 'a', FALSE);
    CheckOrder("a");
    Bundled(0, 102, 101, 0, 0, 0, 'c', FALSE);
    Bundled(0, 104, 101, 0, 0, 0, 'e', FALSE);
    Bundled(0, 102, 101, 0x00400000, 0, 0, 'x', FALSE);
    CheckOrder("");
    Bundled(0, 101, 103, 0, 0, 0, 'b', FALSE);
    CheckOrder("bc");
    Bundled(0, 90, 103, 0, 1, 0, 'x', FALSE);
    Bundled(0, 103, 105, 0, 0, 0, 'd', FALSE);
    CheckOrder("de");

    /* The other session has its own order, and its numbers start again */
    Bundled(0, 106, 105, 0, 0, 0, 'g', FALSE);
    Bundled(5, 4095, 4094, 0, 0, 0, '2', FALSE);
    Bundled(5, 0, 4094, 0, 0, 0, '3', FALSE);
    Bundled(5, 4094, 1, 0, 0, 0, '1', FALSE);
    CheckOrder("123");

    /* A lost frame: the firmware moves on by itself or as the access point asks */
    Release(FALSE, 9, 107);
    CheckOrder("");
    Release(FALSE, 3, 107);
    CheckOrder("g");
    Bundled(0, 108, 107, 0, 0, 0, 'i', FALSE);
    Release(TRUE, 3, 109);
    CheckOrder("i");

    /* The parts of an A-MSDU stay together, also when they had to wait */
    Bundled(0, 109, 109, 0, 0, 1, 'j', FALSE);
    Bundled(0, 109, 110, 0, 0, 0x82, 'k', FALSE);
    CheckOrder("jk");
    /* The same A-MSDU played again, its parts all under the packet number that was used */
    Bundled(0, 109, 110, 0, 0, 1, 'x', FALSE);
    Bundled(0, 109, 110, 0, 0, 0x82, 'x', FALSE);
    CheckOrder("");
    Bundled(0, 111, 110, 0, 0, 1, 'm', FALSE);
    Bundled(0, 111, 110, 0, 0, 0x82, 'n', FALSE);
    CheckOrder("");
    Bundled(0, 110, 112, 0, 0, 0, 'l', FALSE);
    CheckOrder("lmn");

    /* All of it is sent again after a damaged start, and once more */
    Bundled(0, 112, 112, 1, 0, 1, 'x', FALSE);
    Bundled(0, 112, 112, 0, 0, 1, 'o', TRUE);
    Bundled(0, 112, 113, 0, 0, 0x82, 'p', TRUE);
    Bundled(0, 112, 113, 0, 0, 0x82, 'x', TRUE);
    CheckOrder("op");

    /* A whole window behind one lost frame */
    for (i = 1; i < 64; i++)
        Bundled(0, 113 + i, 113, 0, 0, 0, (CHAR)('0' + i), FALSE);
    CheckOrder("");
    Bundled(0, 113, 177, 0, 0, 0, '0', FALSE);
    HOST_CHECK(Ordered == 64);
    for (i = 0; i < Ordered; i++)
        HOST_CHECK(Order[i] == (CHAR)('0' + i));
    Ordered = 0;

    /* What waits is not lost when the session ends or starts again. The end of our own sessions is not an end of this one. */
    Bundled(0, 178, 177, 0, 0, 0, 'q', FALSE);
    AskSession(FALSE, 2, 0, 0);
    HOST_CHECK(Fw.Sessions == 0x21);
    CheckOrder("");
    AskSession(FALSE, 2, 0x0800, 0);
    HOST_CHECK(Fw.Sessions == 0x20);
    CheckOrder("q");
    Bundled(0, 180, 177, 0, 0, 0, 's', FALSE);
    CheckOrder("s");
    Bundled(5, 3, 1, 0, 0, 0, '4', FALSE);
    AskSession(FALSE, 0, PARAMETERS(5, 32), 500);
    HOST_CHECK(Fw.Sessions == 0x20 && IwlGet16(Last(0x516) + 14) == 32);
    CheckOrder("4");
    /* What was sent before the session began */
    Bundled(5, 499, 500, 0, 1, 0, '5', FALSE);
    CheckOrder("5");
    Bundled(5, 501, 500, 0, 0, 0, '6', FALSE);
    CheckOrder("");

    /* The connection ends while frames wait and while a request is on its way */
    ReceiveRequest(FALSE, 0, PARAMETERS(1, 64), 100);
    HOST_CHECK(Work != NULL);
    HOST_CHECK(Oid(NdisRequestSetInformation, OID_DOT11_DISCONNECT_REQUEST, NULL, 0) == NDIS_STATUS_SUCCESS);
    HOST_CHECK(!Fw.Station && !Fw.Sessions);
    Frames = SentFrames;
    AskSession(FALSE, 0, PARAMETERS(0, 64), 100);
    HOST_CHECK(SentFrames == Frames && !Fw.Sessions);
    HOST_CHECK(Connect() && SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS);
    ReceiveRequest(FALSE, 0, PARAMETERS(1, 64), 100);
    HOST_CHECK(Work != NULL);
    i = Logged;
    Halt();
    HOST_CHECK(Logged == i);

    /* The firmware crashes while frames wait */
    NewCard();
    OfferAll();
    HOST_CHECK(Start() && Connect() && SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS);
    AskSession(FALSE, 0, PARAMETERS(0, 64), 100);
    Bundled(0, 102, 100, 0, 0, 0, 'c', FALSE);
    Csr[0x08 / 4] |= 0x02000000;
    Interrupt();
    HOST_CHECK(Device->Failed);
    RunThread();
    HOST_CHECK(Device->Wlan.MlmeState == IWL_MLME_IDLE);
    Halt();
}

/* CCMP replay protection, which the firmware leaves to the driver */
static VOID TestReplay(VOID)
{
    /* The receive counter of a key as Windows hands it over, read in either byte order */
    static const UCHAR Counters[2][6] = { { 1, 2 }, { 0, 0, 0, 0, 2, 1 } };
    ULONG i;

    for (i = 0; i < 2; i++)
    {
        union { DOT11_CIPHER_DEFAULT_KEY_VALUE Value; UCHAR Bytes[80]; } Buffer = {0};
        ULONG Offset = FIELD_OFFSET(DOT11_CIPHER_DEFAULT_KEY_VALUE, ucKey);
        PUCHAR Key = Buffer.Bytes + Offset;
        IWL_KEY_REQUEST Request;

        Buffer.Value.uKeyIndex = 2;
        Buffer.Value.AlgorithmId = DOT11_CIPHER_ALGO_CCMP;
        Buffer.Value.usKeyLength = 12 + 16;
        memcpy(Key, Counters[i], 6);
        Key[8] = 16;
        HOST_CHECK(IwlDecodeKey(OID_DOT11_CIPHER_DEFAULT_KEY, &Buffer, Offset + 12 + 16, Bssid, &Request) == NDIS_STATUS_SUCCESS);
        HOST_CHECK(Request.Send && Request.Group && Request.KeyId == 2 && Request.Rsc == 0x0201);
    }

    NewCard();
    OfferAll();
    HOST_CHECK(Start() && Connect() && SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS && SetKey(TRUE, 1) == NDIS_STATUS_SUCCESS);
    ReceivePn(1, 10, 100, FALSE, ENCRYPTED, FALSE);
    CheckReceived(1);
    /* Played again under a sequence number of its own, which CCMP does not protect, or older still */
    ReceivePn(1, 11, 100, FALSE, ENCRYPTED, FALSE);
    ReceivePn(1, 12, 99, FALSE, ENCRYPTED, FALSE);
    CheckReceived(1);
    /* Each priority and each group key counts on its own */
    ReceivePn(2, 13, 50, FALSE, ENCRYPTED, FALSE);
    CheckReceived(2);
    ReceivePn(3, 14, 50, FALSE, ENCRYPTED, FALSE);
    CheckReceived(3);
    ReceivePn(3, 15, 50, FALSE, ENCRYPTED, FALSE);
    CheckReceived(3);
    /* A group key that was in use before we came is new only past its receive counter */
    KeyRsc = 200;
    HOST_CHECK(SetKey(TRUE, 1) == NDIS_STATUS_SUCCESS);
    KeyRsc = 0;
    ReceivePn(3, 16, 200, FALSE, ENCRYPTED, FALSE);
    CheckReceived(3);
    ReceivePn(3, 17, 201, FALSE, ENCRYPTED, FALSE);
    CheckReceived(4);

    /* A new pairwise key starts again, also with frames of the old one still waiting for a lost one */
    AskSession(FALSE, 0, PARAMETERS(0, 64), 100);
    Ordered = 0;
    Bundled(0, 102, 100, 0, 0, 0, 'c', FALSE);
    CheckOrder("");
    HOST_CHECK(SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS);
    CheckOrder("c");
    BundlePn = 1;
    Bundled(0, 103, 104, 0, 0, 0, 'd', FALSE);
    CheckOrder("d");
    BundlePn = 0;
    ReceivePn(1, 18, 2, FALSE, ENCRYPTED, FALSE);
    HOST_CHECK(ReceivedLength == 24 + 8 + 50 && Received[32] == 1);
    Halt();
}

static VOID TestLoss(VOID)
{
    ULONG Commands, Fast, i;

    /* The firmware crashes while connected: the system hears of it, nothing hangs, and a frame it still holds stays valid */
    NewCard();
    HOST_CHECK(Start() && Connect() && SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS);
    KeepReceived = TRUE;
    ReceiveData(1, 1, FALSE, ENCRYPTED, FALSE);
    HOST_CHECK(Kept != NULL);
    Csr[0x08 / 4] |= 0x02000000;
    Interrupt();
    HOST_CHECK(Device->Failed);
    RunThread();
    HOST_CHECK(Device->Wlan.MlmeState == IWL_MLME_IDLE && CountIndicated(NDIS_STATUS_DOT11_DISASSOCIATION) == 1);
    HOST_CHECK(Send(TRUE, 100) != NDIS_STATUS_SUCCESS);
    HOST_CHECK(!Connect());
    HOST_CHECK(Kept != NULL);
    Halt();

    NewCard();
    Card.RefuseAuth = TRUE;
    HOST_CHECK(Start() && !Connect());
    HOST_CHECK(!Fw.Station && !Fw.LinkActive && !Fw.Queue[0].Id);
    Card.RefuseAuth = FALSE;
    Card.NoQueue = TRUE;
    HOST_CHECK(!Connect() && !Fw.Station && !Fw.LinkActive && !Fw.Queue[0].Id);
    Card.NoQueue = FALSE;
    HOST_CHECK(Connect());
    Halt();

    /* The firmware hangs at any command */
    for (Fast = 0, i = 0, Commands = 0; Fast < 2; i++)
    {
        if (i == Commands && Commands)
        {
            Fast++;
            i = MAXULONG;
            Commands = 0;
            continue;
        }
        NewCard();
        if (Fast)
            OfferAll();
        if (!Commands)
        {
            HOST_CHECK(Start() && Connect() && SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS);
            if (Fast)
                AskSession(FALSE, 0, PARAMETERS(0, 64), 100);
            HOST_CHECK(Oid(NdisRequestSetInformation, OID_DOT11_DISCONNECT_REQUEST, NULL, 0) == NDIS_STATUS_SUCCESS);
            Commands = Fw.Commands;
            HOST_CHECK(Commands > (Fast ? 34 : 30));
            Halt();
            i = MAXULONG;
            continue;
        }
        Card.Answers = i;
        if (!Start())
        {
            CheckGone();
            Expect("FAILED while");
            continue;
        }
        if (Connect())
        {
            SetKey(FALSE, 0);
            if (Fast)
                AskSession(FALSE, 0, PARAMETERS(0, 64), 100);
            Oid(NdisRequestSetInformation, OID_DOT11_DISCONNECT_REQUEST, NULL, 0);
        }
        HOST_CHECK(Device->Wlan.MlmeState == IWL_MLME_IDLE && Device->Failed);
        Halt();
    }

    /* The card is pulled out */
    NewCard();
    HOST_CHECK(Start() && Connect());
    Card.Dead = TRUE;
    {
        NET_DEVICE_PNP_EVENT Event = { .DevicePnPEvent = NdisDevicePnPEventSurpriseRemoved };

        IwlBePnPEvent(Device, &Event);
        RunThread();
        HOST_CHECK(Device->Wlan.MlmeState == IWL_MLME_IDLE);
        DmaActive = Booted = FALSE;
        Csr[0x0C / 4] = 0;
        Halt();
    }
}

static VOID TestStart(VOID)
{
    NewCard();
    HOST_CHECK(Start());
    HOST_CHECK(Boots == 1);
    Halt();
    Expect("OK,");
    Expect("card bz-b0-fm-c0, revision 00000461");
    Expect("radio switch on; firmware status cafe, sku 00051120 00000000 00000000, data 2, last command 01a9, interrupts");
    Expect("address 02-11-22-33-44-55");
    printf("%s\n", ReportText);

    /* The other ways a working card can look: only one cause register, a late hand-over, blank identification, no address from the maker */
    NewCard();
    Card.OnlyMsix = TRUE;
    Card.BusyAttempts = 5;
    Card.OtherPackets = 9;
    Card.CnvId = 0x00000930;
    Card.RfId = 0;
    Card.Strap[0] = 0;
    HOST_CHECK(Start());
    HOST_CHECK(Boots == 1);
    Halt();
    Expect("OK,");
    Expect("card bz-b0-fm-c0");
    Expect("address 06-00-aa-bb-cc-dd");
}

static VOID Restart(VOID)
{
    NDIS_MINIPORT_RESTART_PARAMETERS Parameters = {0};

    HOST_CHECK(Miniport.RestartHandler(Device, &Parameters) == NDIS_STATUS_SUCCESS);
}

/* The NDIS pause contract: no data up or down while paused, and the pause ends once every frame is back */
static VOID TestPause(VOID)
{
    ULONG Frames;

    NewCard();
    HOST_CHECK(Start() && Connect() && SetKey(FALSE, 0) == NDIS_STATUS_SUCCESS);
    HOST_CHECK(Pause() == NDIS_STATUS_SUCCESS);
    ReceiveData(1, 1, FALSE, ENCRYPTED, FALSE);
    HOST_CHECK(!ReceivedFrames);
    Frames = SentFrames;
    HOST_CHECK(Send(FALSE, 100) == NDIS_STATUS_PAUSED && SentFrames == Frames);
    Restart();
    HOST_CHECK(Send(FALSE, 100) == NDIS_STATUS_SUCCESS);
    ReceiveData(1, 2, FALSE, ENCRYPTED, FALSE);
    CheckReceived(1);

    /* The system holds a frame */
    KeepReceived = TRUE;
    ReceiveData(1, 3, FALSE, ENCRYPTED, FALSE);
    KeepReceived = FALSE;
    HOST_CHECK(Kept && Pause() == NDIS_STATUS_PENDING && !PauseCompletions);
    Miniport.ReturnNetBufferListsHandler(Device, Kept, 0);
    Kept = NULL;
    HOST_CHECK(PauseCompletions == 1);
    Restart();

    PauseInIndication = TRUE;
    ReceiveData(1, 4, FALSE, ENCRYPTED, FALSE);
    HOST_CHECK(!PauseInIndication && PauseCompletions == 2);
    Halt();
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
    Card.WrongId = IWLBE_RX_BUFFERS + 1;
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

    /* Memory runs out at any point */
    for (i = 0;; i++)
    {
        NewCard();
        AllocationsLeft = i;
        if (Start())
            break;
        CheckGone();
        Expect(Boots ? "FAILED while loading the radio's data" : "FAILED while reserving memory");
    }
    HOST_CHECK_MSG(i > 85, "%d blocks", i);
    Halt();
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

    HOST_CHECK(UnusedDriverEntry(NULL, NULL) == NDIS_STATUS_SUCCESS);
    TestStart();
    TestPause();
    TestConnection(6, FALSE, FALSE);
    TestConnection(36, TRUE, FALSE);
    TestConnection(6, FALSE, TRUE);
    TestSpeeds();
    TestBundles();
    TestReplay();
    TestLoss();
    TestFailures();
    TestDamagedFile();
    return HOST_CHECK_DONE();
}
