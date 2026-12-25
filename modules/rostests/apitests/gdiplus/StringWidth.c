/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Check that drawn strings end where GdipMeasureString says they do
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <apitest.h>
#include <wingdi.h>
#include <winuser.h>
#include <objidl.h>
#include <gdiplus.h>

#define WIDTH 900
#define HEIGHT 64

/* Returns the column after the last one with light pixels */
static INT GetInkEnd(const DWORD *Bits)
{
    INT x, y;

    for (x = WIDTH - 1; x >= 0; x--)
    {
        for (y = 0; y < HEIGHT; y++)
        {
            if (((Bits[y * WIDTH + x] >> 8) & 0xFF) > 90)
                return x + 1;
        }
    }
    return 0;
}

static void CheckString(const WCHAR *FamilyName, REAL Size, INT Style, const WCHAR *Text, BOOL Screen)
{
    BITMAPINFO Info = { { sizeof(BITMAPINFOHEADER), WIDTH, -HEIGHT, 1, 32, BI_RGB } };
    static DWORD Bits[WIDTH * HEIGHT];
    RectF Layout = { 0.0f, 0.0f, 0.0f, 0.0f }, Bounds;
    GpGraphics *Graphics = NULL;
    GpBitmap *Bitmap = NULL;
    GpFontFamily *Family = NULL;
    GpSolidFill *Brush = NULL;
    GpFont *Font = NULL;
    HBITMAP DdbBitmap = NULL;
    HDC ScreenDc, Dc;
    GpStatus Status;
    INT End, Width, Tolerance;

    if (GdipCreateFontFamilyFromName(FamilyName, NULL, &Family) != Ok)
    {
        skip("No font %s\n", wine_dbgstr_w(FamilyName));
        return;
    }
    ScreenDc = GetDC(NULL);
    Dc = CreateCompatibleDC(ScreenDc);
    memset(Bits, 0, sizeof(Bits));

    /* GDI draws the letters on the bitmap of a screen, GDI+ draws them on a bitmap of its own */
    if (Screen)
    {
        DdbBitmap = CreateCompatibleBitmap(ScreenDc, WIDTH, HEIGHT);
        SelectObject(Dc, DdbBitmap);
        Status = GdipCreateFromHDC(Dc, &Graphics);
    }
    else
    {
        GdipCreateBitmapFromScan0(WIDTH, HEIGHT, WIDTH * 4, PixelFormat32bppARGB, (BYTE *)Bits, &Bitmap);
        Status = GdipGetImageGraphicsContext((GpImage *)Bitmap, &Graphics);
    }
    ok(Status == Ok, "No graphics: %d\n", Status);

    GdipGraphicsClear(Graphics, 0xFF000000);
    GdipCreateSolidFill(0xFFFFFFFF, &Brush);
    Status = GdipCreateFont(Family, Size, Style, UnitPoint, &Font);
    ok(Status == Ok, "GdipCreateFont returned %d\n", Status);
    Status = GdipMeasureString(Graphics, Text, -1, Font, &Layout, NULL, &Bounds, NULL, NULL);
    ok(Status == Ok, "GdipMeasureString returned %d\n", Status);
    Status = GdipDrawString(Graphics, Text, -1, Font, &Layout, NULL, (GpBrush *)Brush);
    ok(Status == Ok, "GdipDrawString returned %d\n", Status);
    GdipDeleteGraphics(Graphics);
    if (Screen)
    {
        GdiFlush();
        GetDIBits(ScreenDc, DdbBitmap, 0, HEIGHT, Bits, &Info, DIB_RGB_COLORS);
    }

    /* Smoothing may touch one pixel more, and Windows 11 draws some underlines up to 4 pixels too far */
    End = GetInkEnd(Bits);
    Width = (INT)Bounds.Width;
    Tolerance = (Style & FontStyleUnderline) ? 4 : 2;
    ok(End > 0, "%s %d, style %d: nothing was drawn\n", wine_dbgstr_w(FamilyName), (INT)Size, Style);
    ok(End <= Width + Tolerance, "%s %d, style %d, %s: %s ends at %d, measured %d\n", wine_dbgstr_w(FamilyName), (INT)Size,
       Style, Screen ? "screen" : "bitmap", wine_dbgstr_w(Text), End, Width);

    GdipDeleteFont(Font);
    GdipDeleteBrush((GpBrush *)Brush);
    GdipDeleteFontFamily(Family);
    if (Bitmap)
        GdipDisposeImage((GpImage *)Bitmap);
    DeleteDC(Dc);
    if (DdbBitmap)
        DeleteObject(DdbBitmap);
    ReleaseDC(NULL, ScreenDc);
}

START_TEST(StringWidth)
{
    static const WCHAR *Families[] = { L"Tahoma", L"Arial", L"Microsoft Sans Serif", L"Source Sans Pro" };
    static const REAL Sizes[] = { 8.0f, 9.0f, 11.0f, 16.0f };
    static const INT Styles[] = { FontStyleRegular, FontStyleBold, FontStyleBold | FontStyleUnderline };
    static const WCHAR *Texts[] =
    {
        L"Cleaning: Windows, on T:  -  free now: 1.4 GB",
        L"The disk is only read, never written",
        L"WWWWWWWWWWmmmmmmmmm",
        L"1 2 3 4 5 6 7 8 9 A B C D E F G H",
    };
    struct GdiplusStartupInput Input = { 1, NULL, FALSE, FALSE };
    ULONG_PTR Token;
    UINT f, s, t, i;

    ok(GdiplusStartup(&Token, &Input, NULL) == Ok, "GdiplusStartup failed\n");
    for (f = 0; f < ARRAYSIZE(Families); f++)
        for (s = 0; s < ARRAYSIZE(Sizes); s++)
            for (t = 0; t < ARRAYSIZE(Styles); t++)
                for (i = 0; i < ARRAYSIZE(Texts); i++)
                {
                    CheckString(Families[f], Sizes[s], Styles[t], Texts[i], FALSE);
                    CheckString(Families[f], Sizes[s], Styles[t], Texts[i], TRUE);
                }
    GdiplusShutdown(Token);
}
