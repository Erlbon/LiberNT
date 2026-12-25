/*
 * PROJECT:         ReactOS kernel-mode tests
 * LICENSE:         LGPLv2+ - See COPYING.LIB in the top level directory
 * PURPOSE:         Kernel-Mode Test Suite UUIDs test
 * PROGRAMMER:      Pierre Schweitzer <pierre@reactos.org>
 */

#include <kmt_test.h>

#define NDEBUG
#include <debug.h>

START_TEST(ExUuid)
{
    LUID FirstLuid;
    LUID SecondLuid;
    UUID Uuid;
    UUID LaterUuid;
    LARGE_INTEGER SystemTime;
    LARGE_INTEGER NewTime;
    ULONGLONG InterruptTime;
    NTSTATUS Status;
    ULONG i;

    Status = ZwAllocateLocallyUniqueId(&FirstLuid);
    trace("first ZwAllocateLocallyUniqueId returned 0x%08lx, LUID %08lx:%08lx\n",
          Status, (ULONG)FirstLuid.HighPart, FirstLuid.LowPart);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = ZwAllocateLocallyUniqueId(&SecondLuid);
    trace("second ZwAllocateLocallyUniqueId returned 0x%08lx, LUID %08lx:%08lx\n",
          Status, (ULONG)SecondLuid.HighPart, SecondLuid.LowPart);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok(FirstLuid.HighPart != SecondLuid.HighPart || FirstLuid.LowPart != SecondLuid.LowPart,
       "successive LUID allocations were identical\n");

    for (i = 0; i < 1000; i++)
    {
        Status = ExUuidCreate(&Uuid);
        ok(Status == STATUS_SUCCESS || Status == RPC_NT_UUID_LOCAL_ONLY,
           "ExUuidCreate returned unexpected status: 0x%lx\n", Status);
        ok((Uuid.Data3 & 0xF000) == 0x1000, "Invalid UUID version: 0x%x\n", (Uuid.Data3 & 0xF000));
        ok((Uuid.Data4[0] & 0xC0) == 0x80, "Invalid UUID variant: 0x%x\n", (Uuid.Data4[0] & 0xF0));
    }

    /* Neither a clock that is set back nor many UUIDs within one tick of it stop new UUIDs.
       The system reads the clock again after 10000 of them */
    KeQuerySystemTime(&SystemTime);
    InterruptTime = KeQueryInterruptTime();
    NewTime.QuadPart = SystemTime.QuadPart - 60 * 60 * 10000000LL;
    Status = ZwSetSystemTime(&NewTime, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);

    for (i = 0; i < 100000; i++)
    {
        Status = ExUuidCreate(&LaterUuid);
        if (!NT_SUCCESS(Status))
            break;
    }
    ok(NT_SUCCESS(Status), "ExUuidCreate returned 0x%lx after %lu UUIDs\n", Status, i);
    ok(LaterUuid.Data4[0] != Uuid.Data4[0] || LaterUuid.Data4[1] != Uuid.Data4[1],
       "The clock sequence is still %02x%02x\n", Uuid.Data4[0], Uuid.Data4[1]);

    SystemTime.QuadPart += KeQueryInterruptTime() - InterruptTime;
    Status = ZwSetSystemTime(&SystemTime, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
}
