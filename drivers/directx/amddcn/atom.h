/*
 * PROJECT:     LiberNT AMD display miniport
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Runs the command tables of an ATOM video BIOS
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define ATOM_MAX_DEPTH 8
#define ATOM_WORKSPACE_DWORDS 1024

typedef enum _ATOM_COMMAND
{
    AtomDigEncoderControl = 4,
    AtomSetPixelClock = 12,
    AtomEnableDispPowerGating = 13,
    AtomDig1TransmitterControl = 76,
} ATOM_COMMAND;

typedef struct _ATOM_CONTEXT ATOM_CONTEXT, *PATOM_CONTEXT;

typedef ULONG ATOM_READ_REGISTER(_In_ PATOM_CONTEXT Context, _In_ ULONG Register);
typedef VOID ATOM_WRITE_REGISTER(_In_ PATOM_CONTEXT Context, _In_ ULONG Register, _In_ ULONG Value);
typedef VOID ATOM_DELAY(_In_ PATOM_CONTEXT Context, _In_ ULONG Microseconds);

struct _ATOM_CONTEXT
{
    const UCHAR *Image;
    ULONG ImageSize;
    ULONG CommandTable;
    ULONG DataTable;
    ATOM_READ_REGISTER *ReadRegister;
    ATOM_WRITE_REGISTER *WriteRegister;
    ATOM_DELAY *Delay;
    PVOID Owner;

    BOOLEAN Failed;
    BOOLEAN Equal;
    BOOLEAN Above;
    ULONG Depth;
    ULONG OperationsLeft;
    ULONG DelayLeft;
    ULONG WorkspaceUsed;
    ULONG DataBlock;
    ULONG RegisterBlock;
    ULONG FrameBufferWindow;
    ULONG Attributes;
    ULONG Shift;
    ULONG Quotient;
    ULONG Remainder;
    ULONG Workspace[ATOM_WORKSPACE_DWORDS];
};

BOOLEAN
AtomInitialize(
    _Out_ PATOM_CONTEXT Context,
    _In_reads_bytes_(ImageSize) const UCHAR *Image,
    _In_ ULONG ImageSize);

BOOLEAN
AtomGetCommandRevision(
    _In_ PATOM_CONTEXT Context,
    _In_ ULONG Command,
    _Out_ PUCHAR Format,
    _Out_ PUCHAR Content);

ULONG
AtomGetDataTable(
    _In_ PATOM_CONTEXT Context,
    _In_ ULONG Index,
    _Out_ PULONG Size);

BOOLEAN
AtomExecute(
    _Inout_ PATOM_CONTEXT Context,
    _In_ ULONG Command,
    _Inout_updates_(ParameterCount) PULONG Parameters,
    _In_ ULONG ParameterCount);
