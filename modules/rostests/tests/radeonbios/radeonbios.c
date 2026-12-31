/*
 * PROJECT:     LiberNT tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lists the outputs and display commands of the Radeon BIOS that the firmware publishes in the ACPI VFCT table
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>

#define ACPI_PROVIDER 0x41435049
#define VFCT_TABLE_ID 0x54434656

#define ATOM_ROM_HEADER_POINTER 0x48
#define ATOM_DATE 0x50
#define ATOM_DATE_LENGTH 14
#define ATOM_STRING_COUNT 0x2F
#define ATOM_STRING_START 0x6E
#define ATOM_PART_NUMBER 0x80
#define ATOM_STRING_LENGTH 43

#define ATOM_DATA_FIRMWARE_INFO 4
#define ATOM_DATA_DISPLAY_OBJECTS 22

#define ATOM_RECORD_I2C 1
#define ATOM_RECORD_HPD 2
#define ATOM_RECORD_END 0xFF

#define OBJECT_TYPE_CONNECTOR 3

#pragma pack(push, 1)
typedef struct _VFCT_HEADER
{
    UCHAR Signature[4];
    ULONG Length;
    UCHAR AcpiFields[28];
    UCHAR TableUuid[16];
    ULONG VbiosImageOffset;
    ULONG Lib1ImageOffset;
    ULONG Reserved[4];
} VFCT_HEADER;

typedef struct _VFCT_IMAGE_HEADER
{
    ULONG PciBus;
    ULONG PciDevice;
    ULONG PciFunction;
    USHORT VendorId;
    USHORT DeviceId;
    USHORT SubsystemVendorId;
    USHORT SubsystemId;
    ULONG Revision;
    ULONG ImageLength;
} VFCT_IMAGE_HEADER;

typedef struct _ATOM_TABLE_HEADER
{
    USHORT Size;
    UCHAR FormatRevision;
    UCHAR ContentRevision;
} ATOM_TABLE_HEADER;

typedef struct _ATOM_ROM_HEADER
{
    ATOM_TABLE_HEADER Header;
    UCHAR Signature[4];
    USHORT Fields[11];
    USHORT CommandTableOffset;
    USHORT DataTableOffset;
} ATOM_ROM_HEADER;

typedef struct _ATOM_DISPLAY_OBJECTS
{
    ATOM_TABLE_HEADER Header;
    USHORT SupportedDevices;
    UCHAR PathCount;
    UCHAR Reserved;
} ATOM_DISPLAY_OBJECTS;

typedef struct _ATOM_DISPLAY_PATH
{
    USHORT ConnectorObject;
    USHORT ConnectorRecords;
    USHORT EncoderObject;
    USHORT Fields[3];
    USHORT DeviceTag;
    USHORT Reserved;
} ATOM_DISPLAY_PATH;
#pragma pack(pop)

C_ASSERT(sizeof(VFCT_HEADER) == 0x4C);
C_ASSERT(sizeof(VFCT_IMAGE_HEADER) == 28);
C_ASSERT(FIELD_OFFSET(ATOM_ROM_HEADER, CommandTableOffset) == 0x1E);
C_ASSERT(sizeof(ATOM_DISPLAY_PATH) == 16);

typedef struct _BIOS_IMAGE
{
    const UCHAR *Data;
    ULONG Size;
} BIOS_IMAGE;

static const struct
{
    UCHAR Index;
    const char *Name;
} DisplayCommands[] =
{
    { 0, "AsicInit" },
    { 4, "DigXEncoderControl" },
    { 12, "SetPixelClock" },
    { 13, "EnableDispPowerGating" },
    { 34, "BlankCrtc" },
    { 35, "EnableCrtc" },
    { 42, "SelectCrtcSource" },
    { 46, "SetDceClock" },
    { 49, "SetCrtcUsingDtdTiming" },
    { 50, "ExternalEncoderControl" },
    { 54, "ProcessI2cChannelTransaction" },
    { 76, "Dig1TransmitterControl" },
    { 78, "ProcessAuxChannelTransaction" },
};

static BOOL
ReadImage(const BIOS_IMAGE *Image, ULONG Offset, void *Buffer, ULONG Length)
{
    if (Offset > Image->Size || Length > Image->Size - Offset)
        return FALSE;

    memcpy(Buffer, Image->Data + Offset, Length);
    return TRUE;
}

static BOOL
ReadTable(const BIOS_IMAGE *Image, ULONG Offset, ATOM_TABLE_HEADER *Header)
{
    return ReadImage(Image, Offset, Header, sizeof(*Header)) &&
           Header->Size >= sizeof(*Header) &&
           Header->Size <= Image->Size - Offset;
}

static USHORT
ReadMasterEntry(const BIOS_IMAGE *Image, ULONG Master, ULONG Index)
{
    ATOM_TABLE_HEADER Header;
    ULONG Entry = sizeof(Header) + Index * sizeof(USHORT);
    USHORT Offset;

    if (!ReadTable(Image, Master, &Header) || Entry + sizeof(Offset) > Header.Size ||
        !ReadImage(Image, Master + Entry, &Offset, sizeof(Offset)))
    {
        return 0;
    }
    return Offset;
}

static void
PrintText(FILE *Output, const BIOS_IMAGE *Image, ULONG Offset, ULONG MaximumLength)
{
    UCHAR Character;

    while (MaximumLength-- && ReadImage(Image, Offset++, &Character, 1) && Character >= ' ' && Character <= '~')
        fputc(Character, Output);
}

static void
ReportCommands(FILE *Output, const BIOS_IMAGE *Image, ULONG Master)
{
    ATOM_TABLE_HEADER Header;
    USHORT Offset;
    ULONG Index;

    fprintf(Output, "  Display commands:\n");
    if (!ReadTable(Image, Master, &Header))
    {
        fprintf(Output, "    the command list is missing or damaged\n");
        return;
    }

    for (Index = 0; Index < ARRAYSIZE(DisplayCommands); Index++)
    {
        fprintf(Output, "    %2u %-28s ", DisplayCommands[Index].Index, DisplayCommands[Index].Name);
        Offset = ReadMasterEntry(Image, Master, DisplayCommands[Index].Index);
        if (Offset == 0)
            fprintf(Output, "absent\n");
        else if (!ReadTable(Image, Offset, &Header))
            fprintf(Output, "damaged, offset 0x%04X\n", Offset);
        else
            fprintf(Output, "present, revision %u.%u, %u bytes\n", Header.FormatRevision, Header.ContentRevision, Header.Size);
    }
}

static const char *
ConnectorName(USHORT Object)
{
    if (((Object >> 12) & 7) != OBJECT_TYPE_CONNECTOR)
        return "not a connector";

    switch (Object & 0xFF)
    {
        case 0x01:
        case 0x02:
            return "DVI-I";
        case 0x03:
        case 0x04:
            return "DVI-D";
        case 0x05:
            return "VGA";
        case 0x0C:
            return "HDMI-A";
        case 0x0D:
            return "HDMI-B";
        case 0x0E:
            return "LVDS";
        case 0x13:
            return "DisplayPort";
        case 0x14:
            return "eDP";
        case 0x17:
            return "USB-C";
        default:
            return "other connector";
    }
}

static void
ReportConnectorRecords(FILE *Output, const BIOS_IMAGE *Image, ULONG Offset)
{
    UCHAR Record[3];

    while (ReadImage(Image, Offset, Record, sizeof(Record)) && Record[0] != ATOM_RECORD_END && Record[1] != 0)
    {
        if (Record[0] == ATOM_RECORD_I2C)
            fprintf(Output, ", DDC 0x%02X", Record[2]);
        else if (Record[0] == ATOM_RECORD_HPD)
            fprintf(Output, ", hot plug pin %u", Record[2]);
        Offset += Record[1];
    }
}

static void
ReportOutputs(FILE *Output, const BIOS_IMAGE *Image, ULONG Offset)
{
    ATOM_DISPLAY_OBJECTS Objects;
    ATOM_DISPLAY_PATH Path;
    ULONG Index;

    fprintf(Output, "  Outputs:\n");
    if (Offset == 0 || !ReadTable(Image, Offset, &Objects.Header) || !ReadImage(Image, Offset, &Objects, sizeof(Objects)))
    {
        fprintf(Output, "    the output list is missing or damaged\n");
        return;
    }

    fprintf(Output, "    list revision %u.%u, %u paths\n",
            Objects.Header.FormatRevision, Objects.Header.ContentRevision, Objects.PathCount);
    if (Objects.Header.FormatRevision != 1 || (Objects.Header.ContentRevision != 4 && Objects.Header.ContentRevision != 5))
    {
        fprintf(Output, "    this list revision is not supported\n");
        return;
    }

    for (Index = 0; Index < Objects.PathCount; Index++)
    {
        if (!ReadImage(Image, Offset + sizeof(Objects) + Index * sizeof(Path), &Path, sizeof(Path)))
        {
            fprintf(Output, "    the output list is cut off\n");
            return;
        }
        if (Path.ConnectorObject == 0 || Path.EncoderObject == 0)
            continue;

        fprintf(Output, "    %s %u, encoder object 0x%04X, device tag 0x%04X",
                ConnectorName(Path.ConnectorObject), (Path.ConnectorObject >> 8) & 7, Path.EncoderObject, Path.DeviceTag);
        if (Path.ConnectorRecords != 0)
            ReportConnectorRecords(Output, Image, Offset + Path.ConnectorRecords);
        fprintf(Output, "\n");
    }
}

static BOOL
ReportImage(FILE *Output, const BIOS_IMAGE *Image)
{
    ATOM_TABLE_HEADER Header;
    ATOM_ROM_HEADER Rom;
    USHORT Magic, RomOffset, PartNumber = ATOM_PART_NUMBER;
    ULONG FirmwareRevision;
    USHORT FirmwareInfo;
    UCHAR StringCount;

    if (!ReadImage(Image, 0, &Magic, sizeof(Magic)) || Magic != 0xAA55 ||
        !ReadImage(Image, ATOM_ROM_HEADER_POINTER, &RomOffset, sizeof(RomOffset)) ||
        !ReadImage(Image, RomOffset, &Rom, sizeof(Rom)) || memcmp(Rom.Signature, "ATOM", 4) != 0)
    {
        fprintf(Output, "  This is not a Radeon BIOS image.\n");
        return FALSE;
    }

    if (ReadImage(Image, ATOM_STRING_COUNT, &StringCount, sizeof(StringCount)) && StringCount != 0)
        ReadImage(Image, ATOM_STRING_START, &PartNumber, sizeof(PartNumber));
    fprintf(Output, "  Part number: ");
    PrintText(Output, Image, PartNumber, ATOM_STRING_LENGTH);
    fprintf(Output, "\n  Date: ");
    PrintText(Output, Image, ATOM_DATE, ATOM_DATE_LENGTH);
    fprintf(Output, "\n");

    FirmwareInfo = ReadMasterEntry(Image, Rom.DataTableOffset, ATOM_DATA_FIRMWARE_INFO);
    if (FirmwareInfo != 0 && ReadTable(Image, FirmwareInfo, &Header) &&
        ReadImage(Image, FirmwareInfo + sizeof(Header), &FirmwareRevision, sizeof(FirmwareRevision)))
    {
        fprintf(Output, "  BIOS revision: 0x%08X\n", (unsigned)FirmwareRevision);
    }

    ReportOutputs(Output, Image, ReadMasterEntry(Image, Rom.DataTableOffset, ATOM_DATA_DISPLAY_OBJECTS));
    ReportCommands(Output, Image, Rom.CommandTableOffset);
    return TRUE;
}

static BOOL
ReportVfct(FILE *Output, const void *Table, ULONG Size)
{
    BIOS_IMAGE Vfct = { Table, Size };
    BIOS_IMAGE Image;
    VFCT_HEADER Header;
    VFCT_IMAGE_HEADER ImageHeader;
    ULONG Offset;
    BOOL Found = FALSE;

    if (!ReadImage(&Vfct, 0, &Header, sizeof(Header)) || memcmp(Header.Signature, "VFCT", 4) != 0 ||
        Header.Length < sizeof(Header) || Header.Length > Size)
    {
        fprintf(Output, "The VFCT table is damaged.\n");
        return FALSE;
    }

    Vfct.Size = Header.Length;
    Offset = Header.VbiosImageOffset;
    while (Offset < Vfct.Size)
    {
        if (!ReadImage(&Vfct, Offset, &ImageHeader, sizeof(ImageHeader)) ||
            ImageHeader.ImageLength > Vfct.Size - Offset - sizeof(ImageHeader))
        {
            fprintf(Output, "An image in the VFCT table is damaged.\n");
            break;
        }
        Offset += sizeof(ImageHeader);

        if (ImageHeader.ImageLength != 0)
        {
            fprintf(Output, "PCI %04X:%04X at %u:%u.%u, subsystem %04X:%04X, revision 0x%X, %u bytes\n",
                    ImageHeader.VendorId, ImageHeader.DeviceId, (unsigned)ImageHeader.PciBus,
                    (unsigned)ImageHeader.PciDevice, (unsigned)ImageHeader.PciFunction,
                    ImageHeader.SubsystemVendorId, ImageHeader.SubsystemId,
                    (unsigned)ImageHeader.Revision, (unsigned)ImageHeader.ImageLength);
            Image.Data = Vfct.Data + Offset;
            Image.Size = ImageHeader.ImageLength;
            if (ReportImage(Output, &Image))
                Found = TRUE;
        }
        Offset += ImageHeader.ImageLength;
    }

    if (!Found)
        fprintf(Output, "The VFCT table holds no readable Radeon BIOS image.\n");
    return Found;
}

static void *
ReadFirmwareTable(ULONG *Size)
{
    void *Table;
    UINT Length;

    Length = GetSystemFirmwareTable(ACPI_PROVIDER, VFCT_TABLE_ID, NULL, 0);
    if (Length == 0)
    {
        printf("This PC's firmware publishes no Radeon BIOS (no ACPI VFCT table, error %u).\n", (unsigned)GetLastError());
        return NULL;
    }

    Table = malloc(Length);
    if (Table == NULL || GetSystemFirmwareTable(ACPI_PROVIDER, VFCT_TABLE_ID, Table, Length) != Length)
    {
        printf("The VFCT table could not be read, error %u.\n", (unsigned)GetLastError());
        free(Table);
        return NULL;
    }
    *Size = Length;
    return Table;
}

static void *
ReadTableFile(const char *Name, ULONG *Size)
{
    FILE *File = fopen(Name, "rb");
    void *Table = NULL;
    long Length;

    if (File != NULL && fseek(File, 0, SEEK_END) == 0 && (Length = ftell(File)) > 0 && fseek(File, 0, SEEK_SET) == 0)
    {
        Table = malloc(Length);
        if (Table != NULL && fread(Table, 1, Length, File) != (size_t)Length)
        {
            free(Table);
            Table = NULL;
        }
        *Size = Length;
    }
    if (File != NULL)
        fclose(File);
    if (Table == NULL)
        printf("Could not read %s.\n", Name);
    return Table;
}

static BOOL
SaveTable(const char *Name, const void *Table, ULONG Size)
{
    FILE *File = fopen(Name, "wb");
    BOOL Saved = FALSE;

    if (File != NULL)
    {
        Saved = fwrite(Table, 1, Size, File) == Size;
        if (fclose(File) != 0)
            Saved = FALSE;
    }
    printf(Saved ? "\nThe raw table was saved to %s.\n" : "\nCould not save the raw table to %s.\n", Name);
    return Saved;
}

int
main(int argc, char **argv)
{
    BOOL Save = argc == 3 && strcmp(argv[1], "/save") == 0;
    void *Table;
    ULONG Size;
    BOOL Success;

    if (argc > 2 && !Save)
    {
        printf("radeonbios               report this PC's Radeon BIOS\n"
               "radeonbios /save <file>  report it and save the raw table\n"
               "radeonbios <file>        report a saved table\n");
        return 2;
    }

    Table = argc == 2 ? ReadTableFile(argv[1], &Size) : ReadFirmwareTable(&Size);
    if (Table == NULL)
        return 1;

    Success = ReportVfct(stdout, Table, Size);
    if (Save && !SaveTable(argv[2], Table, Size))
        Success = FALSE;
    free(Table);
    return Success ? 0 : 1;
}
