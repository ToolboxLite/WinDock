#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <commctrl.h>
#include <shlwapi.h>
#include "spotlight.h"
#include "gdip.h"
#include "icons.h"
#include "index.h"
#include "util.h"
#include "text.h"
#include "theme.h"
#include "appmenu.h"

#define WND_CLASS    L"WinDockSpotlightWnd"
#define TIMER_ANIM   1
#define TIMER_ENTER  2
#define TIMER_WATCH  3
#define ANIM_MS      15
#define ENTER_MS     250
#define MAX_ROWS     8
#define KEY_RGB      RGB(1, 2, 3)      /* the search field is drawn transparent where it has this color */
#define CUE_BANNER   0x1501            /* EM_SETCUEBANNER */



typedef struct IconSlot {
    wchar_t key[MAX_PATH];
    GpImage *img;
    BOOL tried;
} IconSlot;



static HINSTANCE g_inst;
static const LaunchpadHost *g_host;
static HWND g_wnd, g_edit;
static BOOL g_visible, g_dark = TRUE, g_created;
static ULONGLONG g_showTick;
static float g_sc = 1.0f;

/* sizes in pixels */
static int g_m, g_panelW, g_searchH, g_rowH, g_pad, g_radius, g_winW, g_winH, g_winX, g_winY, g_iconPx;

static HDC g_dc;
static HBITMAP g_dib, g_oldBmp;
static void *g_bits;
static GpImage *g_surf, *g_bg, *g_shield;
static GpGraphics *g_gfx;
static HFONT g_fontName, g_fontKind;     /* drawn with GDI, see text.h */
static HFONT g_editFont;
static HBRUSH g_keyBrush;

static IconSlot *g_slots;
static int g_slotCount, g_slotCap;

static int g_hits[MAX_ROWS], g_hitCount, g_sel, g_pending = -1;
static BOOL g_noResult;
static DWORD g_enterTime;
static float g_fade;
static BOOL g_timer;
static ULONGLONG g_lastTick;

#define PAL (*Theme_Get(g_dark))
#define ACCENT ARGB(255, 10, 112, 255)

/* ---------------------------------------------------------------- helpers */

static const wchar_t *KindName(IndexKind k)
{
    switch (k) {
    case IDX_SHORTCUT: return L"快捷方式";
    case IDX_SETTING:  return L"系统设置";
    case IDX_TOOL:     return L"系统工具";
    default:           return L"应用程序";
    }
}

static int PanelH(void)
{
    int rows = g_hitCount ? g_hitCount : (g_noResult ? 1 : 0);
    return g_searchH + (rows ? g_pad + rows * g_rowH + g_pad : 0);
}

static int PanelMaxH(void)
{
    return g_searchH + 2 * g_pad + MAX_ROWS * g_rowH;
}

static void RowRect(int i, float *x, float *y, float *w, float *h)
{
    *x = (float)(g_m + g_pad);
    *y = (float)(g_m + g_searchH + g_pad + i * g_rowH);
    *w = (float)(g_panelW - 2 * g_pad);
    *h = (float)g_rowH;
}

static int RowAt(float mx, float my)
{
    int i;
    for (i = 0; i < g_hitCount; i++) {
        float x, y, w, h;
        RowRect(i, &x, &y, &w, &h);
        if (mx >= x && mx < x + w && my >= y && my < y + h) return i;
    }
    return -1;
}

/* The shield sits at the right end of the selected row. */
static void ShieldRect(int i, float *x, float *y, float *s)
{
    float rx, ry, rw, rh;
    RowRect(i, &rx, &ry, &rw, &rh);
    *s = floorf(18.0f * g_sc);
    *x = rx + rw - 14.0f * g_sc - *s;
    *y = ry + (rh - *s) / 2.0f;
}

static BOOL IsOurWindow(HWND h)
{
    DWORD pid = 0;
    if (!h) return FALSE;
    GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId();
}

/* ---------------------------------------------------------------- icons */

static IconSlot *Slot_Find(const wchar_t *key)
{
    int i;
    for (i = 0; i < g_slotCount; i++) {
        if (_wcsicmp(g_slots[i].key, key) == 0) return &g_slots[i];
    }
    if (g_slotCount == g_slotCap) {
        int cap = g_slotCap ? g_slotCap * 2 : 64;
        IconSlot *grown = (IconSlot *)realloc(g_slots, sizeof(IconSlot) * (size_t)cap);
        if (!grown) return NULL;
        g_slots = grown;
        g_slotCap = cap;
    }
    ZeroMemory(&g_slots[g_slotCount], sizeof(IconSlot));
    wcsncpy(g_slots[g_slotCount].key, key, MAX_PATH - 1);
    return &g_slots[g_slotCount++];
}

static const wchar_t *IconKey(const IndexItem *it)
{
    return it->iconPath ? it->iconPath : it->path;
}

static void Slots_Clear(void)
{
    int i;
    for (i = 0; i < g_slotCount; i++) Icons_Free(g_slots[i].img);
    g_slotCount = 0;
}

/* Loads a few icons for the rows on screen. Returns TRUE when it loaded any. */
static BOOL LoadIcons(int budget)
{
    int i, did = 0;
    for (i = 0; i < g_hitCount && did < budget; i++) {
        const IndexItem *it = Index_At(g_hits[i]);
        IconSlot *s;
        if (!it || !(s = Slot_Find(IconKey(it))) || s->tried) continue;
        s->tried = TRUE;
        s->img = Icons_ForPath(s->key, g_iconPx);
        did++;
    }
    return did > 0;
}

/* ---------------------------------------------------------------- drawing */

static void Surface_Destroy(void)
{
    if (g_gfx) GdipDeleteGraphics(g_gfx);
    if (g_surf) GdipDisposeImage(g_surf);
    g_gfx = NULL;
    g_surf = NULL;
    if (g_dc && g_oldBmp) SelectObject(g_dc, g_oldBmp);
    if (g_dib) DeleteObject(g_dib);
    if (g_dc) DeleteDC(g_dc);
    g_dib = NULL;
    g_dc = NULL;
    g_oldBmp = NULL;
    g_bits = NULL;
}

static BOOL Surface_Create(void)
{
    BITMAPINFO bi;
    HDC screen;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = g_winW;
    bi.bmiHeader.biHeight = -g_winH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    screen = GetDC(NULL);
    g_dc = CreateCompatibleDC(screen);
    g_dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &g_bits, NULL, 0);
    ReleaseDC(NULL, screen);
    if (!g_dc || !g_dib || !g_bits) return FALSE;
    g_oldBmp = (HBITMAP)SelectObject(g_dc, g_dib);
    if (GdipCreateBitmapFromScan0(g_winW, g_winH, g_winW * 4, GDIP_PIXELFORMAT_32PARGB, (BYTE *)g_bits, &g_surf) != 0 ||
        GdipGetImageGraphicsContext(g_surf, &g_gfx) != 0) {
        return FALSE;
    }
    GdipSetSmoothingMode(g_gfx, GDIP_SMOOTHING_ANTIALIAS);
    GdipSetInterpolationMode(g_gfx, GDIP_INTERP_BICUBIC_HQ);
    GdipSetPixelOffsetMode(g_gfx, GDIP_PIXELOFFSET_HQ);
    GdipSetTextRenderingHint(g_gfx, GDIP_TEXT_ANTIALIAS);
    return TRUE;
}

/* The screen behind the panel, blurred, so the panel looks like frosted glass. Taken once, before the window appears. */
static void Background_Capture(void)
{
    HDC scr = GetDC(NULL), mem = CreateCompatibleDC(scr);
    int w = g_panelW, h = PanelMaxH();
    HBITMAP bm = CreateCompatibleBitmap(scr, w, h), old;
    GpImage *shot = NULL, *small = NULL;
    GpGraphics *g = NULL;
    int sw = w / 16, sh = h / 16;

    if (g_bg) {
        GdipDisposeImage(g_bg);
        g_bg = NULL;
    }
    if (sw < 8) sw = 8;
    if (sh < 8) sh = 8;
    old = (HBITMAP)SelectObject(mem, bm);
    BitBlt(mem, 0, 0, w, h, scr, g_winX + g_m, g_winY + g_m, SRCCOPY | CAPTUREBLT);
    SelectObject(mem, old);
    DeleteDC(mem);
    ReleaseDC(NULL, scr);

    if (GdipCreateBitmapFromHBITMAP(bm, NULL, &shot) == 0 && shot &&
        GdipCreateBitmapFromScan0(sw, sh, 0, GDIP_PIXELFORMAT_32PARGB, NULL, &small) == 0 && small) {
        if (GdipGetImageGraphicsContext(small, &g) == 0 && g) {
            GdipSetInterpolationMode(g, GDIP_INTERP_BILINEAR_HQ);
            GdipSetPixelOffsetMode(g, GDIP_PIXELOFFSET_HQ);
            GdipDrawImageRect(g, shot, 0, 0, (float)sw, (float)sh);
            GdipDeleteGraphics(g);
            g = NULL;
        }
        if (GdipCreateBitmapFromScan0(w, h, 0, GDIP_PIXELFORMAT_32PARGB, NULL, &g_bg) == 0 && g_bg &&
            GdipGetImageGraphicsContext(g_bg, &g) == 0 && g) {
            GdipSetInterpolationMode(g, GDIP_INTERP_BICUBIC_HQ);
            GdipSetPixelOffsetMode(g, GDIP_PIXELOFFSET_HQ);
            GdipDrawImageRect(g, small, 0, 0, (float)w, (float)h);
            GdipDeleteGraphics(g);
        }
    }
    if (small) GdipDisposeImage(small);
    if (shot) GdipDisposeImage(shot);
    DeleteObject(bm);
}

static GpPath *RoundRectPath(float x, float y, float w, float h, float r)
{
    GpPath *p = NULL;
    float d = r * 2.0f;
    if (d > w) d = w;
    if (d > h) d = h;
    if (GdipCreatePath(0, &p) != 0 || !p) return NULL;
    GdipAddPathArc(p, x, y, d, d, 180, 90);
    GdipAddPathArc(p, x + w - d, y, d, d, 270, 90);
    GdipAddPathArc(p, x + w - d, y + h - d, d, d, 0, 90);
    GdipAddPathArc(p, x, y + h - d, d, d, 90, 90);
    GdipClosePathFigure(p);
    return p;
}

static void FillRound(float x, float y, float w, float h, float r, UINT32 argb)
{
    GpPath *p = RoundRectPath(x, y, w, h, r);
    GpBrush *br = NULL;
    if (p && GdipCreateSolidFill(argb, &br) == 0) GdipFillPath(g_gfx, br, p);
    if (br) GdipDeleteBrush(br);
    if (p) GdipDeletePath(p);
}

static void DrawText2(const wchar_t *text, float x, float y, float w, float h, HFONT font, int align, UINT32 argb)
{
    Text_Draw(g_bits, g_winW, g_winH, text, (int)floorf(x + 0.5f), (int)floorf(y + 0.5f), (int)floorf(w + 0.5f), (int)floorf(h + 0.5f),
              font, argb, align);
}

static void Present(void)
{
    POINT dst, src = {0, 0};
    SIZE sz;
    BLENDFUNCTION bf;

    dst.x = g_winX;
    dst.y = g_winY;
    sz.cx = g_winW;
    sz.cy = g_winH;
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = (BYTE)(g_fade * 255.0f);
    bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(g_wnd, NULL, &dst, &sz, g_dc, &src, 0, &bf, ULW_ALPHA);
}

static void DrawSearchGlyph(float x, float cy)
{
    float r = 7.5f * g_sc, ccx = x + r, ccy = cy - 2.0f * g_sc;
    GpPen *pen = NULL;
    if (GdipCreatePen1(PAL.glyph, 2.2f * g_sc, GDIP_UNIT_WORLD, &pen) == 0) {
        GdipDrawEllipse(g_gfx, pen, ccx - r, ccy - r, 2.0f * r, 2.0f * r);
        GdipDrawLine(g_gfx, pen, ccx + r * 0.72f, ccy + r * 0.72f, ccx + r * 0.72f + 6.0f * g_sc, ccy + r * 0.72f + 6.0f * g_sc);
        GdipDeletePen(pen);
    }
}
static void Render(void)
{
    float px = (float)g_m, py = (float)g_m, pw = (float)g_panelW, ph = (float)PanelH();
    int i, shadow = (int)(14.0f * g_sc);
    GpPath *panel;
    GpBrush *br = NULL;
    GpPen *pen = NULL;

    if (!g_gfx || !g_dc) return;
    GdipGraphicsClear(g_gfx, 0);

    /* soft shadow: stacked translucent rounded rectangles that grow outwards */
    for (i = shadow; i >= 1; i--) {
        FillRound(px - (float)i, py - (float)i + 6.0f * g_sc, pw + 2.0f * (float)i, ph + 2.0f * (float)i,
                  (float)g_radius + (float)i, ARGB(3, 0, 0, 0));
    }

    panel = RoundRectPath(px, py, pw, ph, (float)g_radius);
    if (panel) {
        GdipSetClipPath(g_gfx, panel, GDIP_COMBINE_REPLACE);
        if (g_bg) GdipDrawImageRect(g_gfx, g_bg, px, py, pw, (float)PanelMaxH());
        if (GdipCreateSolidFill(PAL.tint, &br) == 0) {
            GdipFillRectangle(g_gfx, br, px, py, pw, ph);
            GdipDeleteBrush(br);
        }
        GdipResetClip(g_gfx);
        if (GdipCreatePen1(PAL.border, g_sc, GDIP_UNIT_WORLD, &pen) == 0) {
            GdipDrawPath(g_gfx, pen, panel);
            GdipDeletePen(pen);
        }
        GdipDeletePath(panel);
    }

    DrawSearchGlyph(px + 24.0f * g_sc, py + (float)g_searchH / 2.0f);

    if (g_hitCount || g_noResult) {
        if (GdipCreatePen1(PAL.sep, g_sc, GDIP_UNIT_WORLD, &pen) == 0) {
            GdipDrawLine(g_gfx, pen, px + (float)g_pad, py + (float)g_searchH, px + pw - (float)g_pad, py + (float)g_searchH);
            GdipDeletePen(pen);
        }
    }
    if (g_noResult) {
        float x, y, w, h;
        RowRect(0, &x, &y, &w, &h);
        DrawText2(L"没有找到结果", x + 14.0f * g_sc, y, w - 28.0f * g_sc, h, g_fontName, TEXT_LEFT, PAL.sub);
    }

    for (i = 0; i < g_hitCount; i++) {
        const IndexItem *it = Index_At(g_hits[i]);
        float x, y, w, h, isz = (float)g_iconPx, ix, iy, textX, kindW = 96.0f * g_sc, right;
        BOOL sel = i == g_sel, admin;
        IconSlot *slot;

        if (!it) continue;
        RowRect(i, &x, &y, &w, &h);
        admin = Index_AdminTarget(it) != NULL;
        if (sel) FillRound(x, y + 2.0f * g_sc, w, h - 4.0f * g_sc, 10.0f * g_sc, ACCENT);

        ix = x + floorf(12.0f * g_sc);
        iy = y + floorf((h - isz) / 2.0f);
        slot = Slot_Find(IconKey(it));
        if (slot && slot->img) {
            Icons_Draw(g_gfx, slot->img, ix, iy, isz, isz);
        } else {
            FillRound(ix, iy, isz, isz, isz * 0.22f, sel ? ARGB(70, 255, 255, 255) : PAL.sep);
        }

        right = x + w - 16.0f * g_sc;
        if (sel && admin && g_shield) {
            float sx, sy, ss;
            ShieldRect(i, &sx, &sy, &ss);
            Icons_Draw(g_gfx, g_shield, floorf(sx + 0.5f), floorf(sy + 0.5f), ss, ss);
            right = sx - 8.0f * g_sc;
        }
        textX = ix + isz + 12.0f * g_sc;
        DrawText2(KindName(it->kind), right - kindW, y, kindW, h, g_fontKind, TEXT_RIGHT, sel ? ARGB(205, 255, 255, 255) : PAL.sub);
        DrawText2(it->name, textX, y, right - kindW - textX - 8.0f * g_sc, h, g_fontName, TEXT_LEFT, sel ? ARGB(255, 255, 255, 255) : PAL.text);
    }
    Present();
}

/* ---------------------------------------------------------------- searching and launching */

static void CancelEnter(void)
{
    if (g_pending >= 0) KillTimer(g_wnd, TIMER_ENTER);
    g_pending = -1;
}

static void Search(void)
{
    wchar_t q[128] = L"";
    if (g_edit) GetWindowTextW(g_edit, q, 128);
    CancelEnter();
    g_hitCount = Index_Search(q, g_hits, MAX_ROWS);
    g_noResult = g_hitCount == 0 && q[0] != L'\0' && Index_Count() > 0;
    g_sel = g_hitCount ? 0 : -1;
}

static void Anim_Kick(void)
{
    if (g_timer || !g_wnd) return;
    g_lastTick = GetTickCount64();
    SetTimer(g_wnd, TIMER_ANIM, ANIM_MS, NULL);
    g_timer = TRUE;
}

/* ---------------------------------------------------------------- dragging a result to the dock */

/*
 * A result can be dragged onto the dock to pin it. The panel is small, so the icon that follows the
 * mouse lives in a window of its own, which can leave the panel.
 */
static int g_pressRow = -1;         /* row under the mouse button when it went down */
static POINT g_pressPt;
static BOOL g_rowDrag, g_overDock;
static HWND g_ghost;
static HDC g_ghostDc;
static HBITMAP g_ghostDib, g_ghostOld;
static int g_ghostSz;

static void Ghost_Destroy(void)
{
    if (g_ghost) DestroyWindow(g_ghost);
    if (g_ghostDc && g_ghostOld) SelectObject(g_ghostDc, g_ghostOld);
    if (g_ghostDib) DeleteObject(g_ghostDib);
    if (g_ghostDc) DeleteDC(g_ghostDc);
    g_ghost = NULL;
    g_ghostDc = NULL;
    g_ghostDib = g_ghostOld = NULL;
}

static void Ghost_Move(void)
{
    POINT cur, src = {0, 0}, dst;
    SIZE sz;
    BLENDFUNCTION bf;
    if (!g_ghost) return;
    GetCursorPos(&cur);
    dst.x = cur.x - g_ghostSz / 2;
    dst.y = cur.y - g_ghostSz / 2;
    sz.cx = g_ghostSz;
    sz.cy = g_ghostSz;
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(g_ghost, NULL, &dst, &sz, g_ghostDc, &src, 0, &bf, ULW_ALPHA);
}

static BOOL Ghost_Create(GpImage *icon)
{
    BITMAPINFO bi;
    void *bits = NULL;
    GpImage *surf = NULL;
    GpGraphics *g = NULL;
    HDC screen;

    Ghost_Destroy();
    g_ghostSz = (int)floorf((float)g_iconPx * 1.25f);
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = g_ghostSz;
    bi.bmiHeader.biHeight = -g_ghostSz;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    screen = GetDC(NULL);
    g_ghostDc = CreateCompatibleDC(screen);
    g_ghostDib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, screen);
    if (!g_ghostDc || !g_ghostDib || !bits) {
        Ghost_Destroy();
        return FALSE;
    }
    g_ghostOld = (HBITMAP)SelectObject(g_ghostDc, g_ghostDib);
    if (GdipCreateBitmapFromScan0(g_ghostSz, g_ghostSz, g_ghostSz * 4, GDIP_PIXELFORMAT_32PARGB, (BYTE *)bits, &surf) == 0 && surf &&
        GdipGetImageGraphicsContext(surf, &g) == 0 && g) {
        GdipSetInterpolationMode(g, GDIP_INTERP_BICUBIC_HQ);
        GdipSetPixelOffsetMode(g, GDIP_PIXELOFFSET_HQ);
        GdipGraphicsClear(g, 0);
        Icons_Draw(g, icon, 0.0f, 0.0f, (float)g_ghostSz, (float)g_ghostSz);
    }
    if (g) GdipDeleteGraphics(g);
    if (surf) GdipDisposeImage(surf);
    g_ghost = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                              L"STATIC", L"", WS_POPUP, 0, 0, g_ghostSz, g_ghostSz, NULL, NULL, g_inst, NULL);
    if (!g_ghost) {
        Ghost_Destroy();
        return FALSE;
    }
    Ghost_Move();
    ShowWindow(g_ghost, SW_SHOWNOACTIVATE);
    return TRUE;
}

/* Ends a drag, with or without dropping. */
static void Drag_End(void)
{
    if (g_rowDrag && g_host && g_host->dockDragEnd) g_host->dockDragEnd();
    Ghost_Destroy();
    g_rowDrag = FALSE;
    g_overDock = FALSE;
    g_pressRow = -1;
    if (GetCapture() == g_wnd) ReleaseCapture();
}

/* Whether the result can be pinned: settings pages and tools with fixed arguments cannot. */
static BOOL RowPinnable(const IndexItem *it)
{
    return it && g_host && g_host->pin && g_host->dockDrop && it->kind != IDX_SETTING && !it->args &&
           _wcsnicmp(it->path, L"ms-settings:", 12) != 0;
}

void Spotlight_Hide(void)
{
    Drag_End();
    if (!g_visible) return;
    g_visible = FALSE;
    CancelEnter();
    KillTimer(g_wnd, TIMER_WATCH);
    ShowWindow(g_edit, SW_HIDE);
    ShowWindow(g_wnd, SW_HIDE);
}

BOOL Spotlight_IsVisible(void)
{
    return g_visible;
}

static void LaunchRow(int row, BOOL admin)
{
    int idx;
    if (row < 0 || row >= g_hitCount) return;
    idx = g_hits[row];
    Spotlight_Hide();
    Index_Launch(idx, admin);
}

static void SelectRow(int row)
{
    if (row == g_sel) return;
    g_sel = row;
    Render();
}

static void ShowRowMenu(int row)
{
    const IndexItem *it = Index_At(g_hits[row]);
    wchar_t path[MAX_PATH];
    AppMenuState st;
    POINT pt;
    int cmd;

    if (!it) return;
    wcsncpy(path, it->path, MAX_PATH - 1);
    path[MAX_PATH - 1] = L'\0';
    st.canAdmin = Index_AdminTarget(it) != NULL;
    st.canReveal = Icons_CanReveal(path);
    st.canPin = g_host && g_host->pin && it->kind != IDX_SETTING && !it->args && _wcsnicmp(path, L"ms-settings:", 12) != 0;
    st.pinned = st.canPin && g_host->isPinned && g_host->isPinned(path);
    st.running = FALSE;
    st.activate = FALSE;

    GetCursorPos(&pt);
    cmd = AppMenu_Track(g_wnd, &st, pt, TPM_LEFTALIGN | TPM_TOPALIGN);

    if (cmd == APPMENU_OPEN) {
        LaunchRow(row, FALSE);
    } else if (cmd == APPMENU_ADMIN) {
        LaunchRow(row, TRUE);
    } else if (cmd == APPMENU_REVEAL) {
        Icons_ShowInFolder(path);
        Spotlight_Hide();
    } else if (cmd == APPMENU_PIN && g_host && g_host->pin) {
        g_host->pin(path);
    } else if (cmd == APPMENU_UNPIN && g_host && g_host->unpin) {
        g_host->unpin(path);
    }
    if (g_visible) Render();
}
/* ---------------------------------------------------------------- search field */

static LRESULT CALLBACK EditProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR ref)
{
    (void)id;
    (void)ref;
    if (msg == WM_KEYDOWN) {
        if (wParam != VK_RETURN) CancelEnter();
        switch (wParam) {
        case VK_ESCAPE:
            Spotlight_Hide();
            return 0;
        case VK_RETURN: {
            const IndexItem *it;
            if ((lParam & (1L << 30)) || g_sel < 0 || g_sel >= g_hitCount) return 0;   /* ignore auto-repeat */
            it = Index_At(g_hits[g_sel]);
            if (!it) return 0;
            if (!Index_AdminTarget(it)) {
                LaunchRow(g_sel, FALSE);
            } else if ((GetKeyState(VK_CONTROL) & GetKeyState(VK_SHIFT) & 0x8000) ||
                       (g_pending == g_hits[g_sel] && (DWORD)GetMessageTime() - g_enterTime <= ENTER_MS)) {
                LaunchRow(g_sel, TRUE);                 /* Ctrl+Shift+Enter, or Enter twice quickly */
            } else if (g_pending >= 0) {
                LaunchRow(g_sel, FALSE);
            } else {
                g_pending = g_hits[g_sel];
                g_enterTime = (DWORD)GetMessageTime();
                if (!SetTimer(g_wnd, TIMER_ENTER, ENTER_MS, NULL)) LaunchRow(g_sel, FALSE);
            }
            return 0;
        }
        case VK_DOWN:
            if (g_hitCount) SelectRow((g_sel + 1) % g_hitCount);
            return 0;
        case VK_UP:
            if (g_hitCount) SelectRow((g_sel - 1 + g_hitCount) % g_hitCount);
            return 0;
        }
    } else if (msg == WM_CHAR && (wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == 10)) {
        return 0;   /* no beep */
    }
    return DefSubclassProc(h, msg, wParam, lParam);
}

static void PlaceEdit(void)
{
    int ex = g_winX + g_m + (int)(58.0f * g_sc);
    int eh = (int)(34.0f * g_sc);
    int ey = g_winY + g_m + (g_searchH - eh) / 2;
    int ew = g_panelW - (int)(58.0f * g_sc) - (int)(24.0f * g_sc);
    SetWindowPos(g_edit, HWND_TOPMOST, ex, ey, ew, eh, SWP_NOACTIVATE);
}

/* ---------------------------------------------------------------- window */

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;   /* the search field keeps the keyboard focus */

    case WM_LBUTTONDOWN: {
        int row = RowAt((float)GET_X_LPARAM(lParam), (float)GET_Y_LPARAM(lParam));
        if (row >= 0) {
            g_pressRow = row;
            g_pressPt.x = GET_X_LPARAM(lParam);
            g_pressPt.y = GET_Y_LPARAM(lParam);
            SetCapture(hwnd);
        }
        return 0;
    }

    case WM_MOUSEMOVE: {
        float mx = (float)GET_X_LPARAM(lParam), my = (float)GET_Y_LPARAM(lParam);
        if (g_pressRow >= 0 && g_pressRow < g_hitCount) {
            const IndexItem *it = Index_At(g_hits[g_pressRow]);
            if (!g_rowDrag && RowPinnable(it)) {
                float dx = mx - (float)g_pressPt.x, dy = my - (float)g_pressPt.y;
                if (dx * dx + dy * dy > 36.0f * g_sc * g_sc) {
                    IconSlot *slot = Slot_Find(IconKey(it));
                    SelectRow(g_pressRow);
                    if (slot && slot->img && Ghost_Create(slot->img)) g_rowDrag = TRUE;
                }
            }
            if (g_rowDrag) {
                POINT cur;
                GetCursorPos(&cur);
                Ghost_Move();
                g_overDock = g_host->dockDragOver && g_host->dockDragOver(cur.x, cur.y);
                return 0;
            }
            return 0;           /* button held on a row: the selection stays */
        }
        {
            int row = RowAt(mx, my);
            if (row >= 0) SelectRow(row);
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (g_pressRow >= 0 && (HWND)lParam != hwnd) Drag_End();
        return 0;

    case WM_LBUTTONUP: {
        float mx = (float)GET_X_LPARAM(lParam), my = (float)GET_Y_LPARAM(lParam);
        int row;

        if (g_rowDrag) {
            /* Dropped: on the dock the result is pinned where the gap is open, anywhere else the drag is cancelled. */
            const IndexItem *it = (g_pressRow >= 0 && g_pressRow < g_hitCount) ? Index_At(g_hits[g_pressRow]) : NULL;
            POINT cur;
            GetCursorPos(&cur);
            if (g_overDock && it) {
                wchar_t path[MAX_PATH];
                wcsncpy(path, it->path, MAX_PATH - 1);
                path[MAX_PATH - 1] = L'\0';
                g_host->dockDrop(path, cur.x, cur.y);
            }
            Drag_End();
            if (g_visible) Render();
            return 0;
        }
        Drag_End();             /* a plain click: release the mouse */
        row = RowAt(mx, my);
        if (row >= 0) {
            float sx, sy, ss;
            const IndexItem *it = Index_At(g_hits[row]);
            ShieldRect(row, &sx, &sy, &ss);
            LaunchRow(row, row == g_sel && it && Index_AdminTarget(it) && mx >= sx && mx < sx + ss && my >= sy && my < sy + ss);
        } else if (mx < (float)g_m || mx > (float)(g_m + g_panelW) || my < (float)g_m || my > (float)(g_m + PanelH())) {
            Spotlight_Hide();    /* a click outside the panel */
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        int row = RowAt((float)GET_X_LPARAM(lParam), (float)GET_Y_LPARAM(lParam));
        if (row >= 0) {
            SelectRow(row);
            ShowRowMenu(row);
        }
        return 0;
    }

    case WM_COMMAND:
        if ((HWND)lParam == g_edit && HIWORD(wParam) == EN_CHANGE && g_visible) {
            Search();
            Render();
            Anim_Kick();
        }
        return 0;

    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wParam, PAL.editText);
        SetBkColor((HDC)wParam, KEY_RGB);
        return (LRESULT)g_keyBrush;

    case WM_TIMER:
        if (wParam == TIMER_ANIM) {
            ULONGLONG now = GetTickCount64();
            float dt = (float)(now - g_lastTick) / 1000.0f;
            BOOL changed = FALSE;
            g_lastTick = now;
            if (g_fade < 1.0f) {
                g_fade += dt / 0.12f;
                if (g_fade > 1.0f) g_fade = 1.0f;
                changed = TRUE;
            }
            if (LoadIcons(2)) changed = TRUE;
            if (changed && g_visible) Render();
            if (!changed && g_fade >= 1.0f) {
                KillTimer(hwnd, TIMER_ANIM);
                g_timer = FALSE;
            }
        } else if (wParam == TIMER_ENTER) {
            if (g_pending >= 0 && GetTickCount() - g_enterTime >= ENTER_MS) {
                if (g_sel >= 0 && g_sel < g_hitCount && g_hits[g_sel] == g_pending) LaunchRow(g_sel, FALSE);
                else CancelEnter();
            }
        } else if (wParam == TIMER_WATCH) {
            /* Safety net: close when the focus went to another program without an activation message. */
            HWND fg = GetForegroundWindow();
            if (g_visible && GetTickCount64() - g_showTick > 600 && !IsOurWindow(fg)) Spotlight_Hide();
        }
        return 0;

    case WM_ACTIVATEAPP:
        if (!wParam && g_visible) Spotlight_Hide();    /* another program was activated */
        return 0;

    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void Fonts_Create(void)
{
    if (g_fontName) DeleteObject(g_fontName);
    if (g_fontKind) DeleteObject(g_fontKind);
    g_fontName = Text_CreateFont((int)floorf(16.0f * g_sc + 0.5f), FW_NORMAL);
    g_fontKind = Text_CreateFont((int)floorf(13.0f * g_sc + 0.5f), FW_NORMAL);
}

/* Creates the windows and drawing resources once; later opens only show and hide them. */
static BOOL Ensure(HINSTANCE hInst)
{
    WNDCLASSEXW wc;

    if (g_created) return TRUE;
    g_sc = Util_DpiScale();
    g_m = (int)(28.0f * g_sc);
    g_panelW = (int)(680.0f * g_sc);
    g_searchH = (int)(64.0f * g_sc);
    g_rowH = (int)(50.0f * g_sc);
    g_pad = (int)(10.0f * g_sc);
    g_radius = (int)(18.0f * g_sc);
    g_winW = g_panelW + 2 * g_m;
    g_winH = PanelMaxH() + 2 * g_m;
    g_iconPx = (int)floorf(32.0f * g_sc + 0.5f);

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = WND_CLASS;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return FALSE;

    g_wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WND_CLASS, L"WinDock Search", WS_POPUP,
                            0, 0, 1, 1, NULL, NULL, hInst, NULL);
    if (!g_wnd) return FALSE;
    if (!Surface_Create()) {
        DestroyWindow(g_wnd);
        g_wnd = NULL;
        return FALSE;
    }
    Fonts_Create();

    /* The search field is a real EDIT control, so input methods work. Its background color is a color key,
       which makes it see-through and lets the frosted panel show behind the text. */
    g_keyBrush = CreateSolidBrush(KEY_RGB);
    g_editFont = CreateFontW(-(int)(24.0f * g_sc), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    g_edit = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED, L"EDIT", L"", WS_POPUP | ES_AUTOHSCROLL,
                             0, 0, 10, 10, g_wnd, NULL, hInst, NULL);
    if (g_edit) {
        SetLayeredWindowAttributes(g_edit, KEY_RGB, 0, LWA_COLORKEY);
        SendMessageW(g_edit, WM_SETFONT, (WPARAM)g_editFont, TRUE);
        SendMessageW(g_edit, CUE_BANNER, TRUE, (LPARAM)L"搜索应用、设置，支持拼音");
        SetWindowSubclass(g_edit, EditProc, 1, 0);
    }
    g_shield = Icons_Shield((int)floorf(18.0f * g_sc));
    g_created = TRUE;
    return g_edit != NULL;
}

void Spotlight_Show(HINSTANCE hInst, const LaunchpadHost *host)
{
    RECT work;
    HWND fg;
    DWORD ft, me;
    BOOL attached;

    g_host = host;
    if (g_visible) {
        SetFocus(g_edit);
        return;
    }
    g_inst = hInst;
    if (!Ensure(hInst)) return;

    g_dark = Theme_IsDark();
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    g_winX = work.left + (work.right - work.left - g_winW) / 2;
    g_winY = work.top + (int)((float)(work.bottom - work.top) * 0.2f) - g_m;
    if (g_slotCount > 400) Slots_Clear();

    SetWindowTextW(g_edit, L"");
    Search();
    Background_Capture();      /* before our windows are on screen */
    g_fade = 0.0f;
    Render();
    PlaceEdit();
    ShowWindow(g_wnd, SW_SHOWNA);
    ShowWindow(g_edit, SW_SHOW);

    /* A hotkey press does not always give this program the foreground, so borrow the input of the current one. */
    fg = GetForegroundWindow();
    ft = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
    me = GetCurrentThreadId();
    attached = ft && ft != me && AttachThreadInput(ft, me, TRUE);
    SetForegroundWindow(g_edit);
    if (attached) AttachThreadInput(ft, me, FALSE);
    SetFocus(g_edit);

    g_visible = TRUE;
    g_showTick = GetTickCount64();
    SetTimer(g_wnd, TIMER_WATCH, 250, NULL);
    Anim_Kick();
}

void Spotlight_Toggle(HINSTANCE hInst, const LaunchpadHost *host)
{
    HWND fg = GetForegroundWindow();
    if (g_visible && (fg == g_edit || fg == g_wnd)) Spotlight_Hide();
    else Spotlight_Show(hInst, host);
}

void Spotlight_OnIndexChanged(void)
{
    if (!g_visible) return;
    Search();
    Render();
    Anim_Kick();
}

void Spotlight_Shutdown(void)
{
    Spotlight_Hide();
    if (g_edit) DestroyWindow(g_edit);
    if (g_wnd) DestroyWindow(g_wnd);
    g_edit = g_wnd = NULL;
    Slots_Clear();
    free(g_slots);
    g_slots = NULL;
    g_slotCap = 0;
    Icons_Free(g_shield);
    g_shield = NULL;
    Surface_Destroy();
    if (g_bg) GdipDisposeImage(g_bg);
    g_bg = NULL;
    if (g_fontName) DeleteObject(g_fontName);
    if (g_fontKind) DeleteObject(g_fontKind);
    g_fontName = g_fontKind = NULL;
    if (g_editFont) DeleteObject(g_editFont);
    if (g_keyBrush) DeleteObject(g_keyBrush);
    g_editFont = NULL;
    g_keyBrush = NULL;
    g_created = FALSE;
}
