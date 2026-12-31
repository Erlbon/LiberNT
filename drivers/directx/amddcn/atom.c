/*
 * PROJECT:     LiberNT AMD display miniport
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Runs the command tables of an ATOM video BIOS
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include "atom.h"

#define ATOM_ROM_HEADER_POINTER 0x48
#define ATOM_ROM_COMMAND_TABLE 0x1E
#define ATOM_ROM_DATA_TABLE 0x20
#define ATOM_TABLE_HEADER_SIZE 4
#define ATOM_COMMAND_WORKSPACE 4
#define ATOM_COMMAND_PARAMETERS 5
#define ATOM_COMMAND_CODE 6
#define ATOM_COMMAND_PARAMETERS_MASK 0x7F

#define ATOM_MAX_OPERATIONS 2000000
#define ATOM_MAX_DELAY 5000000

#define ATOM_CASE 0x63
#define ATOM_CASE_END 0x5A5A
#define ATOM_DATA_BLOCK_SELF 255

typedef enum _ATOM_SPACE
{
    SpaceRegister,
    SpaceParameter,
    SpaceWorkspace,
    SpaceFrameBuffer,
    SpaceData,
    SpaceImmediate,
    SpacePll,
    SpaceMemoryController,
} ATOM_SPACE;

typedef enum _ATOM_SPECIAL
{
    SpecialQuotient = 0x40,
    SpecialRemainder,
    SpecialDataBlock,
    SpecialShift,
    SpecialOrMask,
    SpecialAndMask,
    SpecialFrameBufferWindow,
    SpecialAttributes,
    SpecialRegisterBlock,
} ATOM_SPECIAL;

typedef enum _ATOM_OPERATION
{
    OpNone,
    OpMove,
    OpAnd,
    OpOr,
    OpShiftLeftBy,
    OpShiftRightBy,
    OpMultiply,
    OpDivide,
    OpAdd,
    OpSubtract,
    OpSetPort,
    OpSetRegisterBlock,
    OpSetFrameBufferWindow,
    OpCompare,
    OpSwitch,
    OpJump,
    OpTest,
    OpDelay,
    OpCall,
    OpClear,
    OpNothing,
    OpEnd,
    OpMask,
    OpSkipByte,
    OpSetDataBlock,
    OpXor,
    OpShiftLeft,
    OpShiftRight,
    OpSkipData,
    OpMultiply64,
    OpDivide64,
} ATOM_OPERATION;

typedef enum _ATOM_CONDITION
{
    ConditionAlways,
    ConditionEqual,
    ConditionBelow,
    ConditionAbove,
    ConditionBelowOrEqual,
    ConditionAboveOrEqual,
    ConditionNotEqual,
} ATOM_CONDITION;

typedef struct _ATOM_OPERAND
{
    UCHAR Space;
    UCHAR Lane;
    ULONG Index;
} ATOM_OPERAND, *PATOM_OPERAND;

typedef struct _ATOM_FRAME
{
    PATOM_CONTEXT Context;
    ULONG Start;
    ULONG End;
    ULONG Position;
    PULONG Parameters;
    ULONG ParameterCount;
    ULONG ParameterShift;
    PULONG Workspace;
    ULONG WorkspaceCount;
} ATOM_FRAME, *PATOM_FRAME;

typedef struct _ATOM_RANGE
{
    UCHAR First;
    UCHAR Last;
    UCHAR Operation;
    UCHAR Argument;
} ATOM_RANGE;

/* Each range counts Argument up from its first value: operand space, condition, port or delay unit */
static const ATOM_RANGE AtomOperations[] =
{
    { 1, 6, OpMove, SpaceRegister },
    { 7, 12, OpAnd, SpaceRegister },
    { 13, 18, OpOr, SpaceRegister },
    { 19, 24, OpShiftLeftBy, SpaceRegister },
    { 25, 30, OpShiftRightBy, SpaceRegister },
    { 31, 36, OpMultiply, SpaceRegister },
    { 37, 42, OpDivide, SpaceRegister },
    { 43, 48, OpAdd, SpaceRegister },
    { 49, 54, OpSubtract, SpaceRegister },
    { 55, 57, OpSetPort, 0 },
    { 58, 58, OpSetRegisterBlock, 0 },
    { 59, 59, OpSetFrameBufferWindow, 0 },
    { 60, 65, OpCompare, SpaceRegister },
    { 66, 66, OpSwitch, 0 },
    { 67, 73, OpJump, ConditionAlways },
    { 74, 79, OpTest, SpaceRegister },
    { 80, 81, OpDelay, 0 },
    { 82, 82, OpCall, 0 },
    { 84, 89, OpClear, SpaceRegister },
    { 90, 90, OpNothing, 0 },
    { 91, 91, OpEnd, 0 },
    { 92, 97, OpMask, SpaceRegister },
    { 98, 98, OpSkipByte, 0 },
    { 99, 99, OpNothing, 0 },
    { 102, 102, OpSetDataBlock, 0 },
    { 103, 108, OpXor, SpaceRegister },
    { 109, 114, OpShiftLeft, SpaceRegister },
    { 115, 120, OpShiftRight, SpaceRegister },
    { 121, 121, OpSkipByte, 0 },
    { 122, 122, OpSkipData, 0 },
    { 123, 124, OpMultiply64, SpaceParameter },
    { 125, 126, OpDivide64, SpaceParameter },
};

/* Lane of a value inside its dword: all, low, middle and high word, then the four bytes */
static const ULONG AtomLaneMask[8] =
{
    0xFFFFFFFF, 0x0000FFFF, 0x00FFFF00, 0xFFFF0000, 0x000000FF, 0x0000FF00, 0x00FF0000, 0xFF000000
};
static const UCHAR AtomLaneShift[8] = { 0, 0, 8, 16, 0, 8, 16, 24 };
static const UCHAR AtomLaneBytes[8] = { 4, 2, 2, 2, 1, 1, 1, 1 };

static
VOID
AtomFail(
    _Inout_ PATOM_CONTEXT Context)
{
    Context->Failed = TRUE;
}

static
ULONG
AtomImage(
    _Inout_ PATOM_CONTEXT Context,
    _In_ ULONG Offset,
    _In_ ULONG Bytes)
{
    ULONG Value = 0;
    ULONG Index;

    ASSERT(Bytes <= sizeof(ULONG));
    if (Offset > Context->ImageSize || Bytes > Context->ImageSize - Offset)
    {
        AtomFail(Context);
        return 0;
    }

    for (Index = 0; Index < Bytes; Index++)
        Value |= (ULONG)Context->Image[Offset + Index] << (Index * 8);
    return Value;
}

static
ULONG
AtomFetch(
    _Inout_ PATOM_FRAME Frame,
    _In_ ULONG Bytes)
{
    ULONG Offset = Frame->Position;

    if (Offset < Frame->Start + ATOM_COMMAND_CODE || Offset > Frame->End || Bytes > Frame->End - Offset)
    {
        AtomFail(Frame->Context);
        return 0;
    }

    Frame->Position += Bytes;
    return AtomImage(Frame->Context, Offset, Bytes);
}

static
ATOM_OPERAND
AtomDecode(
    _Inout_ PATOM_FRAME Frame,
    _In_ UCHAR Space,
    _In_ UCHAR Lane)
{
    ATOM_OPERAND Operand;

    Operand.Space = Space;
    Operand.Lane = Lane;
    switch (Space)
    {
        case SpaceRegister:
        case SpaceData:
            Operand.Index = AtomFetch(Frame, 2);
            break;
        case SpaceImmediate:
            Operand.Index = AtomFetch(Frame, AtomLaneBytes[Lane]);
            break;
        default:
            Operand.Index = AtomFetch(Frame, 1);
            break;
    }

    return Operand;
}

static
ATOM_OPERAND
AtomDecodeSource(
    _Inout_ PATOM_FRAME Frame,
    _In_ UCHAR Attribute)
{
    return AtomDecode(Frame, Attribute & 7, (Attribute >> 3) & 7);
}

static
ATOM_OPERAND
AtomDecodeTarget(
    _Inout_ PATOM_FRAME Frame,
    _In_ UCHAR Space,
    _In_ UCHAR Attribute)
{
    UCHAR Bytes = AtomLaneBytes[(Attribute >> 3) & 7];
    UCHAR Select = (Attribute >> 6) & 3;
    UCHAR Lane;

    if (Bytes == 4)
        Lane = 0;
    else if (Bytes == 2)
        Lane = Select == 3 ? 0 : 1 + Select;
    else
        Lane = 4 + Select;
    return AtomDecode(Frame, Space, Lane);
}

static
ATOM_OPERAND
AtomDecodeTargetInPlace(
    _Inout_ PATOM_FRAME Frame,
    _In_ UCHAR Space,
    _In_ UCHAR Attribute)
{
    return AtomDecode(Frame, Space, (Attribute >> 3) & 7);
}

static
ULONG
AtomReadWorkspace(
    _In_ PATOM_FRAME Frame,
    _In_ ULONG Index)
{
    PATOM_CONTEXT Context = Frame->Context;

    switch (Index)
    {
        case SpecialQuotient: return Context->Quotient;
        case SpecialRemainder: return Context->Remainder;
        case SpecialDataBlock: return Context->DataBlock;
        case SpecialShift: return Context->Shift;
        case SpecialOrMask: return 1UL << (Context->Shift & 31);
        case SpecialAndMask: return ~(1UL << (Context->Shift & 31));
        case SpecialFrameBufferWindow: return Context->FrameBufferWindow;
        case SpecialAttributes: return Context->Attributes;
        case SpecialRegisterBlock: return Context->RegisterBlock;
    }

    if (Index < Frame->WorkspaceCount)
        return Frame->Workspace[Index];
    AtomFail(Context);
    return 0;
}

static
VOID
AtomWriteWorkspace(
    _Inout_ PATOM_FRAME Frame,
    _In_ ULONG Index,
    _In_ ULONG Value)
{
    PATOM_CONTEXT Context = Frame->Context;

    switch (Index)
    {
        case SpecialQuotient: Context->Quotient = Value; return;
        case SpecialRemainder: Context->Remainder = Value; return;
        case SpecialDataBlock: Context->DataBlock = Value; return;
        case SpecialShift: Context->Shift = Value; return;
        case SpecialOrMask:
        case SpecialAndMask: return;
        case SpecialFrameBufferWindow: Context->FrameBufferWindow = Value; return;
        case SpecialAttributes: Context->Attributes = Value; return;
        case SpecialRegisterBlock: Context->RegisterBlock = Value; return;
    }

    if (Index < Frame->WorkspaceCount)
        Frame->Workspace[Index] = Value;
    else
        AtomFail(Context);
}

static
ULONG
AtomLoadWhole(
    _Inout_ PATOM_FRAME Frame,
    _In_ const ATOM_OPERAND *Operand)
{
    PATOM_CONTEXT Context = Frame->Context;

    if (Context->Failed)
        return 0;

    switch (Operand->Space)
    {
        case SpaceRegister:
            return Context->ReadRegister(Context, Context->RegisterBlock + Operand->Index);
        case SpaceParameter:
            if (Operand->Index < Frame->ParameterCount)
                return Frame->Parameters[Operand->Index];
            break;
        case SpaceWorkspace:
            return AtomReadWorkspace(Frame, Operand->Index);
        case SpaceData:
            return AtomImage(Context, Context->DataBlock + Operand->Index, sizeof(ULONG));
    }

    AtomFail(Context);
    return 0;
}

static
ULONG
AtomLane(
    _In_ ULONG Whole,
    _In_ UCHAR Lane)
{
    return (Whole & AtomLaneMask[Lane]) >> AtomLaneShift[Lane];
}

static
ULONG
AtomLoad(
    _Inout_ PATOM_FRAME Frame,
    _In_ const ATOM_OPERAND *Operand)
{
    if (Operand->Space == SpaceImmediate)
        return Operand->Index;
    return AtomLane(AtomLoadWhole(Frame, Operand), Operand->Lane);
}

static
VOID
AtomStore(
    _Inout_ PATOM_FRAME Frame,
    _In_ const ATOM_OPERAND *Operand,
    _In_ ULONG Whole,
    _In_ ULONG Value)
{
    PATOM_CONTEXT Context = Frame->Context;
    ULONG Mask = AtomLaneMask[Operand->Lane];
    ULONG Register;

    if (Context->Failed)
        return;

    Value = (Whole & ~Mask) | ((Value << AtomLaneShift[Operand->Lane]) & Mask);
    switch (Operand->Space)
    {
        case SpaceRegister:
            /* Register 0 is the index register and takes a byte address */
            Register = Context->RegisterBlock + Operand->Index;
            Context->WriteRegister(Context, Register, Register == 0 ? Value << 2 : Value);
            return;
        case SpaceParameter:
            if (Operand->Index < Frame->ParameterCount)
            {
                Frame->Parameters[Operand->Index] = Value;
                return;
            }
            break;
        case SpaceWorkspace:
            AtomWriteWorkspace(Frame, Operand->Index, Value);
            return;
    }

    AtomFail(Context);
}

static
ULONG
AtomShift(
    _In_ ULONG Value,
    _In_ ULONG Count,
    _In_ BOOLEAN Left)
{
    if (Count >= 32)
        return 0;
    return Left ? Value << Count : Value >> Count;
}

static
VOID
AtomJump(
    _Inout_ PATOM_FRAME Frame,
    _In_ UCHAR Condition)
{
    PATOM_CONTEXT Context = Frame->Context;
    ULONG Target = AtomFetch(Frame, 2);
    BOOLEAN Taken = FALSE;

    switch (Condition)
    {
        case ConditionAlways: Taken = TRUE; break;
        case ConditionEqual: Taken = Context->Equal; break;
        case ConditionBelow: Taken = !Context->Above && !Context->Equal; break;
        case ConditionAbove: Taken = Context->Above; break;
        case ConditionBelowOrEqual: Taken = !Context->Above; break;
        case ConditionAboveOrEqual: Taken = Context->Above || Context->Equal; break;
        case ConditionNotEqual: Taken = !Context->Equal; break;
    }

    if (Taken)
        Frame->Position = Frame->Start + Target;
}

static
VOID
AtomSwitch(
    _Inout_ PATOM_FRAME Frame)
{
    UCHAR Attribute = (UCHAR)AtomFetch(Frame, 1);
    ATOM_OPERAND Source = AtomDecodeSource(Frame, Attribute);
    ULONG Value = AtomLoad(Frame, &Source);
    ULONG Case;
    ULONG Target;

    while (!Frame->Context->Failed)
    {
        if (AtomImage(Frame->Context, Frame->Position, 2) == ATOM_CASE_END)
        {
            AtomFetch(Frame, 2);
            return;
        }
        if (AtomFetch(Frame, 1) != ATOM_CASE)
        {
            AtomFail(Frame->Context);
            return;
        }

        Case = AtomFetch(Frame, AtomLaneBytes[(Attribute >> 3) & 7]);
        Target = AtomFetch(Frame, 2);
        if (Case == Value)
        {
            Frame->Position = Frame->Start + Target;
            return;
        }
    }
}

static
VOID
AtomWait(
    _Inout_ PATOM_CONTEXT Context,
    _In_ ULONG Microseconds)
{
    if (Microseconds > Context->DelayLeft)
    {
        AtomFail(Context);
        return;
    }

    Context->DelayLeft -= Microseconds;
    if (!Context->Failed && Microseconds != 0)
        Context->Delay(Context, Microseconds);
}

static
VOID
AtomArithmetic(
    _Inout_ PATOM_FRAME Frame,
    _In_ UCHAR Operation,
    _In_ UCHAR Space)
{
    PATOM_CONTEXT Context = Frame->Context;
    UCHAR Attribute = (UCHAR)AtomFetch(Frame, 1);
    ATOM_OPERAND Target;
    ATOM_OPERAND Source;
    ULONGLONG Wide;
    ULONG Whole = 0;
    ULONG Left;
    ULONG Right;
    ULONG Mask;

    if (Operation == OpClear || Operation == OpShiftLeftBy || Operation == OpShiftRightBy)
    {
        Target = AtomDecodeTargetInPlace(Frame, Space, Attribute);
        Whole = AtomLoadWhole(Frame, &Target);
        Left = 0;
        if (Operation != OpClear)
            Left = AtomShift(AtomLane(Whole, Target.Lane), AtomFetch(Frame, 1), Operation == OpShiftLeftBy);
        AtomStore(Frame, &Target, Whole, Left);
        return;
    }

    Target = AtomDecodeTarget(Frame, Space, Attribute);
    if (Operation != OpMove || AtomLaneMask[Target.Lane] != MAXULONG)
        Whole = AtomLoadWhole(Frame, &Target);
    Left = AtomLane(Whole, Target.Lane);
    Mask = Operation == OpMask ? AtomFetch(Frame, AtomLaneBytes[(Attribute >> 3) & 7]) : 0;
    Source = AtomDecodeSource(Frame, Attribute);
    Right = AtomLoad(Frame, &Source);

    switch (Operation)
    {
        case OpMove: AtomStore(Frame, &Target, Whole, Right); break;
        case OpAnd: AtomStore(Frame, &Target, Whole, Left & Right); break;
        case OpOr: AtomStore(Frame, &Target, Whole, Left | Right); break;
        case OpXor: AtomStore(Frame, &Target, Whole, Left ^ Right); break;
        case OpAdd: AtomStore(Frame, &Target, Whole, Left + Right); break;
        case OpSubtract: AtomStore(Frame, &Target, Whole, Left - Right); break;
        case OpMask: AtomStore(Frame, &Target, Whole, (Left & Mask) | Right); break;
        case OpShiftLeft:
        case OpShiftRight:
            /* These shift the whole dword and keep only the lane of the result */
            AtomStore(Frame, &Target, Whole,
                      AtomLane(AtomShift(Whole, Right & 0xFF, Operation == OpShiftLeft), Target.Lane));
            break;
        case OpCompare:
            Context->Equal = Left == Right;
            Context->Above = Left > Right;
            break;
        case OpTest:
            Context->Equal = (Left & Right) == 0;
            break;
        case OpMultiply:
            Context->Quotient = Left * Right;
            break;
        case OpDivide:
            Context->Quotient = Right != 0 ? Left / Right : 0;
            Context->Remainder = Right != 0 ? Left % Right : 0;
            break;
        case OpMultiply64:
            Wide = (ULONGLONG)Left * Right;
            Context->Quotient = (ULONG)Wide;
            Context->Remainder = (ULONG)(Wide >> 32);
            break;
        case OpDivide64:
            Wide = Right != 0 ? (((ULONGLONG)Context->Remainder << 32) | Left) / Right : 0;
            Context->Quotient = (ULONG)Wide;
            Context->Remainder = (ULONG)(Wide >> 32);
            break;
        default:
            AtomFail(Context);
            break;
    }
}

static
VOID
AtomRunTable(
    _Inout_ PATOM_CONTEXT Context,
    _In_ ULONG Command,
    _Inout_updates_(ParameterCount) PULONG Parameters,
    _In_ ULONG ParameterCount);

static
BOOLEAN
AtomStep(
    _Inout_ PATOM_FRAME Frame)
{
    PATOM_CONTEXT Context = Frame->Context;
    ATOM_OPERAND Source;
    UCHAR Operation = OpNone;
    UCHAR Argument = 0;
    UCHAR Code;
    ULONG Index;
    ULONG Value;

    if (Context->OperationsLeft == 0)
    {
        AtomFail(Context);
        return FALSE;
    }
    Context->OperationsLeft--;

    Code = (UCHAR)AtomFetch(Frame, 1);
    for (Index = 0; Index < RTL_NUMBER_OF(AtomOperations); Index++)
    {
        if (Code >= AtomOperations[Index].First && Code <= AtomOperations[Index].Last)
        {
            Operation = AtomOperations[Index].Operation;
            Argument = AtomOperations[Index].Argument + Code - AtomOperations[Index].First;
            break;
        }
    }

    switch (Operation)
    {
        case OpNone:
            AtomFail(Context);
            break;
        case OpEnd:
            return FALSE;
        case OpNothing:
            break;
        case OpSkipByte:
            AtomFetch(Frame, 1);
            break;
        case OpSkipData:
            Value = AtomFetch(Frame, 2);
            if (Value > Frame->End - Frame->Position)
                AtomFail(Context);
            else
                Frame->Position += Value;
            break;
        case OpSetPort:
            /* TODO: indirect, PCI and system I/O ports; only plain registers are supported */
            if (Argument != 0 || AtomFetch(Frame, 2) != 0)
                AtomFail(Context);
            break;
        case OpSetRegisterBlock:
            Context->RegisterBlock = AtomFetch(Frame, 2);
            break;
        case OpSetFrameBufferWindow:
            Source = AtomDecodeSource(Frame, (UCHAR)AtomFetch(Frame, 1));
            Context->FrameBufferWindow = AtomLoad(Frame, &Source);
            break;
        case OpSetDataBlock:
            Value = AtomFetch(Frame, 1);
            if (Value == 0)
                Context->DataBlock = 0;
            else if (Value == ATOM_DATA_BLOCK_SELF)
                Context->DataBlock = Frame->Start;
            else
                Context->DataBlock = AtomImage(Context, Context->DataTable + ATOM_TABLE_HEADER_SIZE + Value * 2, 2);
            break;
        case OpSwitch:
            AtomSwitch(Frame);
            break;
        case OpJump:
            AtomJump(Frame, Argument);
            break;
        case OpDelay:
            AtomWait(Context, AtomFetch(Frame, 1) * (Argument == 0 ? 1000 : 1));
            break;
        case OpCall:
            Value = AtomFetch(Frame, 1);
            if (Context->Failed || AtomImage(Context, Context->CommandTable + ATOM_TABLE_HEADER_SIZE + Value * 2, 2) == 0)
                break;
            if (Frame->ParameterShift > Frame->ParameterCount)
                AtomFail(Context);
            else
                AtomRunTable(Context, Value, Frame->Parameters + Frame->ParameterShift,
                             Frame->ParameterCount - Frame->ParameterShift);
            break;
        default:
            AtomArithmetic(Frame, Operation, Argument);
            break;
    }

    return !Context->Failed;
}

static
VOID
AtomRunTable(
    _Inout_ PATOM_CONTEXT Context,
    _In_ ULONG Command,
    _Inout_updates_(ParameterCount) PULONG Parameters,
    _In_ ULONG ParameterCount)
{
    ATOM_FRAME Frame;
    ULONG Size;

    Frame.Context = Context;
    Frame.Start = AtomImage(Context, Context->CommandTable + ATOM_TABLE_HEADER_SIZE + Command * 2, 2);
    Size = AtomImage(Context, Frame.Start, 2);
    Frame.WorkspaceCount = AtomImage(Context, Frame.Start + ATOM_COMMAND_WORKSPACE, 1);
    Frame.ParameterShift = (AtomImage(Context, Frame.Start + ATOM_COMMAND_PARAMETERS, 1) &
                            ATOM_COMMAND_PARAMETERS_MASK) / sizeof(ULONG);
    if (Context->Failed || Frame.Start == 0 || Size <= ATOM_COMMAND_CODE || Size > Context->ImageSize - Frame.Start ||
        Context->Depth == ATOM_MAX_DEPTH || Frame.WorkspaceCount > ATOM_WORKSPACE_DWORDS - Context->WorkspaceUsed)
    {
        AtomFail(Context);
        return;
    }

    Frame.End = Frame.Start + Size;
    Frame.Position = Frame.Start + ATOM_COMMAND_CODE;
    Frame.Parameters = Parameters;
    Frame.ParameterCount = ParameterCount;
    Frame.Workspace = Context->Workspace + Context->WorkspaceUsed;
    RtlZeroMemory(Frame.Workspace, Frame.WorkspaceCount * sizeof(ULONG));

    Context->Depth++;
    Context->WorkspaceUsed += Frame.WorkspaceCount;
    while (AtomStep(&Frame));
    Context->WorkspaceUsed -= Frame.WorkspaceCount;
    Context->Depth--;
}

BOOLEAN
AtomInitialize(
    _Out_ PATOM_CONTEXT Context,
    _In_reads_bytes_(ImageSize) const UCHAR *Image,
    _In_ ULONG ImageSize)
{
    ULONG Header;

    RtlZeroMemory(Context, sizeof(*Context));
    Context->Image = Image;
    Context->ImageSize = ImageSize;
    if (AtomImage(Context, 0, 2) != 0xAA55)
        return FALSE;

    Header = AtomImage(Context, ATOM_ROM_HEADER_POINTER, 2);
    if (AtomImage(Context, Header + 4, 4) != 0x4D4F5441)
        return FALSE;

    Context->CommandTable = AtomImage(Context, Header + ATOM_ROM_COMMAND_TABLE, 2);
    Context->DataTable = AtomImage(Context, Header + ATOM_ROM_DATA_TABLE, 2);
    return !Context->Failed && Context->CommandTable != 0 && Context->DataTable != 0;
}

static
ULONG
AtomFindTable(
    _In_ PATOM_CONTEXT Context,
    _In_ ULONG List,
    _In_ ULONG Index,
    _Out_ PULONG Size)
{
    ULONG Table;

    *Size = 0;
    Context->Failed = FALSE;
    if (ATOM_TABLE_HEADER_SIZE + (Index + 1) * 2 > AtomImage(Context, List, 2))
        return 0;

    Table = AtomImage(Context, List + ATOM_TABLE_HEADER_SIZE + Index * 2, 2);
    *Size = AtomImage(Context, Table, 2);
    if (Context->Failed || Table == 0 || *Size < ATOM_TABLE_HEADER_SIZE || *Size > Context->ImageSize - Table)
    {
        *Size = 0;
        return 0;
    }

    return Table;
}

BOOLEAN
AtomGetCommandRevision(
    _In_ PATOM_CONTEXT Context,
    _In_ ULONG Command,
    _Out_ PUCHAR Format,
    _Out_ PUCHAR Content)
{
    ULONG Size;
    ULONG Table = AtomFindTable(Context, Context->CommandTable, Command, &Size);

    *Format = 0;
    *Content = 0;
    if (Table == 0)
        return FALSE;

    *Format = Context->Image[Table + 2];
    *Content = Context->Image[Table + 3];
    return TRUE;
}

ULONG
AtomGetDataTable(
    _In_ PATOM_CONTEXT Context,
    _In_ ULONG Index,
    _Out_ PULONG Size)
{
    return AtomFindTable(Context, Context->DataTable, Index, Size);
}

BOOLEAN
AtomExecute(
    _Inout_ PATOM_CONTEXT Context,
    _In_ ULONG Command,
    _Inout_updates_(ParameterCount) PULONG Parameters,
    _In_ ULONG ParameterCount)
{
    ULONG Size;

    ASSERT(Context->Depth == 0);
    ASSERT(Context->WorkspaceUsed == 0);
    ASSERT(Context->ReadRegister != NULL);
    ASSERT(Context->WriteRegister != NULL);
    ASSERT(Context->Delay != NULL);

    if (AtomFindTable(Context, Context->CommandTable, Command, &Size) == 0)
        return FALSE;

    Context->OperationsLeft = ATOM_MAX_OPERATIONS;
    Context->DelayLeft = ATOM_MAX_DELAY;
    Context->DataBlock = 0;
    Context->RegisterBlock = 0;
    Context->FrameBufferWindow = 0;
    Context->Quotient = 0;
    Context->Remainder = 0;
    AtomRunTable(Context, Command, Parameters, ParameterCount);

    ASSERT(Context->Depth == 0);
    ASSERT(Context->WorkspaceUsed == 0);
    return !Context->Failed;
}
