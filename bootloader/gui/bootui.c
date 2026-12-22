/*
 * PROJECT:     LiberNT Boot Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Centered graphical boot menus and dialogs
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include <bl.h>
#include <gui.h>
#include <libernt/bootdoor.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include "bootui_font.h"
#include "bootui_icons.h"
#include "bootui_logo.h"

#define BOOTUI_TEXT 0xE6E9EF
#define BOOTUI_MUTED 0xA5ACBA
#define BOOTUI_ACCENT 0xE8A33D
#define BOOTUI_PANEL 0x1E2535
#define BOOTUI_LINE 0x313B4F
#define BOOTUI_FIELD 0x12171F
#define BOOTUI_GLYPH_ARENA (512 * 1024)
#define BOOTUI_MARGIN (BootUiWidth * 7 / 100)
#define BOOTUI_PANE_GAP 24
#define BOOTUI_PANE_PADDING 20

typedef struct
{
    ULONG Offset;
    USHORT Width, Rows;
    SHORT Left, Top, Advance;
    BOOLEAN Loaded;
} BOOTUI_GLYPH;

static PULONG BootUiPixels;
static ULONG BootUiWidth, BootUiHeight, BootUiFontSize;
static ULONG BootUiCellWidth, BootUiCellHeight;
static FT_Library BootUiLibrary;
static FT_Face BootUiFace;
static CHAR BootUiStatus[260];
static CHAR BootUiProgressText[260];
static MACH_POINTER_STATE BootUiPointer;
static BOOLEAN BootUiPointerVisible;
static BOOLEAN BootUiTabletMode;
static BOOTUI_GLYPH BootUiGlyphs[8][256];
static ULONG BootUiGlyphSizes[RTL_NUMBER_OF(BootUiGlyphs)];
static PUCHAR BootUiGlyphPixels;
static ULONG BootUiGlyphUsed;
static LONG BootUiClipLeft, BootUiClipTop, BootUiClipRight, BootUiClipBottom;

typedef struct
{
    ULONG Left, Top, Width, RowHeight, First, Visible;
    ULONG Rank, PointerX, PointerY;
    LONG TimeOut;
    BOOLEAN Valid, PointerVisible, TabletMode;
} BOOTUI_MENU_LAYOUT;

static VOID
BootUiSetClip(LONG Left, LONG Top, LONG Right, LONG Bottom)
{
    BootUiClipLeft = max(Left, 0);
    BootUiClipTop = max(Top, 0);
    BootUiClipRight = max(min(Right, (LONG)BootUiWidth), BootUiClipLeft);
    BootUiClipBottom = max(min(Bottom, (LONG)BootUiHeight), BootUiClipTop);
}

static VOID
BootUiInvalidate(LONG Left, LONG Top, LONG Right, LONG Bottom)
{
    if (BootUiClipRight > BootUiClipLeft && BootUiClipBottom > BootUiClipTop)
    {
        Left = min(Left, BootUiClipLeft);
        Top = min(Top, BootUiClipTop);
        Right = max(Right, BootUiClipRight);
        Bottom = max(Bottom, BootUiClipBottom);
    }
    BootUiSetClip(Left, Top, Right, Bottom);
}

static ULONG
BootUiBlend(ULONG Background, ULONG Foreground, ULONG Alpha)
{
    ULONG R, G, B;
    R = (((Background >> 16) & 255) * (255 - Alpha) + ((Foreground >> 16) & 255) * Alpha + 127) / 255;
    G = (((Background >> 8) & 255) * (255 - Alpha) + ((Foreground >> 8) & 255) * Alpha + 127) / 255;
    B = ((Background & 255) * (255 - Alpha) + (Foreground & 255) * Alpha + 127) / 255;
    return (R << 16) | (G << 8) | B;
}

static VOID
BootUiPixel(LONG X, LONG Y, ULONG Color, ULONG Alpha)
{
    PULONG Pixel;
    if (!BootUiPixels || !Alpha || X < BootUiClipLeft || Y < BootUiClipTop ||
        X >= BootUiClipRight || Y >= BootUiClipBottom)
        return;
    Pixel = &BootUiPixels[Y * BootUiWidth + X];
    *Pixel = Alpha == 255 ? Color : BootUiBlend(*Pixel, Color, Alpha);
}

/* A rectangle with its corners cut at 45 degrees */
static VOID
BootUiRect(LONG X, LONG Y, ULONG Width, ULONG Height, ULONG Cut,
           ULONG Color, ULONG Alpha)
{
    LONG Row, Col, Dx, Dy;
    ULONG Coverage;
    Cut = min(Cut, min(Width, Height) / 2);
    for (Row = max(Y, BootUiClipTop); Row < min(Y + (LONG)Height, BootUiClipBottom); ++Row)
    {
        for (Col = max(X, BootUiClipLeft); Col < min(X + (LONG)Width, BootUiClipRight); ++Col)
        {
            Dx = max((LONG)Cut - (Col - X), Col - (X + (LONG)Width - 1 - (LONG)Cut));
            Dy = max((LONG)Cut - (Row - Y), Row - (Y + (LONG)Height - 1 - (LONG)Cut));
            Coverage = Alpha;
            if (Dx > 0 && Dy > 0 && Dx + Dy > (LONG)Cut)
            {
                if (Dx + Dy > (LONG)Cut + 1)
                    continue;
                Coverage = Alpha / 2;
            }
            BootUiPixel(Col, Row, Color, Coverage);
        }
    }
}

static VOID
BootUiPanel(LONG X, LONG Y, ULONG Width, ULONG Height, ULONG Cut, ULONG Border, ULONG Color)
{
    BootUiRect(X, Y, Width, Height, Cut, Color, 255);
    BootUiRect(X + Border, Y + Border, Width - 2 * Border, Height - 2 * Border,
               Cut - (Border + 1) / 2, BOOTUI_PANEL, 255);
}

static VOID
BootUiPresentRegion(ULONG Top, ULONG Height)
{
    if (!BootUiPixels)
        return;
    VidFbPresent(BootUiPixels, 0, Top, BootUiWidth, Height);
    MachVideoSync();
}

static VOID
BootUiPresent(VOID)
{
    if (!BootUiPixels)
        return;
    VidFbPresent(BootUiPixels, BootUiClipLeft, BootUiClipTop,
                 BootUiClipRight - BootUiClipLeft, BootUiClipBottom - BootUiClipTop);
    MachVideoSync();
}

static VOID
BootUiDrawErrors(ULONG Height);

static VOID
BootUiBackground(ULONG Height)
{
    if (!BootUiPixels)
        return;
    BootUiRect(0, 0, BootUiWidth, min(Height, BootUiHeight), 0, BOOTDOOR_BACKGROUND, 255);
    BootUiDrawErrors(min(Height, BootUiHeight));
}

static const BOOTUI_GLYPH*
BootUiGlyph(UCHAR Character, ULONG Size)
{
    FT_GlyphSlot Slot;
    BOOTUI_GLYPH* Glyph;
    ULONG Index, Row, Bytes;
    for (Index = 0; Index < RTL_NUMBER_OF(BootUiGlyphSizes); ++Index)
        if (BootUiGlyphSizes[Index] == Size || !BootUiGlyphSizes[Index])
            break;
    if (Index < RTL_NUMBER_OF(BootUiGlyphSizes) && BootUiGlyphs[Index][Character].Loaded)
        return &BootUiGlyphs[Index][Character];
    if (FT_Set_Pixel_Sizes(BootUiFace, 0, Size) ||
        FT_Load_Char(BootUiFace, Character, FT_LOAD_RENDER))
        return NULL;
    Slot = BootUiFace->glyph;
    Bytes = Slot->bitmap.width * Slot->bitmap.rows;
    if (Bytes > BOOTUI_GLYPH_ARENA)
        return NULL;
    if (Index == RTL_NUMBER_OF(BootUiGlyphSizes) || Bytes > BOOTUI_GLYPH_ARENA - BootUiGlyphUsed)
    {
        RtlZeroMemory(BootUiGlyphs, sizeof(BootUiGlyphs));
        RtlZeroMemory(BootUiGlyphSizes, sizeof(BootUiGlyphSizes));
        BootUiGlyphUsed = 0;
        Index = 0;
    }
    BootUiGlyphSizes[Index] = Size;
    Glyph = &BootUiGlyphs[Index][Character];
    Glyph->Offset = BootUiGlyphUsed;
    Glyph->Width = (USHORT)Slot->bitmap.width;
    Glyph->Rows = (USHORT)Slot->bitmap.rows;
    Glyph->Left = (SHORT)Slot->bitmap_left;
    Glyph->Top = (SHORT)Slot->bitmap_top;
    Glyph->Advance = (SHORT)((Slot->advance.x + 32) >> 6);
    for (Row = 0; Row < Slot->bitmap.rows; ++Row)
        RtlCopyMemory(BootUiGlyphPixels + BootUiGlyphUsed + Row * Slot->bitmap.width,
                      Slot->bitmap.buffer + Row * Slot->bitmap.pitch, Slot->bitmap.width);
    BootUiGlyphUsed += Bytes;
    Glyph->Loaded = TRUE;
    return Glyph;
}

static ULONG
BootUiTextWidth(PCSTR Text, ULONG Size, ULONG Count)
{
    const BOOTUI_GLYPH* Glyph;
    ULONG Width = 0, I;
    if (!Text || !BootUiFace)
        return 0;
    for (I = 0; Text[I] && Text[I] != '\n' && I < Count; ++I)
    {
        Glyph = BootUiGlyph((UCHAR)Text[I], Size);
        if (Glyph)
            Width += Glyph->Advance;
    }
    return Width;
}

static VOID
BootUiText(LONG X, LONG Y, PCSTR Text, ULONG Size, ULONG Color,
           ULONG Width, ULONG Count)
{
    const BOOTUI_GLYPH* Glyph;
    ULONG I, Row, Col;
    LONG Cursor = X;
    if (!Text || !BootUiFace || Y - (LONG)Size >= BootUiClipBottom ||
        Y + 2 * (LONG)Size <= BootUiClipTop)
        return;
    for (I = 0; Text[I] && Text[I] != '\n' && I < Count; ++I)
    {
        Glyph = BootUiGlyph((UCHAR)Text[I], Size);
        if (!Glyph)
            continue;
        if (Cursor + Glyph->Advance > X + (LONG)Width)
            break;
        for (Row = 0; Row < Glyph->Rows; ++Row)
        {
            const UCHAR* Pixels = BootUiGlyphPixels + Glyph->Offset + Row * Glyph->Width;
            for (Col = 0; Col < Glyph->Width; ++Col)
                BootUiPixel(Cursor + Glyph->Left + Col,
                            Y + Size - Glyph->Top + Row,
                            Color, Pixels[Col]);
        }
        Cursor += Glyph->Advance;
    }
}

static VOID
BootUiCentered(ULONG Y, PCSTR Text, ULONG Size, ULONG Color)
{
    ULONG Width = min(BootUiTextWidth(Text, Size, MAXULONG), BootUiWidth - 32);
    BootUiText((BootUiWidth - Width) / 2, Y, Text, Size, Color, Width, MAXULONG);
}

static VOID
BootUiIcon(LONG X, LONG Y, ULONG Index, ULONG Color)
{
    ULONG Row, Col;
    for (Row = 0; Row < 24; ++Row)
        for (Col = 0; Col < 24; ++Col)
            BootUiPixel(X + Col, Y + Row, Color,
                        bootui_icons[Index * 24 * 24 + Row * 24 + Col]);
}

static VOID
BootUiImage(LONG X, LONG Y, ULONG Size, const UI_IMAGE* Image)
{
    ULONG Row, Col, SourceY, SourceX;
    for (Row = 0; Row < Size; ++Row)
    {
        ULONG Top = Row * Image->Height / Size;
        ULONG Bottom = max(Top + 1, (Row + 1) * Image->Height / Size);
        for (Col = 0; Col < Size; ++Col)
        {
            ULONG Left = Col * Image->Width / Size;
            ULONG Right = max(Left + 1, (Col + 1) * Image->Width / Size);
            ULONG Alpha = 0, Red = 0, Green = 0, Blue = 0;
            for (SourceY = Top; SourceY < Bottom; ++SourceY)
            {
                for (SourceX = Left; SourceX < Right; ++SourceX)
                {
                    ULONG Pixel = Image->Pixels[SourceY * Image->Width + SourceX];
                    ULONG PixelAlpha = Pixel >> 24;
                    Alpha += PixelAlpha;
                    Red += ((Pixel >> 16) & 0xFF) * PixelAlpha;
                    Green += ((Pixel >> 8) & 0xFF) * PixelAlpha;
                    Blue += (Pixel & 0xFF) * PixelAlpha;
                }
            }
            if (!Alpha)
                continue;
            BootUiPixel(X + Col, Y + Row,
                        ((Red / Alpha) << 16) | ((Green / Alpha) << 8) | (Blue / Alpha),
                        Alpha / ((Bottom - Top) * (Right - Left)));
        }
    }
}

static VOID
BootUiCursor(VOID)
{
    if (BootUiPointerVisible)
        BootUiIcon((LONG)BootUiPointer.X - 6, (LONG)BootUiPointer.Y - 3, 3, BOOTUI_TEXT);
}

static VOID
BootUiInputLabel(VOID)
{
    if (BootUiTabletMode)
    {
        ULONG Size = max(14, BootUiFontSize - 3);
        ULONG Width = BootUiTextWidth("Tablet mode", Size, MAXULONG);
        BootUiText(BootUiWidth - 24 - Width, 24, "Tablet mode", Size, BOOTUI_MUTED, Width, MAXULONG);
    }
}

static BOOLEAN
BootUiReadPointer(PMACH_POINTER_STATE Previous)
{
    MACH_POINTER_STATE State;
    if (!MachGetPointerState(BootUiWidth, BootUiHeight, &State))
        return FALSE;
    *Previous = BootUiPointer;
    BootUiPointer = State;
    BootUiPointerVisible = !State.Absolute;
    return TRUE;
}

static VOID
BootUiDrawErrors(ULONG Height)
{
    PCSTR Lines[8];
    ULONG Count, Index, Size = max(12, BootUiFontSize - 6);
    Count = DebugGetErrorLines(Lines, RTL_NUMBER_OF(Lines));
    for (Index = 0; Index < Count && 8 + (Index + 1) * (Size + 6) <= Height; ++Index)
        BootUiText(8, 8 + Index * (Size + 6), Lines[Index], Size, 0xFF8A80, BootUiWidth - 16, MAXULONG);
}

static VOID
BootUiLogo(ULONG Left, ULONG Top, ULONG Scale)
{
    ULONG Width = 48 / Scale, Height = 42 / Scale;
    ULONG X, Y;
    for (Y = 0; Y < Height; ++Y)
    {
        for (X = 0; X < Width; ++X)
        {
            const UCHAR* Pixel = bootui_logo + (Y * Scale * 48 + X * Scale) * 4;
            ULONG Color, Alpha = Pixel[3];
            if (!Alpha)
                continue;
            Color = (min(255, Pixel[0] * 255 / Alpha) << 16) |
                    (min(255, Pixel[1] * 255 / Alpha) << 8) |
                    min(255, Pixel[2] * 255 / Alpha);
            BootUiPixel(Left + X, Top + Y, Color, Alpha);
        }
    }
}

static VOID
BootUiDoor(const BOOTDOOR* Door, ULONG Light, ULONG Glow)
{
    LONG Row;
    if (!BootUiPixels || Door->Left < 0 || Door->Left + Door->Width > (LONG)BootUiWidth)
        return;
    for (Row = max(Door->Top, BootUiClipTop); Row < min(Door->Top + Door->Height, BootUiClipBottom); ++Row)
        BootDoorRow(Door, Row - Door->Top, Light, Glow, &BootUiPixels[Row * BootUiWidth + Door->Left]);
}

static VOID
BootUiDoubleLine(ULONG Y)
{
    ULONG Margin = BOOTUI_MARGIN;
    BootUiRect(Margin, Y, BootUiWidth - 2 * Margin, 1, 0, BOOTUI_LINE, 255);
    BootUiRect(Margin, Y + 3, BootUiWidth - 2 * Margin, 1, 0, BOOTUI_LINE, 255);
}

static VOID
BootUiBrand(VOID)
{
    BOOTDOOR Door;
    ULONG Size = BootUiFontSize * 3 / 2;
    BootDoorLayout(&Door, BOOTUI_MARGIN + Size / 2, BootUiFontSize, Size * 5 / 2);
    BootUiDoor(&Door, BOOTDOOR_LIGHT_MAX, 255);
    BootUiText(BOOTUI_MARGIN + Size * 5 / 4, BootUiFontSize + Size / 8, "Ianitor", Size,
               BOOTUI_TEXT, BootUiWidth / 2, MAXULONG);
    BootUiDoubleLine(BootUiFontSize * 7 / 2);
}

/* The kernel lights this same door and keeps the text, so nothing jumps when it takes the screen over */
static VOID
BootUiDrawStartScreen(PCSTR Text, PCSTR Hint)
{
    BOOTDOOR Door;
    ULONG Size = max(14, BootUiHeight * BOOTDOOR_TEXT_SIZE / BOOTDOOR_SCREEN);
    BootUiBackground(BootUiHeight);
    BootDoorLayoutScreen(&Door, BootUiWidth, BootUiHeight);
    BootUiDoor(&Door, 0, 0);
    BootUiCentered(BootUiHeight * BOOTDOOR_NAME_TOP / BOOTDOOR_SCREEN, "Ianitor",
                   BootUiHeight * BOOTDOOR_NAME_SIZE / BOOTDOOR_SCREEN, BOOTUI_TEXT);
    BootUiCentered(BootUiHeight * BOOTDOOR_TEXT_TOP / BOOTDOOR_SCREEN, Text, Size, BOOTUI_MUTED);
    if (Hint)
        BootUiCentered(BootUiHeight * BOOTDOOR_BOTTOM / BOOTDOOR_SCREEN + 4, Hint, Size * 4 / 5, BOOTUI_MUTED);
}

static VOID
BootUiUnInitialize(VOID)
{
    MachSetInputTimer(0);
    if (BootUiFace)
        FT_Done_Face(BootUiFace);
    if (BootUiLibrary)
        FT_Done_FreeType(BootUiLibrary);
    if (BootUiPixels)
        FwFreePages(BootUiPixels, BootUiWidth * BootUiHeight * sizeof(ULONG));
    if (BootUiGlyphPixels)
        FwFreePages(BootUiGlyphPixels, BOOTUI_GLYPH_ARENA);
    RtlZeroMemory(BootUiGlyphs, sizeof(BootUiGlyphs));
    RtlZeroMemory(BootUiGlyphSizes, sizeof(BootUiGlyphSizes));
    BootUiGlyphUsed = 0;
    BootUiFace = NULL;
    BootUiLibrary = NULL;
    BootUiPixels = NULL;
    BootUiGlyphPixels = NULL;
}

static BOOLEAN
BootUiInitialize(VOID)
{
    ULONG Depth;
    BootUiUnInitialize();
    VideoFreeOffScreenBuffer();
    VidFbGetDisplaySize(&BootUiWidth, &BootUiHeight, &Depth);
    if (Depth != 32 || BootUiWidth < 320 || BootUiHeight < 240 ||
        BootUiWidth > MAXULONG / sizeof(ULONG) / BootUiHeight)
        return FALSE;
    BootUiPixels = FwAllocatePages(BootUiWidth * BootUiHeight * sizeof(ULONG));
    BootUiGlyphPixels = FwAllocatePages(BOOTUI_GLYPH_ARENA);
    if (!BootUiPixels || !BootUiGlyphPixels || FT_Init_FreeType(&BootUiLibrary) ||
        FT_New_Memory_Face(BootUiLibrary, bootui_font, sizeof(bootui_font), 0, &BootUiFace))
    {
        BootUiUnInitialize();
        return FALSE;
    }
    BootUiSetClip(0, 0, BootUiWidth, BootUiHeight);
    FbConsGetCellSize(&BootUiCellWidth, &BootUiCellHeight);
    BootUiFontSize = max(16, min(32, BootUiHeight / 38));
    BootUiStatus[0] = 0;
    UiShowTime = FALSE;
    UiMenuBox = FALSE;
    UiCenterMenu = TRUE;
    UiUseSpecialEffects = FALSE;
    UiTextColor = UiMenuFgColor = UiSelectedTextColor = COLOR_WHITE;
    UiMenuBgColor = UiBackdropBgColor = COLOR_BLACK;
    UiBackdropFgColor = UiStatusBarFgColor = COLOR_GRAY;
    UiStatusBarBgColor = UiTitleBoxBgColor = COLOR_BLACK;
    UiMessageBoxFgColor = UiEditBoxTextColor = UiTitleBoxFgColor = COLOR_WHITE;
    UiMessageBoxBgColor = UiEditBoxBgColor = UiSelectedTextBgColor = COLOR_DARKGRAY;
    UiBackdropFillStyle = ' ';
    return TRUE;
}

static VOID
BootUiDrawBackdrop(ULONG DrawHeight)
{
    BootUiBackground(min(DrawHeight * BootUiCellHeight, BootUiHeight));
    BootUiPresent();
}

static VOID
BootUiDrawText2(ULONG X, ULONG Y, ULONG Count, PCSTR Text, UCHAR Attr)
{
    if (X >= UiScreenWidth || Y >= UiScreenHeight)
        return;
    BootUiText(X * BootUiCellWidth, Y * BootUiCellHeight, Text, BootUiFontSize,
               (Attr & 15) == COLOR_WHITE ? BOOTUI_TEXT : BOOTUI_MUTED,
               BootUiWidth - X * BootUiCellWidth, Count ? Count : MAXULONG);
    BootUiPresent();
}

static VOID
BootUiDrawText(ULONG X, ULONG Y, PCSTR Text, UCHAR Attr)
{
    BootUiDrawText2(X, Y, 0, Text, Attr);
}

static VOID
BootUiFillArea(ULONG Left, ULONG Top, ULONG Right, ULONG Bottom, CHAR Fill, UCHAR Attr)
{
    if (Left > Right || Top > Bottom || Left >= UiScreenWidth || Top >= UiScreenHeight)
        return;
    BootUiRect(Left * BootUiCellWidth, Top * BootUiCellHeight,
               (min(Right, UiScreenWidth - 1) - Left + 1) * BootUiCellWidth,
               (min(Bottom, UiScreenHeight - 1) - Top + 1) * BootUiCellHeight,
               0, BOOTUI_PANEL, 255);
    BootUiPresent();
}

static VOID
BootUiDrawShadow(ULONG Left, ULONG Top, ULONG Right, ULONG Bottom)
{
}

static VOID
BootUiDrawBox(ULONG Left, ULONG Top, ULONG Right, ULONG Bottom,
              UCHAR VertStyle, UCHAR HorzStyle, BOOLEAN Fill, BOOLEAN Shadow, UCHAR Attr)
{
    if (Left > Right || Top > Bottom || Left >= UiScreenWidth || Top >= UiScreenHeight)
        return;
    BootUiRect(Left * BootUiCellWidth, Top * BootUiCellHeight,
               (min(Right, UiScreenWidth - 1) - Left + 1) * BootUiCellWidth,
               (min(Bottom, UiScreenHeight - 1) - Top + 1) * BootUiCellHeight,
               12, BOOTUI_PANEL, 255);
    BootUiPresent();
}

static VOID
BootUiDrawCenteredText(ULONG Left, ULONG Top, ULONG Right, ULONG Bottom,
                       PCSTR Text, UCHAR Attr)
{
    PCSTR End;
    ULONG Width, Y = Top * BootUiCellHeight;
    if (Left > Right || Top > Bottom || Left >= UiScreenWidth || Top >= UiScreenHeight)
        return;
    Width = (min(Right, UiScreenWidth - 1) - Left + 1) * BootUiCellWidth;
    while (*Text && Y < min((Bottom + 1) * BootUiCellHeight, BootUiHeight))
    {
        ULONG Count, TextWidth;
        End = strchr(Text, '\n');
        Count = End ? (ULONG)(End - Text) : (ULONG)strlen(Text);
        TextWidth = min(Width, BootUiTextWidth(Text, BootUiFontSize, Count));
        BootUiText(Left * BootUiCellWidth + (Width - TextWidth) / 2, Y,
                   Text, BootUiFontSize, BOOTUI_TEXT, Width, Count);
        if (!End)
            break;
        Text = End + 1;
        Y += BootUiCellHeight;
    }
    BootUiPresent();
}

static VOID
BootUiDrawStatusText(PCSTR Text)
{
    RtlStringCbCopyA(BootUiStatus, sizeof(BootUiStatus), Text);
}

static VOID
BootUiNoOperation(VOID)
{
}

static ULONG
BootUiReadKey(PBOOLEAN Extended)
{
    ULONG Key;
    while (!MachConsKbHit())
        MachHwIdle();
    Key = MachConsGetCh();
    *Extended = (Key == KEY_EXTENDED);
    if (*Extended)
    {
        Key = MachConsGetCh();
        if (Key == KEY_ESC)
            *Extended = FALSE;
    }
    return Key;
}

static VOID
BootUiMessageBoxCritical(PCSTR Message)
{
    static const CHAR Prompt[] = "Enter, volume button, or tap  Continue";
    ULONG X = 2, Y = 2, I;
    BOOLEAN Extended;
    BOOLEAN StartScreen = UiStartScreen;
    BOOLEAN ShowProgress = UiProgressBar.Show;
    ULONG Key;
    UiStartScreen = FALSE;
    UiProgressBar.Show = FALSE;
    FbConsClearScreen(ATTR(COLOR_WHITE, COLOR_BLACK));
    while (*Message && Y + 3 < UiScreenHeight)
    {
        if (*Message == '\n')
        {
            X = 2;
            ++Y;
        }
        else
        {
            FbConsPutChar((UCHAR)*Message, ATTR(COLOR_WHITE, COLOR_BLACK), X++, Y);
            if (X + 2 >= UiScreenWidth)
            {
                X = 2;
                ++Y;
            }
        }
        ++Message;
    }
    for (I = 0; Prompt[I] && I + 2 < UiScreenWidth; ++I)
        FbConsPutChar(Prompt[I], ATTR(COLOR_WHITE, COLOR_BLACK), I + 2, UiScreenHeight - 2);
    MachVideoSync();
    for (;;)
    {
        MACH_POINTER_STATE Previous;
        if (MachConsKbHit())
        {
            Key = BootUiReadKey(&Extended);
            if (Key == KEY_ENTER || Key == KEY_ESC || Key == KEY_VOLUME_UP || Key == KEY_VOLUME_DOWN)
                break;
        }
        else if (BootUiReadPointer(&Previous) && BootUiPointer.LeftButton && !Previous.LeftButton)
            break;
        MachHwIdle();
    }
    UiStartScreen = StartScreen;
    UiProgressBar.Show = ShowProgress;
}

static ULONG
BootUiParagraph(PCSTR Text, ULONG X, ULONG Y, ULONG Width, ULONG MaxLines, ULONG Skip)
{
    ULONG Lines = 0, Count, Fit, LastSpace, Size = max(14, BootUiFontSize - 2);
    while (*Text)
    {
        Fit = LastSpace = 0;
        for (Count = 0; Text[Count] && Text[Count] != '\n'; ++Count)
        {
            if (BootUiTextWidth(Text, Size, Count + 1) > Width)
                break;
            Fit = Count + 1;
            if (Text[Count] == ' ')
                LastSpace = Count;
        }
        if (Text[Count] && Text[Count] != '\n' && LastSpace)
            Fit = LastSpace;
        if (!Fit && Text[0] != '\n')
            Fit = 1;
        if (Lines >= Skip && Lines - Skip < MaxLines)
            BootUiText(X, Y + (Lines - Skip) * (Size + 8), Text, Size, BOOTUI_TEXT, Width, Fit);
        ++Lines;
        Text += Fit;
        if (*Text == '\n' || *Text == ' ')
            ++Text;
    }
    return Lines;
}

static BOOLEAN
BootUiDialog(PCSTR Message, PCHAR Edit, ULONG Length)
{
    ULONG Width = min(BootUiWidth - 48, 780);
    ULONG Left = (BootUiWidth - Width) / 2;
    ULONG Size = max(14, BootUiFontSize - 2), LineHeight = Size + 8;
    ULONG MaxLines = max(1, (BootUiHeight - 180) / LineHeight);
    ULONG Lines, Visible, Top, PanelHeight, Key, Offset = 0, Cursor = 0, Start = 0;
    BOOLEAN Extended;
    BOOLEAN StartScreen = UiStartScreen;
    BOOLEAN ShowProgress = UiProgressBar.Show;
    BOOLEAN Accept = FALSE, Timer = FALSE, Footer = FALSE;
    LONG Remaining = -1, PressedButton = -1;
    ULONG Second = ArcGetTime()->Second;
    MACH_POINTER_STATE Previous;
    PCHAR Original = NULL;
    if (Edit)
    {
        if (!Length || !memchr(Edit, 0, Length))
            return FALSE;
        Original = FrLdrTempAlloc(Length, 'eUiB');
        if (!Original)
            return FALSE;
        RtlStringCbCopyA(Original, Length, Edit);
        Cursor = (ULONG)strlen(Edit);
    }
    UiStartScreen = FALSE;
    UiProgressBar.Show = FALSE;
    Timer = !Edit && MachSetInputTimer(300);
    while (Timer && !MachInputTimerExpired())
    {
        if (MachConsKbHit())
        {
            MachConsGetCh();
            Timer = MachSetInputTimer(300);
        }
        else
            MachHwIdle();
    }
    MachSetInputTimer(0);
    Timer = FALSE;
    while (!Edit && MachConsKbHit())
        MachConsGetCh();
    BootUiReadPointer(&Previous);
    Lines = BootUiParagraph(Message, 0, 0, Width - 48, 0, 0);
    Visible = min(Lines, MaxLines);
    for (;;)
    {
        ULONG EditY, ButtonY, ButtonWidth = (Width - 64) / 2;
        Footer = Footer || Lines > Visible || Remaining > 0;
        PanelHeight = Visible * LineHeight + (Footer ? LineHeight : 0) + (Edit ? 152 : 112);
        Top = (BootUiHeight - min(PanelHeight, BootUiHeight)) / 2;
        EditY = Top + 40 + Visible * LineHeight;
        ButtonY = Top + PanelHeight - 56;
        BootUiPanel(Left, Top, Width, PanelHeight, 14, 1, BOOTUI_LINE);
        BootUiParagraph(Message, Left + 24, Top + 24, Width - 48, Visible, Offset);
        if (Edit)
        {
            ULONG TextWidth;
            if (Start > Cursor)
                Start = Cursor;
            while (BootUiTextWidth(Edit + Start, BootUiFontSize, Cursor - Start) > Width - 80)
                ++Start;
            BootUiRect(Left + 24, EditY, Width - 48, BootUiFontSize + 20, 6, BOOTUI_FIELD, 255);
            BootUiText(Left + 36, EditY + 8, Edit + Start, BootUiFontSize, BOOTUI_TEXT, Width - 72, MAXULONG);
            TextWidth = BootUiTextWidth(Edit + Start, BootUiFontSize, Cursor - Start);
            BootUiRect(Left + 36 + TextWidth, EditY + 8, 2, BootUiFontSize + 4, 0, BOOTUI_ACCENT, 255);
        }
        BootUiInputLabel();
        BootUiPanel(Left + 24, ButtonY, ButtonWidth, 40, 6, Accept ? 1 : 2, Accept ? BOOTUI_LINE : BOOTUI_ACCENT);
        BootUiText(Left + 40, ButtonY + (40 - Size) / 2 - 2, Edit ? "Cancel" : "Back", Size,
                   BOOTUI_TEXT, ButtonWidth - 32, MAXULONG);
        if (Edit)
        {
            BootUiPanel(Left + 40 + ButtonWidth, ButtonY, ButtonWidth, 40, 6, Accept ? 2 : 1, Accept ? BOOTUI_ACCENT : BOOTUI_LINE);
            BootUiText(Left + 56 + ButtonWidth, ButtonY + (40 - Size) / 2 - 2, "Start", Size,
                       BOOTUI_TEXT, ButtonWidth - 32, MAXULONG);
        }
        if (Remaining > 0)
        {
            CHAR Countdown[80];
            RtlStringCbPrintfA(Countdown, sizeof(Countdown), "%s in %ld seconds",
                               Accept ? "Start" : (Edit ? "Cancel" : "Back"), Remaining);
            BootUiCentered(ButtonY - LineHeight - 4, Countdown, Size, BOOTUI_ACCENT);
        }
        else if (Lines > Visible)
            BootUiCentered(ButtonY - LineHeight - 4, "Up / Down  Scroll message", Size, BOOTUI_MUTED);
        BootUiCursor();
        VidFbPresent(BootUiPixels, Left, Top, Width, PanelHeight);
        MachVideoSync();
        Key = 0;
        Extended = FALSE;
        for (;;)
        {
            if (MachConsKbHit())
            {
                Key = BootUiReadKey(&Extended);
                if (Extended && (Key == KEY_VOLUME_UP || Key == KEY_VOLUME_DOWN))
                {
                    BootUiTabletMode = TRUE;
                    Accept = Edit && !Accept;
                    Remaining = 5;
                    Timer = MachSetInputTimer(1000);
                    Second = ArcGetTime()->Second;
                    Key = 0;
                }
                else
                {
                    BootUiTabletMode = FALSE;
                    Remaining = -1;
                    MachSetInputTimer(0);
                }
                break;
            }
            if (BootUiReadPointer(&Previous))
            {
                LONG Button = -1;
                Remaining = -1;
                MachSetInputTimer(0);
                if (BootUiPointer.Y >= ButtonY && BootUiPointer.Y < ButtonY + 40)
                {
                    if (BootUiPointer.X >= Left + 24 && BootUiPointer.X < Left + 24 + ButtonWidth)
                        Button = 0;
                    if (Edit && BootUiPointer.X >= Left + 40 + ButtonWidth && BootUiPointer.X < Left + Width - 24)
                        Button = 1;
                }
                if (Button >= 0)
                    Accept = Button != 0;
                if (BootUiPointer.LeftButton && !Previous.LeftButton)
                    PressedButton = Button;
                if (!BootUiPointer.LeftButton && Previous.LeftButton)
                {
                    if (Button >= 0 && Button == PressedButton)
                        Key = Button ? KEY_ENTER : KEY_ESC;
                    PressedButton = -1;
                }
                if (BootUiPointer.Wheel)
                {
                    Key = BootUiPointer.Wheel > 0 ? KEY_UP : KEY_DOWN;
                    Extended = TRUE;
                }
                if (BootUiPointer.RightButton && !Previous.RightButton)
                {
                    Key = KEY_ESC;
                    Extended = FALSE;
                }
                break;
            }
            if (Remaining > 0 && (Timer ? MachInputTimerExpired() : ArcGetTime()->Second != Second))
            {
                Second = ArcGetTime()->Second;
                if (!--Remaining)
                    Key = Accept ? KEY_ENTER : KEY_ESC;
                else
                    Timer = MachSetInputTimer(1000);
                break;
            }
            MachHwIdle();
        }
        if (!Extended && (Key == KEY_ENTER || Key == KEY_ESC))
        {
            if (Original)
            {
                if (Key == KEY_ESC)
                    RtlStringCbCopyA(Edit, Length, Original);
                FrLdrTempFree(Original, 'eUiB');
            }
            MachSetInputTimer(0);
            UiStartScreen = StartScreen;
            UiProgressBar.Show = ShowProgress;
            BootUiRect(Left, Top, Width, PanelHeight, 0, BOOTDOOR_BACKGROUND, 255);
            VidFbPresent(BootUiPixels, Left, Top, Width, PanelHeight);
            MachVideoSync();
            return Key == KEY_ENTER;
        }
        if (Extended)
        {
            if (Key == KEY_UP && Offset)
                --Offset;
            if (Key == KEY_DOWN && Offset + Visible < Lines)
                ++Offset;
        }
        if (Edit)
            BmUiEditKey(Edit, Length, &Cursor, Key, Extended);
    }
}

static VOID
BootUiMessageBox(PCSTR Message)
{
    BootUiDialog(Message, NULL, 0);
}

static BOOLEAN
BootUiEditBox(PCSTR Message, PCHAR Edit, ULONG Length)
{
    return BootUiDialog(Message, Edit, Length);
}

static VOID
BootUiSetProgressBarText(PCSTR Text)
{
    RtlStringCbCopyA(BootUiProgressText, sizeof(BootUiProgressText), Text);
}

static VOID
BootUiTickProgressBar(ULONG Progress)
{
    ULONG Width = min(720, BootUiWidth - 64);
    ULONG Left = (BootUiWidth - Width) / 2;
    ULONG Top = BootUiHeight - 100;
    BootUiRect(0, Top - 20, BootUiWidth, 120, 0, BOOTDOOR_BACKGROUND, 255);
    BootUiCentered(Top, BootUiProgressText, max(14, BootUiFontSize - 3), BOOTUI_MUTED);
    BootUiRect(Left, Top + 44, Width, 10, 3, BOOTUI_LINE, 255);
    BootUiRect(Left, Top + 44, Width * min(Progress, 10000) / 10000, 10, 3, BOOTUI_ACCENT, 255);
    BootUiPresentRegion(Top - 20, 120);
}

static VOID
BootUiDrawProgressBar(ULONG Left, ULONG Top, ULONG Right, ULONG Bottom, PCSTR Text)
{
    UiStartScreen = TRUE;
    BootUiBackground(BootUiHeight);
    BootUiPresent();
    UiInitProgressBar(Left, Top, Right, Bottom, Text);
}

static VOID
BootUiDrawProgressBarCenter(PCSTR Text)
{
    BootUiDrawProgressBar(2, UiScreenHeight - 5, UiScreenWidth - 3, UiScreenHeight - 2, Text);
}

static UCHAR
BootUiTextToColor(PCSTR Text)
{
    static const PCSTR Names[] =
    {
        "Black", "Blue", "Green", "Cyan", "Red", "Magenta", "Brown", "Gray",
        "DarkGray", "LightBlue", "LightGreen", "LightCyan", "LightRed", "LightMagenta", "Yellow", "White"
    };
    ULONG I;
    for (I = 0; I < RTL_NUMBER_OF(Names); ++I)
        if (!_stricmp(Text, Names[I]))
            return (UCHAR)I;
    return COLOR_GRAY;
}

static UCHAR
BootUiTextToFillStyle(PCSTR Text)
{
    return ' ';
}

static VOID
BootUiFadeInBackdrop(VOID)
{
    BootUiBackground(BootUiHeight);
    BootUiPresent();
}

static VOID
BootUiRenderMenu(PUI_MENU_INFO Menu, LONG TimeOut, BOOLEAN CanEscape, BOOTUI_MENU_LAYOUT* Layout)
{
    ULONG I, Count = 0, Total, Rank = 0, First, Visible, Row = 0;
    ULONG RowHeight = BootUiFontSize + 30;
    ULONG Left = BOOTUI_MARGIN, Width = BootUiWidth - 2 * Left, Top, Icon, Size;
    ULONG PaneLeft = 0, PaneWidth = 0, PaneHeight, Lines;
    PCSTR Description = NULL;
    CHAR Status[320];
    for (I = 0; I < Menu->MenuItemCount; ++I)
    {
        if (!Menu->MenuItemList[I])
            continue;
        if (I == Menu->SelectedMenuItem)
            Rank = Count;
        ++Count;
    }
    Total = Count;
    Size = max(14, BootUiFontSize - 5);
    Top = BootUiFontSize * 5 + Size;
    Visible = min(Count, max(1, (BootUiHeight - min(BootUiHeight, Top + 124 + Size)) / RowHeight));
    First = Rank >= Visible ? Rank - Visible + 1 : 0;
    if (First + Visible > Count)
        First = Count - Visible;
    if (UiMenuDescriptions)
    {
        PaneWidth = min(440, max(300, BootUiWidth * 3 / 10));
        if (Width >= 440 + BOOTUI_PANE_GAP + PaneWidth)
        {
            Width -= BOOTUI_PANE_GAP + PaneWidth;
            PaneLeft = Left + Width + BOOTUI_PANE_GAP;
            Description = UiMenuDescriptions[Menu->SelectedMenuItem];
        }
        else
            PaneWidth = 0;
    }
    if (Layout && Layout->Valid && Layout->TabletMode == BootUiTabletMode)
    {
        BootUiSetClip(0, 0, 0, 0);
        if (PaneWidth != 0 && Layout->Rank != Rank)
            BootUiInvalidate(PaneLeft, Top, PaneLeft + PaneWidth, BootUiHeight - 110 - Size);
        if (Layout->Rank != Rank && Total > Visible)
            BootUiInvalidate(Left, Top, Left + Width, Top + Visible * RowHeight + 12 + 2 * Size);
        else if (Layout->Rank != Rank)
            BootUiInvalidate(Left, Top + min(Rank, Layout->Rank) * RowHeight, Left + Width,
                             Top + (max(Rank, Layout->Rank) + 1) * RowHeight);
        if (Layout->TimeOut != TimeOut || (TimeOut > 0 && Layout->Rank != Rank))
            BootUiInvalidate(0, BootUiHeight - 114 - Size / 4, BootUiWidth, BootUiHeight - 82);
        if (Layout->PointerVisible != BootUiPointerVisible ||
            Layout->PointerX != BootUiPointer.X || Layout->PointerY != BootUiPointer.Y)
        {
            if (Layout->PointerVisible)
                BootUiInvalidate((LONG)Layout->PointerX - 6, (LONG)Layout->PointerY - 3,
                                 (LONG)Layout->PointerX + 18, (LONG)Layout->PointerY + 21);
            if (BootUiPointerVisible)
                BootUiInvalidate((LONG)BootUiPointer.X - 6, (LONG)BootUiPointer.Y - 3,
                                 (LONG)BootUiPointer.X + 18, (LONG)BootUiPointer.Y + 21);
        }
    }
    if (Layout)
    {
        Layout->Left = Left;
        Layout->Top = Top;
        Layout->Width = Width;
        Layout->RowHeight = RowHeight;
        Layout->First = First;
        Layout->Visible = Visible;
        Layout->Rank = Rank;
        Layout->PointerX = BootUiPointer.X;
        Layout->PointerY = BootUiPointer.Y;
        Layout->TimeOut = TimeOut;
        Layout->Valid = TRUE;
        Layout->PointerVisible = BootUiPointerVisible;
        Layout->TabletMode = BootUiTabletMode;
    }
    BootUiBackground(BootUiHeight);
    BootUiBrand();
    BootUiInputLabel();
    BootUiText(Left, BootUiFontSize * 17 / 4, Menu->MenuHeader, Size, BOOTUI_MUTED, Width, MAXULONG);
    Count = 0;
    for (I = 0; I < Menu->MenuItemCount; ++I)
    {
        PCSTR Item = Menu->MenuItemList[I];
        ULONG Y, TextInset;
        if (!Item)
            continue;
        if (Count++ < First)
            continue;
        if (Row == Visible)
            break;
        Y = Top + Row++ * RowHeight;
        if (I == Menu->SelectedMenuItem)
        {
            BootUiPanel(Left, Y + 3, Width, RowHeight - 8, 9, 2, BOOTUI_ACCENT);
            BootUiIcon(Left + Width - 40, Y + (RowHeight - 24) / 2, 1, BOOTUI_ACCENT);
        }
        else
            BootUiPanel(Left, Y + 3, Width, RowHeight - 8, 9, 1, BOOTUI_LINE);
        Icon = CanEscape ? 1 : 0;
        if (!strcmp(Item, "Startup options") || !strcmp(Item, "Settings"))
            Icon = 1;
        if (!strncmp(Item, "Back", 4))
            Icon = 2;
        if (Menu->MenuItemIcons && Menu->MenuItemIcons[I] == UiMenuIconLiberNT)
        {
            BootUiLogo(Left + 20, Y + (RowHeight - 21) / 2, 2);
            TextInset = 64;
        }
        else if (Menu->MenuItemIcons && Menu->MenuItemIcons[I] == UiMenuIconImage &&
                 UiMenuImages && UiMenuImages[I])
        {
            BootUiImage(Left + 20, Y + (RowHeight - 24) / 2, 24, UiMenuImages[I]);
            TextInset = 64;
        }
        else if (Menu->MenuItemIcons && Menu->MenuItemIcons[I] == UiMenuIconDesktop)
        {
            BootUiIcon(Left + 20, Y + (RowHeight - 24) / 2, 0, BOOTUI_TEXT);
            TextInset = 64;
        }
        else if (Icon)
        {
            BootUiIcon(Left + 20, Y + (RowHeight - 24) / 2, Icon, BOOTUI_TEXT);
            TextInset = 64;
        }
        else
            TextInset = 20;
        BootUiText(Left + TextInset, Y + (RowHeight - BootUiFontSize) / 2 - 4,
                   Item, BootUiFontSize, BOOTUI_TEXT,
                   Width - TextInset - 48, MAXULONG);
    }
    if (Description)
    {
        Lines = BootUiParagraph(Description, 0, 0, PaneWidth - 2 * BOOTUI_PANE_PADDING, 0, 0);
        PaneHeight = 2 * BOOTUI_PANE_PADDING + BootUiFontSize + 14 + Lines * (max(14, BootUiFontSize - 2) + 8);
        PaneHeight = max(PaneHeight, Visible * RowHeight - 6);
        BootUiPanel(PaneLeft, Top + 3, PaneWidth, PaneHeight, 14, 1, BOOTUI_LINE);
        BootUiText(PaneLeft + BOOTUI_PANE_PADDING, Top + 3 + BOOTUI_PANE_PADDING,
                   Menu->MenuItemList[Menu->SelectedMenuItem], BootUiFontSize, BOOTUI_TEXT,
                   PaneWidth - 2 * BOOTUI_PANE_PADDING, MAXULONG);
        BootUiParagraph(Description, PaneLeft + BOOTUI_PANE_PADDING,
                        Top + 3 + BOOTUI_PANE_PADDING + BootUiFontSize + 14,
                        PaneWidth - 2 * BOOTUI_PANE_PADDING, Lines, 0);
    }
    if (Total > Visible)
    {
        RtlStringCbPrintfA(Status, sizeof(Status), "%lu / %lu", Rank + 1,
                          Total);
        BootUiText(Left, Top + Visible * RowHeight + 2, Status, Size, BOOTUI_MUTED, Width, MAXULONG);
    }
    if (TimeOut > 0)
    {
        PCSTR Item = Menu->MenuItemList[Menu->SelectedMenuItem];
        PCSTR Verb = !CanEscape ? "Starting" : "Selecting";
        if (!strcmp(Item, "Startup options") || !strcmp(Item, "Settings") ||
            !strcmp(Item, "Recovery options"))
            Verb = "Opening";
        if (!strncmp(Item, "Boot ", 5))
            RtlStringCbPrintfA(Status, sizeof(Status), "%s in %ld seconds", Item, TimeOut);
        else
            RtlStringCbPrintfA(Status, sizeof(Status), "%s %s in %ld seconds", Verb, Item, TimeOut);
        BootUiText(Left, BootUiHeight - 114, Status, Size, BOOTUI_ACCENT, BootUiWidth - 2 * Left, MAXULONG);
    }
    else if (BootUiStatus[0])
        BootUiText(Left, BootUiHeight - 114, BootUiStatus, Size, BOOTUI_ACCENT, BootUiWidth - 2 * Left, MAXULONG);
    BootUiRect(Left, BootUiHeight - 80, BootUiWidth - 2 * Left, 1, 0, BOOTUI_LINE, 255);
    if (Menu->MenuFooter)
        BootUiText(Left, BootUiHeight - 72, Menu->MenuFooter, Size, BOOTUI_MUTED, BootUiWidth - 2 * Left, MAXULONG);
    BootUiText(Left, BootUiHeight - 40,
                   BootUiTabletMode ? "Volume up / down  Select     Wait 5 seconds to choose" :
                   CanEscape ? "Tap to choose     Up / Down  Select     Enter  Choose     Esc  Back" :
                               "Tap to start     Up / Down  Select     Enter  Start",
                   Size, BOOTUI_MUTED, BootUiWidth - 2 * Left, MAXULONG);
    BootUiCursor();
    BootUiPresent();
    BootUiSetClip(0, 0, BootUiWidth, BootUiHeight);
}

static VOID
BootUiDrawMenu(PUI_MENU_INFO Menu)
{
    BootUiRenderMenu(Menu, -1, TRUE, NULL);
}

static VOID
BootUiShowStartScreen(PCSTR Text, PCSTR Hint)
{
    BootUiSetClip(0, BootUiHeight * BOOTDOOR_TEXT_TOP / BOOTDOOR_SCREEN - 4, BootUiWidth, BootUiHeight);
    BootUiDrawStartScreen(Text, Hint);
    BootUiPresent();
    BootUiSetClip(0, 0, BootUiWidth, BootUiHeight);
}

static VOID
BootUiDrawCountdown(LONG TimeOut)
{
    CHAR Text[80];
    RtlStringCbPrintfA(Text, sizeof(Text), "Starting in %ld %s", TimeOut,
                       TimeOut == 1 ? "second" : "seconds");
    BootUiShowStartScreen(Text, "Press a key, a volume button, or tap to open the boot menu");
}

VOID
GuiShowStartScreen(VOID)
{
    BOOLEAN Ready = BootUiPixels != NULL;
    if (!Ready && !BootUiInitialize())
        return;
    BootUiDrawStartScreen("Starting LiberNT", NULL);
    BootUiPresent();
    if (!Ready)
        BootUiUnInitialize();
}

static ULONG
BootUiMenuHit(PUI_MENU_INFO Menu, BOOTUI_MENU_LAYOUT* Layout, ULONG X, ULONG Y)
{
    ULONG I, Rank = 0, Target;
    if (X < Layout->Left || X >= Layout->Left + Layout->Width ||
        Y < Layout->Top || Y >= Layout->Top + Layout->Visible * Layout->RowHeight)
        return MAXULONG;
    Target = Layout->First + (Y - Layout->Top) / Layout->RowHeight;
    for (I = 0; I < Menu->MenuItemCount; ++I)
        if (Menu->MenuItemList[I] && Rank++ == Target)
            return I;
    return MAXULONG;
}

static VOID
BootUiMoveSelection(PUI_MENU_INFO Menu, BOOLEAN Up)
{
    ULONG I = Menu->SelectedMenuItem;
    do
        I = Up ? (I ? I - 1 : Menu->MenuItemCount - 1) : (I + 1) % Menu->MenuItemCount;
    while (!Menu->MenuItemList[I]);
    Menu->SelectedMenuItem = I;
}

static BOOLEAN
BootUiDisplayMenu(PCSTR Header, PCSTR Footer, PCSTR Items[], ULONG Count,
                  ULONG Default, LONG TimeOut, PULONG Selected, BOOLEAN CanEscape,
                  const UI_MENU_ICON* Icons,
                  UiMenuKeyPressFilterCallback Filter, PVOID Context)
{
    UI_MENU_INFO Menu = {0};
    BOOTUI_MENU_LAYOUT Layout = {0};
    MACH_POINTER_STATE Previous;
    ULONG Key, I, Second, Hit, Pressed = MAXULONG;
    LONG DragY = 0;
    BOOLEAN Extended, Redraw = TRUE, Timer, Dragged = FALSE, Result = TRUE, Busy, Changed;
    if (!Count || !Items)
        return FALSE;
    if (Default >= Count || !Items[Default])
    {
        for (Default = 0; Default < Count && !Items[Default]; ++Default)
            ;
        if (Default == Count)
            return FALSE;
    }
    Menu.MenuHeader = Header;
    Menu.MenuFooter = Footer;
    Menu.MenuItemList = Items;
    Menu.MenuItemIcons = Icons;
    Menu.MenuItemCount = Count;
    Menu.SelectedMenuItem = Default;
    Menu.Context = Context;
    UiProgressBar.Show = FALSE;
    if (TimeOut < 0)
        UiStartScreen = FALSE;
    Second = ArcGetTime()->Second;
    Timer = MachSetInputTimer(TimeOut > 0 ? 1000 : 0);
    for (;;)
    {
        if (Redraw)
        {
            if (UiStartScreen)
                BootUiDrawCountdown(TimeOut);
            else
                BootUiRenderMenu(&Menu, TimeOut, CanEscape, &Layout);
            Redraw = FALSE;
        }
        if (MachConsKbHit())
        {
            Key = BootUiReadKey(&Extended);
            if (Extended && (Key == KEY_VOLUME_UP || Key == KEY_VOLUME_DOWN))
            {
                BootUiTabletMode = TRUE;
                TimeOut = 5;
                if (!UiStartScreen)
                    BootUiMoveSelection(&Menu, Key == KEY_VOLUME_UP);
            }
            else
            {
                BootUiTabletMode = FALSE;
                TimeOut = -1;
            }
            Timer = MachSetInputTimer(TimeOut > 0 ? 1000 : 0);
            Second = ArcGetTime()->Second;
            Redraw = TRUE;
            Pressed = MAXULONG;
            if (UiStartScreen)
            {
                UiStartScreen = FALSE;
                if (!Extended || Key != KEY_F10)
                    continue;
            }
            if (Filter && Extended && Filter(Key, Menu.SelectedMenuItem, Context))
            {
                TimeOut = -1;
                MachSetInputTimer(0);
                Layout.Valid = FALSE;
                continue;
            }
            if (!Extended && Key == KEY_ENTER)
                break;
            if (!Extended && Key == KEY_ESC && CanEscape)
            {
                Result = FALSE;
                break;
            }
            if (!Extended && Key == KEY_TAB)
                BootUiMoveSelection(&Menu, FALSE);
            if (!Extended)
                continue;
            if (Key == KEY_HOME || Key == KEY_END)
            {
                I = Key == KEY_HOME ? 0 : Menu.MenuItemCount - 1;
                while (!Items[I])
                    I = Key == KEY_HOME ? I + 1 : I - 1;
                Menu.SelectedMenuItem = I;
            }
            else if (Key == KEY_UP || Key == KEY_DOWN)
                BootUiMoveSelection(&Menu, Key == KEY_UP);
        }
        else if (BootUiReadPointer(&Previous))
        {
            if (UiStartScreen)
            {
                if (BootUiPointer.LeftButton || BootUiPointer.RightButton)
                {
                    UiStartScreen = FALSE;
                    TimeOut = -1;
                    MachSetInputTimer(0);
                    Redraw = TRUE;
                }
                goto CheckTimeout;
            }
            Redraw = TRUE;
            TimeOut = -1;
            MachSetInputTimer(0);
            if (BootUiPointer.Absolute && !BootUiPointer.LeftButton && Previous.LeftButton)
                Hit = BootUiMenuHit(&Menu, &Layout, Previous.X, Previous.Y);
            else
                Hit = BootUiMenuHit(&Menu, &Layout, BootUiPointer.X, BootUiPointer.Y);
            if (BootUiPointer.RightButton && !Previous.RightButton && CanEscape)
            {
                Result = FALSE;
                break;
            }
            if (BootUiPointer.Wheel)
                BootUiMoveSelection(&Menu, BootUiPointer.Wheel > 0);
            else if (!BootUiPointer.Absolute && Hit != MAXULONG)
                Menu.SelectedMenuItem = Hit;
            if (BootUiPointer.LeftButton && !Previous.LeftButton)
            {
                Pressed = Hit;
                DragY = BootUiPointer.Y;
                Dragged = FALSE;
                if (Hit != MAXULONG)
                    Menu.SelectedMenuItem = Hit;
            }
            else if (BootUiPointer.Absolute && BootUiPointer.LeftButton && Pressed != MAXULONG &&
                     labs((LONG)BootUiPointer.Y - DragY) >= (LONG)Layout.RowHeight)
            {
                BootUiMoveSelection(&Menu, (LONG)BootUiPointer.Y > DragY);
                DragY = BootUiPointer.Y;
                Dragged = TRUE;
            }
            else if (!BootUiPointer.LeftButton && Previous.LeftButton)
            {
                if (!Dragged && Pressed != MAXULONG && Hit == Pressed)
                    break;
                Pressed = MAXULONG;
            }
        }
CheckTimeout:
        if (!TimeOut)
        {
            if (UiStartScreen)
                BootUiShowStartScreen("Starting LiberNT", NULL);
            break;
        }
        if (TimeOut > 0 &&
                 (Timer ? MachInputTimerExpired() : ArcGetTime()->Second != Second))
        {
            Second = ArcGetTime()->Second;
            --TimeOut;
            Timer = MachSetInputTimer(TimeOut > 0 ? 1000 : 0);
            Redraw = TRUE;
        }
        Changed = FALSE;
        Busy = UiMenuIdle && UiMenuIdle(&Menu, &Changed);
        if (Changed)
        {
            Layout.Valid = FALSE;
            Redraw = TRUE;
        }
        if (!Busy && !Redraw)
            MachHwIdle();
    }
    MachSetInputTimer(0);
    if (Result && Selected)
        *Selected = Menu.SelectedMenuItem;
    return Result;
}

const UIVTBL FbGuiVtbl =
{
    BootUiInitialize,
    BootUiUnInitialize,
    BootUiDrawBackdrop,
    BootUiFillArea,
    BootUiDrawShadow,
    BootUiDrawBox,
    BootUiDrawText,
    BootUiDrawText2,
    BootUiDrawCenteredText,
    BootUiDrawStatusText,
    BootUiNoOperation,
    BootUiMessageBox,
    BootUiMessageBoxCritical,
    BootUiDrawProgressBarCenter,
    BootUiDrawProgressBar,
    BootUiSetProgressBarText,
    BootUiTickProgressBar,
    BootUiEditBox,
    BootUiTextToColor,
    BootUiTextToFillStyle,
    BootUiFadeInBackdrop,
    BootUiNoOperation,
    BootUiDisplayMenu,
    BootUiDrawMenu,
};
