#include <string.h>
#include "text.h"

/* Scratch surface the text is rendered into. UI thread only. */
static HDC g_dc;
static HBITMAP g_dib, g_old;
static DWORD *g_px;
static int g_cap_w, g_cap_h;

static BOOL Scratch_Dc(void)
{
    if (!g_dc) g_dc = CreateCompatibleDC(NULL);
    return g_dc != NULL;
}

static BOOL Scratch_Ensure(int w, int h)
{
    BITMAPINFO bi;
    void *bits = NULL;
    HBITMAP dib;
    int nw = w > g_cap_w ? w : g_cap_w, nh = h > g_cap_h ? h : g_cap_h;

    if (!Scratch_Dc()) return FALSE;
    if (g_dib && w <= g_cap_w && h <= g_cap_h) return TRUE;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = nw;
    bi.bmiHeader.biHeight = -nh;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dib = CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        return FALSE;
    }
    if (g_dib) {
        SelectObject(g_dc, g_old);
        DeleteObject(g_dib);
    }
    g_old = (HBITMAP)SelectObject(g_dc, dib);
    g_dib = dib;
    g_px = (DWORD *)bits;
    g_cap_w = nw;
    g_cap_h = nh;
    return TRUE;
}

HFONT Text_CreateFont(int px, int weight)
{
    return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
}

int Text_Width(HFONT font, const wchar_t *text)
{
    SIZE sz = {0, 0};
    HGDIOBJ old;
    if (!font || !text || !text[0] || !Scratch_Dc()) return 0;
    old = SelectObject(g_dc, font);
    GetTextExtentPoint32W(g_dc, text, (int)wcslen(text), &sz);
    SelectObject(g_dc, old);
    return sz.cx;
}

int Text_Height(HFONT font)
{
    TEXTMETRICW tm;
    HGDIOBJ old;
    if (!font || !Scratch_Dc()) return 0;
    old = SelectObject(g_dc, font);
    ZeroMemory(&tm, sizeof(tm));
    GetTextMetricsW(g_dc, &tm);
    SelectObject(g_dc, old);
    return tm.tmHeight;
}

void Text_Draw(void *bits, int surfW, int surfH, const wchar_t *text, int x, int y, int w, int h,
               HFONT font, UINT32 argb, int align)
{
    DWORD *dst = (DWORD *)bits;
    HGDIOBJ oldFont;
    RECT rc;
    UINT flags = DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;
    int x0, y0, x1, y1, yy, xx;
    int sa = (int)(argb >> 24), sr = (int)((argb >> 16) & 0xFF), sg = (int)((argb >> 8) & 0xFF), sb = (int)(argb & 0xFF);

    if (!bits || !text || !text[0] || !font || w <= 0 || h <= 0 || sa == 0) return;
    x0 = x < 0 ? 0 : x;
    y0 = y < 0 ? 0 : y;
    x1 = x + w > surfW ? surfW : x + w;
    y1 = y + h > surfH ? surfH : y + h;
    if (x0 >= x1 || y0 >= y1) return;
    if (!Scratch_Ensure(w, h)) return;

    for (yy = 0; yy < h; yy++) memset(g_px + (size_t)yy * (size_t)g_cap_w, 0, (size_t)w * 4);
    rc.left = 0;
    rc.top = 0;
    rc.right = w;
    rc.bottom = h;
    flags |= align == TEXT_CENTER ? DT_CENTER : (align == TEXT_RIGHT ? DT_RIGHT : DT_LEFT);
    oldFont = SelectObject(g_dc, font);
    SetBkMode(g_dc, TRANSPARENT);
    SetTextColor(g_dc, RGB(255, 255, 255));
    DrawTextW(g_dc, text, -1, &rc, flags);
    SelectObject(g_dc, oldFont);
    GdiFlush();

    /*
     * ClearType gives one coverage value per color channel (the text was drawn white on black), which
     * triples the horizontal resolution and keeps small Chinese strokes sharp. Each channel is blended with
     * its own coverage. The surface behind the text is opaque or nearly so, so this stays correct for
     * premultiplied pixels. With ClearType off all three coverages are equal and it is plain grayscale.
     */
    for (yy = y0; yy < y1; yy++) {
        const DWORD *s = g_px + (size_t)(yy - y) * (size_t)g_cap_w + (size_t)(x0 - x);
        DWORD *d = dst + (size_t)yy * (size_t)surfW + (size_t)x0;
        for (xx = x0; xx < x1; xx++, s++, d++) {
            DWORD c = *s, p;
            int cr = (int)((c >> 16) & 0xFF), cg = (int)((c >> 8) & 0xFF), cb = (int)(c & 0xFF);
            int ar, ag, ab, aa;
            if (!(cr | cg | cb)) continue;
            ar = cr * sa / 255;
            ag = cg * sa / 255;
            ab = cb * sa / 255;
            aa = (ar + ag + ab) / 3;
            p = *d;
            *d = ((DWORD)(aa + (int)(p >> 24) * (255 - aa) / 255) << 24) |
                 ((DWORD)((sr * ar) / 255 + (int)((p >> 16) & 0xFF) * (255 - ar) / 255) << 16) |
                 ((DWORD)((sg * ag) / 255 + (int)((p >> 8) & 0xFF) * (255 - ag) / 255) << 8) |
                 (DWORD)((sb * ab) / 255 + (int)(p & 0xFF) * (255 - ab) / 255);
        }
    }
}
void Text_Shutdown(void)
{
    if (g_dc && g_old) SelectObject(g_dc, g_old);
    if (g_dib) DeleteObject(g_dib);
    if (g_dc) DeleteDC(g_dc);
    g_dc = NULL;
    g_dib = g_old = NULL;
    g_px = NULL;
    g_cap_w = g_cap_h = 0;
}
