/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     BTHUSB starts the Intel AX211 and BE201 from their bootloader and patches the ROM of the 7265
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/bluetooth/bthusb/bthusb.c"
#include "drivers/bluetooth/bthusb/intel.c"
#include <hostrt.h>
#include <hostwdf.h>
#include <setjmp.h>

#define AX211_CHIP          0x00173700
#define BE201_CHIP          0x001D3700
#define BOOT_ADDRESS        0x00100800
#define HEADERS             964
#define ROM_7265            0           /* no chip id: it answers in the older format */

static BTHUSB_DEVICE Dev;
static jmp_buf ThreadEnd;
static NTSTATUS ThreadStatus;
static PKSTART_ROUTINE ThreadRoutine;

/* The simulated controller */
static ULONG Chip, CnviTop, CnvrTop;
static UCHAR Image;
static UCHAR Received[4][4096];
static ULONG ReceivedLength[4], Boots, Resets, Settings, SettingBeforeDdc, Patches, Failing;
static UCHAR Setting[2], Ddc[64];
static ULONG DdcLength;
static LIST_ENTRY Events = { &Events, &Events };

/* The simulated 7265 */
static UCHAR PatchNumber, LeaveMode;
static ULONG Enters, Leaves, PatchCommands, Settled, WrongAnswer;
static BOOLEAN Manufacturer;

/* The files and the UEFI variable */
static UCHAR Firmware[4096];
static ULONG FirmwareLength;
static const UCHAR DdcFile[] = { 3, 0x28, 0x01, 0x18, 4, 0x11, 0x02, 0xAA, 0xBB };
static PCWSTR ExpectedName;
static BOOLEAN FileMissing, ExactPatchMissing;
static const UCHAR ExactPatch[] =
{
    1, 0x8E, 0xFC, 3, 0xAA, 0xBB, 0xCC,     2, 0x0E, 4, 1, 0x8E, 0xFC, 0,
    1, 0x2F, 0xFC, 1, 0x05,                 2, 0x0F, 4, 0, 1, 0x2F, 0xFC, 2, 0xFF, 2, 0x19, 0,
    1, 0x8E, 0xFC, 1, 0xDD,                 2, 0x0E, 4, 1, 0x8E, 0xFC, 0,
};
static const UCHAR DefaultPatch[] = { 1, 0x2F, 0xFC, 1, 0x05, 2, 0x0F, 4, 0, 1, 0x2F, 0xFC, 2, 0xFF, 2, 0x19, 0 };
static const struct { PCWSTR Name; const UCHAR *Data; ULONG Length; } Patches7265[] =
{
    { L"\\SystemRoot\\System32\\drivers\\intel\\ibt-hw-37.8.10-fw-22.50.19.14.f.bseq", ExactPatch, sizeof(ExactPatch) },
    { L"\\SystemRoot\\System32\\drivers\\intel\\ibt-hw-37.8.bseq", DefaultPatch, sizeof(DefaultPatch) },
};
static ULONG PatchCut;
static ULONG Opened;
static UCHAR Variable[8];
static ULONG VariableLength;

static VOID Reply(const UCHAR *Data, ULONG Length)
{
    PBTHUSB_PACKET Packet = ExAllocatePoolWithTag(NonPagedPool, FIELD_OFFSET(BTHUSB_PACKET, Data) + Length, BTHUSB_TAG);

    Packet->Length = Length;
    RtlCopyMemory(Packet->Data, Data, Length);
    InsertTailList(&Events, &Packet->Link);
}

static VOID Complete(USHORT Opcode, UCHAR Status, const UCHAR *Data, ULONG Length)
{
    UCHAR Event[256] = { HCI_EVENT_COMMAND_COMPLETE, (UCHAR)(4 + Length), 1, (UCHAR)Opcode, (UCHAR)(Opcode >> 8), Status };

    RtlCopyMemory(Event + 6, Data, Length);
    Reply(Event, 6 + Length);
}

static VOID SendVersion(VOID)
{
    const UCHAR Rom[] = { 0x37, 8, 0x10, 0x22, 0x50, 0x19, 0x14, 0x0F, PatchNumber };
    UCHAR Tlv[] = { 0x10, 4, 0, 0, 0, 0, 0x11, 4, 0, 0, 0, 0, 0x12, 4, 0, 0, 0, 0, 0x1C, 1, Image, 0x2E, 1, 0, 0x2F, 1, 1 };

    if (Chip == ROM_7265)
    {
        HOST_CHECK(Resets);
        Complete(0xFC05, 0, Rom, sizeof(Rom));
        return;
    }
    RtlCopyMemory(Tlv + 2, &CnviTop, 4);
    RtlCopyMemory(Tlv + 8, &CnvrTop, 4);
    RtlCopyMemory(Tlv + 14, &Chip, 4);
    Complete(0xFC05, 0, Tlv, sizeof(Tlv));
}

NTSTATUS BthUsbWrite(PBTHUSB_DEVICE Device, BTHX_HCI_PACKET_TYPE Type, const UCHAR *Data, ULONG Length, WDFREQUEST Request)
{
    static const UCHAR Downloaded[] = { 0xFF, 5, 6, 0, 0x09, 0xFC, 0 }, Booted[] = { 0xFF, 7, 2, 0, 0, 0, 0, 0, 0 };
    USHORT Opcode = Data[0] | Data[1] << 8;
    UCHAR Kind, Status = Opcode == Failing;

    HOST_CHECK(Device == &Dev);
    HOST_CHECK(!Request);
    HOST_CHECK(Length == 3u + Data[2]);
    HOST_CHECK(Type == (Opcode == 0xFC09 ? HciPacketAclData : HciPacketCommand));
    switch (Opcode)
    {
        case 0xFC05:
            HOST_CHECK(Data[2] == 1 && Data[3] == 0xFF);
            SendVersion();
            break;
        case 0xFC09:
            HOST_CHECK(Image == 1);
            Kind = Data[3];
            HOST_CHECK(Kind < 4);
            HOST_CHECK(ReceivedLength[Kind] + Length - 4 <= sizeof(Received[Kind]));
            RtlCopyMemory(Received[Kind] + ReceivedLength[Kind], Data + 4, Length - 4);
            ReceivedLength[Kind] += Length - 4;
            Complete(Opcode, Status, NULL, 0);
            if (Kind == 1 && ReceivedLength[1] == FirmwareLength - HEADERS)
                Reply(Downloaded, sizeof(Downloaded));
            break;
        case 0xFC01:
            HOST_CHECK(Image == 1);
            HOST_CHECK(Data[2] == 8);
            HOST_CHECK(*(const UNALIGNED ULONG *)(Data + 7) == BOOT_ADDRESS);
            Boots++;
            Image = 3;
            Reply(Booted, sizeof(Booted));
            break;
        case 0xFC0A:
            HOST_CHECK(Image == 3);
            HOST_CHECK(Data[2] == 2);
            RtlCopyMemory(Setting, Data + 3, 2);
            Settings++;
            SettingBeforeDdc = !DdcLength;
            Complete(Opcode, Status, NULL, 0);
            break;
        case 0xFC8B:
            HOST_CHECK(Image == 3);
            HOST_CHECK(DdcLength + Data[2] <= sizeof(Ddc));
            RtlCopyMemory(Ddc + DdcLength, Data + 3, Data[2]);
            DdcLength += Data[2];
            Complete(Opcode, Status, NULL, 0);
            break;
        case 0xFC11:
            HOST_CHECK(Chip == ROM_7265);
            HOST_CHECK(Data[2] == 2);
            HOST_CHECK(Manufacturer == !Data[3]);
            Manufacturer = Data[3];
            if (Manufacturer)
            {
                HOST_CHECK(!Data[4]);
                Enters++;
            }
            else
            {
                Leaves++;
                LeaveMode = Data[4];
                if (LeaveMode == 2)
                    PatchNumber = 0x31;
            }
            Complete(Opcode, Status, NULL, 0);
            break;
        case 0xFC8E:
            HOST_CHECK(Manufacturer);
            HOST_CHECK(PatchCommands < 2);
            HOST_CHECK(RtlEqualMemory(Data, PatchCommands ? ExactPatch + 32 : ExactPatch + 1, Length));
            PatchCommands++;
            Complete(0, 0, NULL, 0);
            Complete(Opcode, PatchCommands == WrongAnswer, NULL, 0);
            break;
        case 0xFC2F:
        {
            static const UCHAR Pending[] = { 0x0F, 4, 0, 1, 0x2F, 0xFC }, Done[] = { 0xFF, 2, 0x19, 0 };

            HOST_CHECK(Manufacturer);
            HOST_CHECK(Data[3] == 5);
            Settled++;
            Reply(Pending, sizeof(Pending));
            Reply(Done, sizeof(Done));
            break;
        }
        case HCI_COMMAND_RESET:
            HOST_CHECK(Image == 3);
            HOST_CHECK(!Manufacturer);
            Resets++;
            Complete(Opcode, Status, NULL, 0);
            break;
        default:
            HOST_CHECK_MSG(FALSE, "unexpected command %04x", Opcode);
    }
    return STATUS_SUCCESS;
}

PBTHUSB_PACKET BthUsbTakePacket(PBTHUSB_DEVICE Device, BTHUSB_RX_KIND Kind)
{
    (void)Device;
    HOST_CHECK(Kind == BthUsbRxEvent);
    return IsListEmpty(&Events) ? NULL : CONTAINING_RECORD(RemoveHeadList(&Events), BTHUSB_PACKET, Link);
}

NTSTATUS RtkBtLoadPatch(RTKBT_HCI_COMMAND Command, PVOID Context, RTKBT_BUS Bus, PRTKBT_VERSION Version)
{
    (void)Command; (void)Context; (void)Bus; (void)Version;
    Patches++;
    return STATUS_SUCCESS;
}

NTSTATUS BthUsbConfigure(PBTHUSB_DEVICE Device) { (void)Device; return STATUS_SUCCESS; }
VOID BthUsbUnconfigure(PBTHUSB_DEVICE Device) { (void)Device; }
NTSTATUS BthUsbStartReads(PBTHUSB_DEVICE Device) { (void)Device; return STATUS_SUCCESS; }
VOID BthUsbStopIo(PBTHUSB_DEVICE Device) { (void)Device; }
VOID BthUsbDeliverPackets(PBTHUSB_DEVICE Device, BTHUSB_RX_KIND Kind) { (void)Device; (void)Kind; }
VOID BthUsbFlushPackets(PBTHUSB_DEVICE Device) { (void)Device; }
VOID NTAPI BthUsbRecoverReads(WDFWORKITEM WorkItem) { (void)WorkItem; }

NTSTATUS NTAPI ZwCreateFile(PHANDLE File, ACCESS_MASK Access, POBJECT_ATTRIBUTES Attributes, PIO_STATUS_BLOCK IoStatus,
                            PLARGE_INTEGER Size, ULONG FileAttributes, ULONG Share, ULONG Disposition, ULONG Options, PVOID Ea, ULONG EaLength)
{
    UNICODE_STRING Name;
    WCHAR Wanted[128];
    ULONG Which;

    (void)Access; (void)IoStatus; (void)Size; (void)FileAttributes; (void)Share; (void)Disposition; (void)Options; (void)Ea; (void)EaLength;
    if (Chip == ROM_7265)
    {
        for (Which = 0; Which < RTL_NUMBER_OF(Patches7265); Which++)
        {
            RtlInitUnicodeString(&Name, Patches7265[Which].Name);
            if (RtlEqualUnicodeString(&Name, Attributes->ObjectName, TRUE))
                break;
        }
        HOST_CHECK_MSG(Which < RTL_NUMBER_OF(Patches7265), "the wrong patch file is opened");
        if (FileMissing || (!Which && ExactPatchMissing))
            return STATUS_OBJECT_NAME_NOT_FOUND;
        Opened++;
        *File = (HANDLE)(ULONG_PTR)(3 + Which);
        return STATUS_SUCCESS;
    }
    for (Which = 1; Which <= 2; Which++)
    {
        RtlStringCbPrintfW(Wanted, sizeof(Wanted), L"\\SystemRoot\\System32\\drivers\\intel\\%s.%s", ExpectedName, Which == 1 ? L"sfi" : L"ddc");
        RtlInitUnicodeString(&Name, Wanted);
        if (RtlEqualUnicodeString(&Name, Attributes->ObjectName, TRUE))
            break;
    }
    HOST_CHECK_MSG(Which <= 2, "the wrong firmware file is opened");
    if (FileMissing)
        return STATUS_OBJECT_NAME_NOT_FOUND;
    Opened++;
    *File = (HANDLE)(ULONG_PTR)Which;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ZwQueryInformationFile(HANDLE File, PIO_STATUS_BLOCK IoStatus, PVOID Information, ULONG Length, FILE_INFORMATION_CLASS Class)
{
    (void)IoStatus;
    HOST_CHECK(Class == FileStandardInformation && Length == sizeof(FILE_STANDARD_INFORMATION));
    ((PFILE_STANDARD_INFORMATION)Information)->EndOfFile.QuadPart = (ULONG_PTR)File == 1 ? FirmwareLength :
        (ULONG_PTR)File == 2 ? sizeof(DdcFile) : Patches7265[(ULONG_PTR)File - 3].Length - PatchCut;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ZwReadFile(HANDLE File, HANDLE Event, PIO_APC_ROUTINE Apc, PVOID Context, PIO_STATUS_BLOCK IoStatus,
                          PVOID Buffer, ULONG Length, PLARGE_INTEGER Offset, PULONG Key)
{
    (void)Event; (void)Apc; (void)Context; (void)Offset; (void)Key;
    RtlCopyMemory(Buffer, (ULONG_PTR)File == 1 ? Firmware :
                  (ULONG_PTR)File == 2 ? DdcFile : Patches7265[(ULONG_PTR)File - 3].Data, Length);
    IoStatus->Information = Length;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ZwClose(HANDLE Handle) { (void)Handle; return STATUS_SUCCESS; }

NTSTATUS NTAPI ExGetFirmwareEnvironmentVariable(PUNICODE_STRING Name, LPGUID Vendor, PVOID Value, PULONG Length, PULONG Attributes)
{
    static const GUID Common = { 0xE65D8884, 0xD4AF, 0x4B20, { 0x8D, 0x03, 0x77, 0x2E, 0xCC, 0x3D, 0xA5, 0x31 } };
    UNICODE_STRING Wanted = RTL_CONSTANT_STRING(L"UefiCnvCommonDSBR");

    (void)Attributes;
    HOST_CHECK(RtlEqualUnicodeString(Name, &Wanted, FALSE));
    HOST_CHECK(RtlEqualMemory(Vendor, &Common, sizeof(Common)));
    if (!VariableLength)
        return STATUS_VARIABLE_NOT_FOUND;
    if (*Length < VariableLength)
    {
        *Length = VariableLength;
        return STATUS_BUFFER_TOO_SMALL;
    }
    RtlZeroMemory(Value, *Length);
    RtlCopyMemory(Value, Variable, VariableLength);
    *Length = VariableLength;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI PsCreateSystemThread(PHANDLE Thread, ULONG Access, POBJECT_ATTRIBUTES Attributes, HANDLE Process, PCLIENT_ID Id, PKSTART_ROUTINE Routine, PVOID Context)
{
    (void)Access; (void)Attributes; (void)Process; (void)Id;
    HOST_CHECK(Context == &Dev);
    *Thread = NULL;
    ThreadRoutine = Routine;
    return STATUS_SUCCESS;
}

static POBJECT_TYPE ThreadType;
POBJECT_TYPE *__imp_PsThreadType = &ThreadType;

NTSTATUS NTAPI ObReferenceObjectByHandle(HANDLE Handle, ACCESS_MASK Access, POBJECT_TYPE Type, KPROCESSOR_MODE Mode, PVOID *Object, POBJECT_HANDLE_INFORMATION Information)
{
    (void)Handle; (void)Access; (void)Type; (void)Mode; (void)Information;
    *Object = &ThreadType;
    return STATUS_SUCCESS;
}

VOID NTAPI IoInvalidateDeviceRelations(PDEVICE_OBJECT DeviceObject, DEVICE_RELATION_TYPE Type) { (void)DeviceObject; (void)Type; }

NTSTATUS NTAPI PsTerminateSystemThread(NTSTATUS Status)
{
    ThreadStatus = Status;
    longjmp(ThreadEnd, 1);
}

static PVOID NTAPI GetTypedContext(PWDF_DRIVER_GLOBALS Globals, WDFOBJECT Handle, PCWDF_OBJECT_CONTEXT_TYPE_INFO TypeInfo)
{
    (void)Globals; (void)Handle; (void)TypeInfo;
    return &Dev;
}

static VOID MakeFirmware(VOID)
{
    static const UCHAR Boot[] = { 0x0E, 0xFC, 7, 0x00, 0x08, 0x10, 0x00, 1, 2, 3 };
    ULONG i, Part;

    for (i = 0; i < HEADERS; i++)
        Firmware[i] = (UCHAR)(i * 7);
    Firmware[0] = Firmware[644] = 6;
    *(UNALIGNED ULONG *)(Firmware + 8) = 0x10000;
    *(UNALIGNED ULONG *)(Firmware + 652) = 0x20000;
    RtlCopyMemory(Firmware + HEADERS, Boot, sizeof(Boot));
    FirmwareLength = HEADERS + sizeof(Boot);
    for (Part = 0; Part < 9; Part++)
    {
        ULONG Size = Part ? 243 : 239;

        Firmware[FirmwareLength] = 0x8E;
        Firmware[FirmwareLength + 1] = 0xFC;
        Firmware[FirmwareLength + 2] = (UCHAR)Size;
        for (i = 0; i < Size; i++)
            Firmware[FirmwareLength + 3 + i] = (UCHAR)(Part + i);
        FirmwareLength += 3 + Size;
    }
    while ((FirmwareLength - HEADERS) % 4)
    {
        Firmware[FirmwareLength++] = 0x02;
        Firmware[FirmwareLength++] = 0xFC;
        Firmware[FirmwareLength++] = 0;
    }
}

static VOID Start(USHORT ProductId, ULONG ChipId, UCHAR FirstImage)
{
    while (!IsListEmpty(&Events))
        ExFreePoolWithTag(CONTAINING_RECORD(RemoveHeadList(&Events), BTHUSB_PACKET, Link), BTHUSB_TAG);
    RtlZeroMemory(&Dev, sizeof(Dev));
    RtlZeroMemory(ReceivedLength, sizeof(ReceivedLength));
    Enters = Leaves = PatchCommands = Settled = 0;
    LeaveMode = 0xFF;
    Manufacturer = FALSE;
    Boots = Resets = Settings = Patches = DdcLength = Opened = 0;
    KeInitializeSpinLock(&Dev.Lock);
    KeInitializeEvent(&Dev.EventArrived, SynchronizationEvent, FALSE);
    Dev.VendorId = 0x8087;
    Dev.ProductId = ProductId;
    Dev.Child = (WDFDEVICE)&Dev;
    Chip = ChipId;
    Image = FirstImage;
    HOST_CHECK(BthUsbEvtD0Entry((WDFDEVICE)&Dev, WdfPowerDeviceD3) == STATUS_SUCCESS);
    if (!setjmp(ThreadEnd))
        ThreadRoutine(&Dev);
}

static VOID CheckStarted(VOID)
{
    HOST_CHECK_MSG(ThreadStatus == STATUS_SUCCESS, "the start failed with 0x%08x", (unsigned)ThreadStatus);
    HOST_CHECK(Dev.Ready);
    HOST_CHECK(!Dev.IntelBootloader);
    HOST_CHECK(Resets == (Chip == ROM_7265 ? 2 : 1) && Patches == 1);
}

static VOID CheckDownloaded(VOID)
{
    CheckStarted();
    HOST_CHECK(Boots == 1);
    HOST_CHECK(ReceivedLength[0] == 128 && RtlEqualMemory(Received[0], Firmware + 644, 128));
    HOST_CHECK(ReceivedLength[3] == 96 && RtlEqualMemory(Received[3], Firmware + 772, 96));
    HOST_CHECK(ReceivedLength[2] == 96 && RtlEqualMemory(Received[2], Firmware + 868, 96));
    HOST_CHECK(ReceivedLength[1] == FirmwareLength - HEADERS);
    HOST_CHECK(RtlEqualMemory(Received[1], Firmware + HEADERS, FirmwareLength - HEADERS));
    HOST_CHECK(DdcLength == sizeof(DdcFile) && RtlEqualMemory(Ddc, DdcFile, sizeof(DdcFile)));
}

static VOID CheckRefused(VOID)
{
    HOST_CHECK(!NT_SUCCESS(ThreadStatus));
    HOST_CHECK(!Dev.Ready);
    HOST_CHECK(!Resets);
}

/* Whatever becomes of its patch, the 7265 works */
static VOID Start7265(UCHAR FirstPatch, ULONG WantedFiles, UCHAR WantedLeave)
{
    PatchNumber = FirstPatch;
    Start(0x0A2A, ROM_7265, 3);
    CheckStarted();
    HOST_CHECK_MSG(Opened == WantedFiles, "%u files were read", Opened);
    HOST_CHECK(Enters == WantedFiles && Leaves == WantedFiles);
    HOST_CHECK_MSG(LeaveMode == WantedLeave, "the patch mode ended with %u", LeaveMode);
    HOST_CHECK(!Boots && !ReceivedLength[0] && !Settings && !DdcLength);
}

int main(void)
{
    /* The variable's value, and what the controller is told: whether to override its default, and with what */
    static const struct { ULONG Length; UCHAR Value[5]; UCHAR Setting[2]; } Resistors[] =
    {
        { 0 },
        { 5, { 0, 0x00 }, { 0, 0 } },
        { 5, { 0, 0xF1 }, { 1, 0xF } },
        { 5, { 0, 0xB1 }, { 1, 0xB } },
        { 5, { 0, 0x51 }, { 0, 0 } },
        { 5, { 0, 0xF1, 1 }, { 0, 0 } },
        { 2, { 0, 0xF1 }, { 0, 0 } },
        { 8, { 0, 0xF1 }, { 0, 0 } },
    };
    ULONG i;

    HostWdfSet(WdfObjectGetTypedContextWorker, GetTypedContext);
    MakeFirmware();

    ExpectedName = L"ibt-0040-0041";
    CnviTop = 0x00000400;
    CnvrTop = 0x00000410;
    Start(0x0033, AX211_CHIP, 1);
    CheckDownloaded();
    HOST_CHECK(!Settings);

    ExpectedName = L"ibt-0093-0291";
    CnviTop = 0x00000930;
    CnvrTop = 0x02000910;
    for (i = 0; i < RTL_NUMBER_OF(Resistors); i++)
    {
        VariableLength = Resistors[i].Length;
        RtlZeroMemory(Variable, sizeof(Variable));
        RtlCopyMemory(Variable, Resistors[i].Value, sizeof(Resistors[i].Value));
        Start(0x0037, BE201_CHIP, 1);
        CheckDownloaded();
        HOST_CHECK_MSG(Settings == 1 && SettingBeforeDdc, "case %u: %u settings", i, Settings);
        HOST_CHECK_MSG(RtlEqualMemory(Setting, Resistors[i].Setting, 2), "case %u: set to %u, %u", i, Setting[0], Setting[1]);
    }
    VariableLength = 0;

    Failing = 0xFC0A;
    Start(0x0037, BE201_CHIP, 1);
    CheckRefused();
    Failing = 0;

    /* Another system left its firmware running */
    Start(0x0037, BE201_CHIP, 3);
    CheckStarted();
    HOST_CHECK(!Opened && !Boots && !Settings);

    FileMissing = TRUE;
    Start(0x0037, BE201_CHIP, 1);
    CheckRefused();
    HOST_CHECK(!ReceivedLength[0]);
    FileMissing = FALSE;

    /* From this chip on, a loader of its own goes first */
    Start(0x0037, 0x001E3700, 1);
    CheckRefused();
    HOST_CHECK(!Opened && !ReceivedLength[0]);

    Start7265(0, 1, 2);
    HOST_CHECK(PatchCommands == 2 && Settled == 1);
    Start7265(0x31, 0, 0xFF);

    ExactPatchMissing = TRUE;
    Start7265(0, 1, 0);
    HOST_CHECK(!PatchCommands && Settled == 1);
    ExactPatchMissing = FALSE;

    FileMissing = TRUE;
    Start7265(0, 0, 0xFF);
    FileMissing = FALSE;

    for (WrongAnswer = 1; WrongAnswer <= 2; WrongAnswer++)
    {
        Start7265(0, 1, 1);
        HOST_CHECK(PatchCommands == WrongAnswer);
    }
    WrongAnswer = 0;

    /* A file that ends inside its last command or answer, or before that answer */
    for (PatchCut = 1; PatchCut < 12; PatchCut++)
        Start7265(0, 1, 1);
    PatchCut = 0;

    HOST_CHECK(HostPoolAllocations == HostPoolFrees);
    return HOST_CHECK_DONE();
}
