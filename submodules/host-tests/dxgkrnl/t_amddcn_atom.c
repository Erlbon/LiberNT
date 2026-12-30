/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ATOM BIOS interpreter: results, register traffic, and a clean stop on damaged programs
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include <hostcheck.h>
#include "drivers/directx/amddcn/atom.c"

#define ROM_HEADER 0x50
#define COMMANDS 0x80
#define DATAS 0xC0
#define DATA_ONE 0xE0
#define PROGRAM 0x100
#define CALLEE 0x200
#define IMAGE_SIZE 0x300

#define W(Value) (UCHAR)(Value), (UCHAR)((Value) >> 8)
#define D(Value) W(Value), W((ULONG)(Value) >> 16)
#define END 91

static UCHAR Image[IMAGE_SIZE];
static ATOM_CONTEXT Atom;
static ULONG Registers[0x400];
static ULONG Waited, Writes, StuckRegister;

static ULONG ReadFake(PATOM_CONTEXT Context, ULONG Register)
{
    HOST_CHECK(Context == &Atom);
    if (Register >= RTL_NUMBER_OF(Registers))
        return MAXULONG;
    return Registers[Register];
}

static VOID WriteFake(PATOM_CONTEXT Context, ULONG Register, ULONG Value)
{
    HOST_CHECK(Context == &Atom);
    Writes++;
    if (Register < RTL_NUMBER_OF(Registers) && Register != StuckRegister)
        Registers[Register] = Value;
}

static VOID DelayFake(PATOM_CONTEXT Context, ULONG Microseconds)
{
    HOST_CHECK(Context == &Atom);
    Waited += Microseconds;
}

static VOID Put16(ULONG Offset, ULONG Value)
{
    Image[Offset] = (UCHAR)Value;
    Image[Offset + 1] = (UCHAR)(Value >> 8);
}

static VOID PutTable(ULONG Offset, UCHAR Workspace, UCHAR Parameters, const UCHAR *Code, ULONG Size)
{
    Put16(Offset, 6 + Size);
    Image[Offset + 2] = 1;
    Image[Offset + 3] = 6;
    Image[Offset + 4] = Workspace;
    Image[Offset + 5] = Parameters;
    RtlCopyMemory(Image + Offset + 6, Code, Size);
}

static VOID BuildImage(VOID)
{
    RtlZeroMemory(Image, sizeof(Image));
    RtlZeroMemory(Registers, sizeof(Registers));
    Put16(0, 0xAA55);
    Put16(0x48, ROM_HEADER);
    RtlCopyMemory(Image + ROM_HEADER + 4, "ATOM", 4);
    Put16(ROM_HEADER + 0x1E, COMMANDS);
    Put16(ROM_HEADER + 0x20, DATAS);
    Put16(COMMANDS, 4 + 4 * 2);
    Put16(COMMANDS + 4, PROGRAM);
    Put16(COMMANDS + 6, CALLEE);
    Put16(DATAS, 4 + 2 * 2);
    Put16(DATAS + 6, DATA_ONE);
    Put16(DATA_ONE, 12);
    Put16(DATA_ONE + 8, 0x5678);
    Put16(DATA_ONE + 10, 0x1234);
    Waited = 0;
    Writes = 0;
    StuckRegister = MAXULONG;
}

static BOOLEAN Start(VOID)
{
    if (!AtomInitialize(&Atom, Image, sizeof(Image)))
        return FALSE;
    Atom.ReadRegister = ReadFake;
    Atom.WriteRegister = WriteFake;
    Atom.Delay = DelayFake;
    return TRUE;
}

static BOOLEAN Run(const UCHAR *Code, ULONG Size, PULONG Parameters, ULONG Count)
{
    PutTable(PROGRAM, 4, 4, Code, Size);
    HOST_CHECK(Start());
    return AtomExecute(&Atom, 0, Parameters, Count);
}

#define RUN(Parameters, ...) \
    ({ static const UCHAR Code_[] = { __VA_ARGS__ }; Run(Code_, sizeof(Code_), Parameters, RTL_NUMBER_OF(Parameters)); })

/* Attribute: source space in bits 2:0, source lane in 5:3, target lane choice in 7:6 */
#define IMM_DWORD 0x05
#define IMM_BYTE(Target) (0x25 | ((Target) << 6))
#define PS_DWORD 0x01

static VOID TestValues(VOID)
{
    ULONG P[4] = { 0x11223344, 0, 0, 0 };

    BuildImage();
    HOST_CHECK(RUN(P, 2, IMM_BYTE(2), 0, 0xAB, END));
    HOST_CHECK((P[0]) == 0x11AB3344);

    /* Middle word lane from the source, high word lane in the target */
    P[0] = 0x11223344;
    P[1] = 0;
    HOST_CHECK(RUN(P, 2, 0x01 | (2 << 3) | (2 << 6), 1, 0, END));
    HOST_CHECK((P[1]) == 0x22330000);

    /* Clear and shift take their target lane straight from the attribute */
    P[0] = 0x11223344;
    HOST_CHECK(RUN(P, 85, 5 << 3, 0, 20, 4 << 3, 0, 4, END));
    HOST_CHECK((P[0]) == 0x11220040);

    /* Shift by operand works on the whole dword before the lane is taken */
    P[0] = 0x00001200;
    HOST_CHECK(RUN(P, 116, IMM_BYTE(0), 0, 8, END));
    HOST_CHECK((P[0]) == 0x00001212);

    P[0] = 0xF0F0F0F0;
    HOST_CHECK(RUN(P, 93, IMM_DWORD, 0, D(0x0000FFFF), D(0x12340000), END));
    HOST_CHECK((P[0]) == 0x1234F0F0);

    /* 64-bit multiply then divide gives the value back through the workspace specials */
    P[0] = 0x80000001;
    P[1] = 0;
    P[2] = 0;
    HOST_CHECK(RUN(P, 123, IMM_DWORD, 0, D(1000), 2, 0x02, 1, 0x40, 125, IMM_DWORD, 1, D(1000), 2, 0x02, 2, 0x40, END));
    HOST_CHECK((P[1]) == 0x000003E8);
    HOST_CHECK((P[2]) == 0x80000001);

    P[0] = 7;
    HOST_CHECK(RUN(P, 38, IMM_DWORD, 0, D(0), 2, 0x02, 0, 0x40, END));
    HOST_CHECK((P[0]) == 0);

    P[0] = 0;
    HOST_CHECK(RUN(P, 102, 1, 2, 0x04, 0, W(8), END));
    HOST_CHECK((P[0]) == 0x12345678);
}

static VOID TestRegistersAndFlow(VOID)
{
    static const UCHAR Callee[] = { 44, IMM_DWORD, 0, D(5), END };
    ULONG P[4] = { 0, 3, 0, 0 };

    BuildImage();
    HOST_CHECK(RUN(P, 55, W(0), 58, W(0x100), 1, IMM_DWORD, W(0x23), D(0xCAFE0001), 81, 50, 80, 2, END));
    HOST_CHECK((Registers[0x123]) == 0xCAFE0001);
    HOST_CHECK((Waited) == 2050);
    HOST_CHECK((Writes) == 1);

    HOST_CHECK(RUN(P, 1, IMM_DWORD, W(0), D(0x40), END));
    HOST_CHECK((Registers[0]) == 0x100);

    /* Counts P[1] down to zero, adding one to P[2] each time round (loop start is code offset 6) */
    HOST_CHECK(RUN(P, 50, IMM_DWORD, 1, D(1), 44, IMM_DWORD, 2, D(1), 61, IMM_DWORD, 1, D(0), 73, W(6), END));
    HOST_CHECK((P[1]) == 0);
    HOST_CHECK((P[2]) == 3);

    P[0] = 2;
    HOST_CHECK(RUN(P, 66, 0x21, 0, 0x63, 1, W(20), 0x63, 2, W(28), W(0x5A5A), END, END,
                   2, IMM_DWORD, 3, D(0x77), END));
    HOST_CHECK((P[3]) == 0);
    P[0] = 9;
    HOST_CHECK(RUN(P, 66, 0x21, 0, 0x63, 9, W(17), W(0x5A5A), END, END, 2, IMM_DWORD, 3, D(0x77), END) == TRUE);
    HOST_CHECK((P[3]) == 0x77);

    /* The callee sees the parameters behind the caller's own four bytes */
    PutTable(CALLEE, 0, 0, Callee, sizeof(Callee));
    P[0] = 1;
    P[1] = 1;
    HOST_CHECK(RUN(P, 82, 1, 82, 3, END));
    HOST_CHECK((P[0]) == 1);
    HOST_CHECK((P[1]) == 6);
}

static VOID TestStops(VOID)
{
    static const UCHAR Recursive[] = { 82, 1, END };
    ULONG P[2] = { 0, 0 };
    ULONG Index;
    ULONG Size;

    BuildImage();
    HOST_CHECK(!RUN(P, 67, W(6)));
    HOST_CHECK(!RUN(P, 80, 255, 67, W(6)));
    HOST_CHECK(Waited <= 5000000);
    HOST_CHECK(!RUN(P, 0));
    HOST_CHECK(!RUN(P, 83, 0, END));
    HOST_CHECK(!RUN(P, 255));
    HOST_CHECK(!RUN(P, 90));
    HOST_CHECK(!RUN(P, 2, IMM_DWORD, 2, D(1), END));
    HOST_CHECK(!RUN(P, 3, IMM_DWORD, 4, D(1), END));
    HOST_CHECK(!RUN(P, 67, W(0x5000)));
    HOST_CHECK(!RUN(P, 67, W(0)));
    HOST_CHECK(!RUN(P, 122, W(0xFFFF), END));

    PutTable(CALLEE, 0, 0, Recursive, sizeof(Recursive));
    HOST_CHECK(!RUN(P, 82, 1, END));
    HOST_CHECK((Atom.Depth) == 0);

    /* After a failure nothing more may reach the card */
    Writes = 0;
    HOST_CHECK(!RUN(P, 1, IMM_DWORD, W(5), D(1), 2, IMM_DWORD, 9, D(1), 1, IMM_DWORD, W(6), D(1), END));
    HOST_CHECK((Writes) == 1);

    HOST_CHECK(!AtomExecute(&Atom, 2, P, 2));
    HOST_CHECK(!AtomExecute(&Atom, 4, P, 2));
    HOST_CHECK((AtomGetDataTable(&Atom, 1, &Size)) == DATA_ONE);
    HOST_CHECK((Size) == 12);
    HOST_CHECK((AtomGetDataTable(&Atom, 2, &Size)) == 0);

    /* Every cut-off image and every single damaged byte ends without leaving the image */
    BuildImage();
    PutTable(CALLEE, 0, 0, Recursive, sizeof(Recursive));
    RUN(P, 102, 1, 2, 0x04, 0, W(8), 66, 0x21, 0, 0x63, 9, W(6), W(0x5A5A), 82, 1, END);
    for (Size = 0; Size < sizeof(Image); Size += 7)
    {
        PUCHAR Cut = malloc(Size + !Size);

        RtlCopyMemory(Cut, Image, Size);
        if (AtomInitialize(&Atom, Cut, Size))
        {
            Atom.ReadRegister = ReadFake;
            Atom.WriteRegister = WriteFake;
            Atom.Delay = DelayFake;
            AtomExecute(&Atom, 0, P, 2);
            HOST_CHECK((Atom.WorkspaceUsed) == 0);
        }
        free(Cut);
    }
    for (Index = 0; Index < sizeof(Image); Index++)
    {
        UCHAR Old = Image[Index];

        Image[Index] = Old ^ 0xFF;
        if (Start())
        {
            AtomExecute(&Atom, 0, P, 2);
            HOST_CHECK((Atom.Depth) == 0);
        }
        Image[Index] = Old;
    }
}

int main(void)
{
    TestValues();
    TestRegistersAndFlow();
    TestStops();
    return HOST_CHECK_DONE();
}
