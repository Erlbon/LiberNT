/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Removing the function that holds the firmware's picture leaves that picture reachable
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/bus/pci/pdo.c"
#include "drivers/bus/pci/config.c"
#include <hostrt.h>

BOOLEAN HasDebuggingDevice;
KEVENT PciGlobalLock;

#define TEST_BAR        0x7F0000000ULL
#define TEST_BAR_SIZE   0x10000000UL
#define TEST_PM         0x50

static PCI_COMMON_CONFIG Config;
static ULONGLONG FrameBufferBase;

BOOLEAN NTAPI InbvGetGopFrameBufferInfo(PLOADER_PARAMETER_FRAMEBUFFER Info)
{
    RtlZeroMemory(Info, sizeof(*Info));
    Info->FrameBufferBase.QuadPart = (LONGLONG)FrameBufferBase;
    return FrameBufferBase != 0;
}

ULONG_PTR NTAPI KeIpiGenericCall(PKIPI_BROADCAST_WORKER Worker, ULONG_PTR Context)
{
    return Worker(Context);
}

KAFFINITY NTAPI KeQueryActiveProcessors(VOID)
{
    return 1;
}

ULONG NTAPI HalGetBusDataByOffset(BUS_DATA_TYPE Type, ULONG Bus, ULONG Slot, PVOID Buffer, ULONG Offset, ULONG Length)
{
    (void)Type; (void)Bus; (void)Slot;
    RtlCopyMemory(Buffer, (PUCHAR)&Config + Offset, Length);
    return Length;
}

ULONG NTAPI HalSetBusDataByOffset(BUS_DATA_TYPE Type, ULONG Bus, ULONG Slot, PVOID Buffer, ULONG Offset, ULONG Length)
{
    (void)Type; (void)Bus; (void)Slot;
    RtlCopyMemory((PUCHAR)&Config + Offset, Buffer, Length);
    Config.u.type0.BaseAddresses[0] = (Config.u.type0.BaseAddresses[0] & ~(TEST_BAR_SIZE - 1)) | PCI_TYPE_64BIT;
    RtlZeroMemory(&Config.u.type0.BaseAddresses[2], 4 * sizeof(ULONG));
    return Length;
}

NTSTATUS PciAcpiSetPower(ULONG Segment, ULONG Bus, ULONG Device, ULONG Function, ULONG State, ULONG Flags, PULONG ReachedState)
{
    (void)Segment; (void)Bus; (void)Device; (void)Function; (void)State; (void)Flags; (void)ReachedState;
    return STATUS_NOT_FOUND;
}

POWER_STATE NTAPI PoSetPowerState(PDEVICE_OBJECT DeviceObject, POWER_STATE_TYPE Type, POWER_STATE State)
{
    (void)DeviceObject; (void)Type;
    return State;
}

VOID NTAPI HalFreeMsiMessageAddressEx(ULONG RequesterId)
{
    (void)RequesterId;
}

static VOID Send(PDEVICE_OBJECT Pdo, UCHAR Minor)
{
    PIRP Irp = IoAllocateIrp(1, FALSE);
    PIO_STACK_LOCATION Stack;

    IoSetNextIrpStackLocation(Irp);
    Stack = IoGetCurrentIrpStackLocation(Irp);
    Stack->MajorFunction = IRP_MJ_PNP;
    Stack->MinorFunction = Minor;
    HOST_CHECK(PdoPnpControl(Pdo, Irp) == STATUS_SUCCESS);
    IoFreeIrp(Irp);
}

static VOID Check(PCSTR What, UCHAR Minor, ULONGLONG Picture, BOOLEAN Kept)
{
    static DEVICE_OBJECT Pdo, Fdo;
    static PDO_DEVICE_EXTENSION Extension;
    static FDO_DEVICE_EXTENSION Parent;
    static PCI_DEVICE Device;
    USHORT PowerState;

    RtlZeroMemory(&Extension, sizeof(Extension));
    RtlZeroMemory(&Parent, sizeof(Parent));
    RtlZeroMemory(&Device, sizeof(Device));
    RtlZeroMemory(&Config, sizeof(Config));
    KeInitializeEvent(&PciGlobalLock, SynchronizationEvent, TRUE);
    KeInitializeSpinLock(&Parent.DeviceListLock);
    KeInitializeSpinLock(&Extension.WaitWakeSpinLock);
    IoInitializeRemoveLock(&Extension.RemoveLock, TAG_PCI, 0, 0);
    Parent.BusRangeEnd = 0xFF;
    Fdo.DeviceExtension = &Parent;
    Pdo.DeviceExtension = &Extension;

    Config.VendorID = 0x1002;
    Config.DeviceID = 0x1636;
    Config.BaseClass = PCI_CLASS_DISPLAY_CTLR;
    Config.Command = PCI_ENABLE_IO_SPACE | PCI_ENABLE_MEMORY_SPACE | PCI_ENABLE_BUS_MASTER;
    Config.u.type0.BaseAddresses[0] = (ULONG)TEST_BAR | PCI_TYPE_64BIT;
    Config.u.type0.BaseAddresses[1] = (ULONG)(TEST_BAR >> 32);
    Device.PciConfig = Config;
    Device.PmCapability = TEST_PM;
    Device.Reported = TRUE;
    Extension.PciDevice = &Device;
    Extension.Fdo = &Fdo;
    Extension.Common.DevicePowerState = PowerDeviceD0;
    FrameBufferBase = Picture;

    Send(&Pdo, Minor);
    if (Minor == IRP_MN_SURPRISE_REMOVAL)
        Send(&Pdo, IRP_MN_REMOVE_DEVICE);

    RtlCopyMemory(&PowerState, (PUCHAR)&Config + TEST_PM + 4, sizeof(PowerState));
    HOST_CHECK_MSG(!!(Config.Command & PCI_ENABLE_MEMORY_SPACE) == Kept, "%s: command 0x%x", What, Config.Command);
    HOST_CHECK_MSG(!(Config.Command & (PCI_ENABLE_IO_SPACE | PCI_ENABLE_BUS_MASTER)), "%s: command 0x%x", What, Config.Command);
    if (Minor != IRP_MN_STOP_DEVICE)
        HOST_CHECK_MSG((PowerState & 3) == (Kept ? 0 : 3), "%s: power state D%u", What, PowerState & 3);
    HOST_CHECK_MSG(Config.u.type0.BaseAddresses[0] == ((ULONG)TEST_BAR | PCI_TYPE_64BIT) &&
                   Config.u.type0.BaseAddresses[1] == (ULONG)(TEST_BAR >> 32), "%s: the address changed", What);
}

int main(void)
{
    Check("picture at the start, removed", IRP_MN_REMOVE_DEVICE, TEST_BAR, TRUE);
    Check("picture at the end, failed", IRP_MN_SURPRISE_REMOVAL, TEST_BAR + TEST_BAR_SIZE - 1, TRUE);
    Check("picture right behind the function", IRP_MN_REMOVE_DEVICE, TEST_BAR + TEST_BAR_SIZE, FALSE);
    Check("picture 4 GB below", IRP_MN_REMOVE_DEVICE, TEST_BAR - 0x100000000ULL, FALSE);
    Check("no firmware picture", IRP_MN_SURPRISE_REMOVAL, 0, FALSE);
    Check("stopped to move its memory", IRP_MN_STOP_DEVICE, TEST_BAR, FALSE);
    return HOST_CHECK_DONE();
}
