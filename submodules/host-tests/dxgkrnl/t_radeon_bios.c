/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Radeon BIOS report: outputs, display commands and damaged firmware tables
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#define main RadeonBiosMain
#include "modules/rostests/tests/radeonbios/radeonbios.c"
#undef main
#include <hostcheck.h>

#define IMAGE_AT (0x4C + 28)
#define IMAGE_SIZE 0x400
#define TABLE_SIZE (IMAGE_AT + IMAGE_SIZE)

static UCHAR Good[TABLE_SIZE];
static char Text[16384];

UINT WINAPI
GetSystemFirmwareTable(DWORD Provider, DWORD Table, PVOID Buffer, DWORD Size)
{
    HOST_CHECK(Provider == 0x41435049 && Table == 0x54434656);
    if (Size >= sizeof(Good)) memcpy(Buffer, Good, sizeof(Good));
    return sizeof(Good);
}

DWORD WINAPI
GetLastError(VOID)
{
    return 0;
}

static void
Put16(ULONG Offset, USHORT Value)
{
    Good[Offset] = (UCHAR)Value;
    Good[Offset + 1] = (UCHAR)(Value >> 8);
}

static void
Put32(ULONG Offset, ULONG Value)
{
    Put16(Offset, (USHORT)Value);
    Put16(Offset + 2, (USHORT)(Value >> 16));
}

static void
Image16(ULONG Offset, USHORT Value)
{
    Put16(IMAGE_AT + Offset, Value);
}

static void
BuildTable(void)
{
    static const UCHAR Records[] = { 1, 4, 0x91, 0, 2, 4, 3, 0, 0xFF, 0 };

    memset(Good, 0, sizeof(Good));
    memcpy(Good, "VFCT", 4);
    Put32(4, TABLE_SIZE);
    Put32(0x34, 0x4C);
    Put32(0x4C, 8);
    Put16(0x58, 0x1002);
    Put16(0x5A, 0x1636);
    Put32(0x68 - 4, IMAGE_SIZE);

    Image16(0, 0xAA55);
    Image16(0x48, 0x100);
    memcpy(Good + IMAGE_AT + 0x50, "12/29/20 10:30", 14);
    memcpy(Good + IMAGE_AT + 0x80, "113-RENOIR-037", 14);

    Image16(0x100, 40);
    memcpy(Good + IMAGE_AT + 0x104, "ATOM", 4);
    Image16(0x100 + 0x1E, 0x140);
    Image16(0x100 + 0x20, 0x200);

    Image16(0x140, 4 + 81 * 2);
    Image16(0x144 + 12 * 2, 0x300);
    Image16(0x300, 0x20);
    Good[IMAGE_AT + 0x302] = 1;
    Good[IMAGE_AT + 0x303] = 7;

    Image16(0x200, 4 + 30 * 2);
    Image16(0x204 + 22 * 2, 0x340);
    Image16(0x340, 0x80);
    Good[IMAGE_AT + 0x342] = 1;
    Good[IMAGE_AT + 0x343] = 4;
    Good[IMAGE_AT + 0x346] = 1;
    Image16(0x348, 0x310C);
    Image16(0x34A, 0x40);
    Image16(0x34C, 0x211E);
    Image16(0x354, 0x0008);
    memcpy(Good + IMAGE_AT + 0x380, Records, sizeof(Records));
}

static BOOL
Report(const void *Table, ULONG Size)
{
    FILE *Output = tmpfile();
    size_t Length;
    BOOL Result;

    HOST_CHECK(Output != NULL);
    Result = ReportVfct(Output, Table, Size);
    rewind(Output);
    Length = fread(Text, 1, sizeof(Text) - 1, Output);
    Text[Length] = 0;
    fclose(Output);
    return Result;
}

static BOOL
ReportExact(ULONG Size)
{
    UCHAR *Copy = malloc(Size ? Size : 1);
    BOOL Result;

    HOST_CHECK(Copy != NULL);
    memcpy(Copy, Good, Size);
    if (Size >= 8) memcpy(Copy + 4, &Size, 4);
    Result = Report(Copy, Size);
    free(Copy);
    return Result;
}

int
main(void)
{
    ULONG Index;
    ULONG Bit;

    BuildTable();
    HOST_CHECK(Report(Good, sizeof(Good)));
    HOST_CHECK(strstr(Text, "PCI 1002:1636 at 8:0.0") != NULL);
    HOST_CHECK(strstr(Text, "113-RENOIR-037") != NULL);
    HOST_CHECK(strstr(Text, "SetPixelClock                present, revision 1.7") != NULL);
    HOST_CHECK(strstr(Text, "Dig1TransmitterControl       absent") != NULL);
    HOST_CHECK(strstr(Text, "HDMI-A 1, encoder object 0x211E, device tag 0x0008, DDC 0x91, hot plug pin 3") != NULL);

    for (Index = 0; Index < sizeof(Good); Index++)
        ReportExact(Index);
    HOST_CHECK(!ReportExact(0x4C));
    HOST_CHECK(!ReportExact(IMAGE_AT + 0x40));

    for (Index = 0; Index < sizeof(Good); Index++)
    {
        for (Bit = 0; Bit < 8; Bit++)
        {
            Good[Index] ^= 1 << Bit;
            Report(Good, sizeof(Good));
            Good[Index] ^= 1 << Bit;
        }
    }

    Put32(0x64, 0xFFFFFFF0);
    HOST_CHECK(!Report(Good, sizeof(Good)));
    HOST_CHECK(strstr(Text, "damaged") != NULL);

    BuildTable();
    Image16(0x104, 0);
    HOST_CHECK(!Report(Good, sizeof(Good)));

    BuildTable();
    Image16(0x144 + 12 * 2, 0x3FF);
    HOST_CHECK(Report(Good, sizeof(Good)));
    HOST_CHECK(strstr(Text, "SetPixelClock                damaged") != NULL);
    return HOST_CHECK_DONE();
}
