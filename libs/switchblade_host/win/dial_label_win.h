// Rotated dial text goes through the existing tintable icon atlas. Keep the
// mask grayscale so subpixel color is never rotated into the desktop surface.
#pragma once
#include "../../ui/dial_label.h"
#include <math.h>
#include <windows.h>

static bool sbw_dial_label(const uint8_t *bytes, uint32_t len, SbDialLabel label,
                           uint8_t weight, uint32_t w, uint32_t h, uint8_t *dst) {
    if (len <= 10u || len > 512u || w == 0u || h == 0u || w > 256u || h > 256u) return false;
    wchar_t text[512];
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)bytes + 10,
                                     (int)len - 10, text, 512);
    if (count < 1) return false;
    HDC dc = CreateCompatibleDC(NULL);
    if (!dc) return false;
    BITMAPINFO bi = {0};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = (LONG)w;
    bi.bmiHeader.biHeight = -(LONG)h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HBITMAP bitmap = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HFONT font = CreateFontW(-(int)round(h * label.relative_size), 0, 0, 0,
                             weight >= 2 ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    bool ok = false;
    if (bitmap && bits && font) {
        HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
        HGDIOBJ old_font = SelectObject(dc, font);
        memset(bits, 0, w * h * 4u);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        SIZE extent = {0};
        if (GetTextExtentPoint32W(dc, text, count, &extent) && extent.cx > 0 && SetGraphicsMode(dc, GM_ADVANCED)) {
            double fit = fmin(1.0, 0.92 * w / extent.cx);
            float x = (float)(cos(label.radians) * fit), y = (float)(sin(label.radians) * fit);
            XFORM matrix = { x, y, -y, x, (float)w * 0.5f, (float)h * 0.5f };
            if (SetWorldTransform(dc, &matrix) && TextOutW(dc, -extent.cx / 2, -extent.cy / 2, text, count)) {
                GdiFlush();
                for (uint32_t i = 0; i < w * h; i++) {
                    memset(dst + 4u * i, ((const uint8_t *)bits)[4u * i], 4);
                }
                ok = true;
            }
        }
        SelectObject(dc, old_font);
        SelectObject(dc, old_bitmap);
    }
    if (font) DeleteObject(font);
    if (bitmap) DeleteObject(bitmap);
    DeleteDC(dc);
    return ok;
}
