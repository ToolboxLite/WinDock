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
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include "launchpad.h"
#include "gdip.h"
#include "icons.h"
#include "index.h"
#include "util.h"
#include "text.h"
#include "appmenu.h"

#define WND_CLASS     L"WinDockLaunchpadWnd"
#define TIMER_ANIM    1
#define ANIM_MS       15
#define MAX_APPS      4000
#define CUE_BANNER    0x1501        /* EM_SETCUEBANNER */



typedef struct App {
    wchar_t name[128];
    wchar_t path[MAX_PATH];     /* .lnk file, or "shell:AppsFolder\<AppUserModelId>" for Store apps */
    BOOL store;
    BOOL tried;                 /* icon lookup was attempted */
    GpImage *icon;
} App;

typedef struct AppList {
    App *items;
    int count, cap;
} AppList;

static HINSTANCE g_inst;
static const LaunchpadHost *g_host;
static HWND g_wnd, g_edit;
static RECT g_mon;
static int g_w, g_h;
static float g_sc;

static HDC g_dc;
static HBITMAP g_dib, g_oldBmp;
static void *g_bits;
static GpImage *g_surf, *g_bg;
static GpGraphics *g_gfx;
static HFONT g_fontLabel, g_fontBig;     /* drawn with GDI, see text.h */
static HFONT g_editFont;
static HBRUSH g_editBrush;

/* The app list outlives the window: it is shown at once on the next open, and refreshed when a scan finds changes. */
static AppList g_list;
static int *g_vis;              /* indexes into g_list.items that match the search */
static int g_visCount;
static BOOL g_loaded;           /* there is a list to show */

static float g_cellW, g_cellH, g_iconSz, g_gridLeft, g_gridTop;
static int g_cols, g_rows, g_perPage, g_pages, g_page, g_iconPx;
static float g_scroll, g_fade;
static int g_hover = -1;
static int g_sel = -1;          /* app picked with the arrow keys (index into g_vis), or -1 */
static int g_dockSel = -1;      /* dock app picked with the arrow keys, or -1 */
static int g_navCol;            /* grid column the selection left from, to come back to it */
static int g_pressCell = -1;    /* app under the mouse button when it went down */
static BOOL g_appDrag;          /* that app is being dragged towards the dock */
static POINT g_dragPt;          /* where the dragged app is, in launchpad coordinates */
static BOOL g_overDock;         /* the dragged app is over the dock */
static BOOL g_timer;
static ULONGLONG g_lastTick;
static int g_wheel;

/* mouse dragging of the pages */
static BOOL g_down, g_drag;
static POINT g_downPt;
static float g_dragStartScroll, g_velocity, g_lastMoveX;
static ULONGLONG g_lastMoveTick;

/* ---------------------------------------------------------------- the app list, taken from the search index */

static BOOL ShouldSkip(const wchar_t *name)
{
    static const wchar_t *const words[] = {
        L"uninstall", L"卸载", L"readme", L"help", L"帮助", L"说明", L"手册", L"website", L"官网",
        L"documentation", L"release notes", L"license", L"更新日志"
    };
    size_t i;
    for (i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        if (StrStrIW(name, words[i])) return TRUE;
    }
    return FALSE;
}

static void List_Add(AppList *l, const wchar_t *name, const wchar_t *path, BOOL store)
{
    App *a;
    if (!name[0] || l->count >= MAX_APPS) return;
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 256;
        App *grown = (App *)realloc(l->items, sizeof(App) * (size_t)cap);
        if (!grown) return;
        l->items = grown;
        l->cap = cap;
    }
    a = &l->items[l->count++];
    ZeroMemory(a, sizeof(*a));
    wcsncpy(a->name, name, 127);
    wcsncpy(a->path, path, MAX_PATH - 1);
    a->store = store;
}

static int CompareApps(const void *a, const void *b)
{
    const App *x = (const App *)a, *y = (const App *)b;
    int r = CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, x->name, -1, y->name, -1) - CSTR_EQUAL;
    return r ? r : _wcsicmp(x->path, y->path);
}

/* Sorts by name and keeps one entry per name. */
static void List_SortUnique(AppList *l)
{
    int i, out = 0;
    if (l->count == 0) return;
    qsort(l->items, (size_t)l->count, sizeof(App), CompareApps);
    for (i = 0; i < l->count; i++) {
        if (out > 0 && _wcsicmp(l->items[out - 1].name, l->items[i].name) == 0) continue;
        l->items[out++] = l->items[i];
    }
    l->count = out;
}

/* Programs from the index: what Windows lists as apps, plus Start menu shortcuts that start a program. Desktop shortcuts, settings pages and tools stay in the search only. */
static void BuildFromIndex(AppList *l)
{
    int i;
    for (i = 0; i < Index_Count(); i++) {
        const IndexItem *it = Index_At(i);
        if (!it->appList || ShouldSkip(it->name)) continue;
        List_Add(l, it->name, it->path, _wcsnicmp(it->path, L"shell:", 6) == 0);
    }
    List_SortUnique(l);
}
static void List_FreeIcons(AppList *l)
{
    int i;
    for (i = 0; i < l->count; i++) Icons_Free(l->items[i].icon);
}

static BOOL List_Same(const AppList *a, const AppList *b)
{
    int i;
    if (a->count != b->count) return FALSE;
    for (i = 0; i < a->count; i++) {
        if (a->items[i].store != b->items[i].store || wcscmp(a->items[i].name, b->items[i].name) != 0 ||
            wcscmp(a->items[i].path, b->items[i].path) != 0) {
            return FALSE;
        }
    }
    return TRUE;
}

/* ---------------------------------------------------------------- grid */

static void Grid_Compute(void)
{
    float areaTop = 150.0f * g_sc, areaBottom = (float)g_h - 90.0f * g_sc, area;

    g_cellW = floorf(160.0f * g_sc);
    g_cellH = floorf(150.0f * g_sc);
    g_iconSz = floorf(88.0f * g_sc + 0.5f);
    g_cols = (int)(((float)g_w - 120.0f * g_sc) / g_cellW);
    if (g_cols > 7) g_cols = 7;
    if (g_cols < 1) g_cols = 1;
    area = areaBottom - areaTop;
    g_rows = (int)(area / g_cellH);
    if (g_rows > 5) g_rows = 5;
    if (g_rows < 1) g_rows = 1;
    g_perPage = g_cols * g_rows;
    g_gridLeft = floorf(((float)g_w - (float)g_cols * g_cellW) / 2.0f);
    g_gridTop = floorf(areaTop + (area - (float)g_rows * g_cellH) / 2.0f);
    g_iconPx = (int)g_iconSz;      /* the icon is requested at exactly the size it is drawn */
    if (g_iconPx > 256) g_iconPx = 256;
}

/* Picks one of the dock's apps (-1 for none). The dock shows it as if it were hovered. */
static void Dock_Pick(int ord)
{
    if (ord == g_dockSel) return;
    g_dockSel = ord;
    if (g_host && g_host->dockSelect) g_host->dockSelect(ord);
}

static void Filter_Apply(void)
{
    wchar_t text[128] = L"";
    int i;

    if (g_edit) GetWindowTextW(g_edit, text, 128);
    g_visCount = 0;
    for (i = 0; i < g_list.count; i++) {
        if (text[0] && !Index_NameMatches(g_list.items[i].name, text)) continue;     /* name, pinyin and keyword aliases, like the search */
        g_vis[g_visCount++] = i;
    }
    g_pages = g_visCount ? (g_visCount + g_perPage - 1) / g_perPage : 1;
    g_page = 0;
    g_scroll = 0;
    g_hover = -1;
    g_sel = -1;
    Dock_Pick(-1);
}

static void Cell_Origin(int v, float *x, float *y)
{
    int p = v / g_perPage, k = v % g_perPage;
    *x = g_gridLeft + (float)(k % g_cols) * g_cellW + floorf(((float)p - g_scroll) * (float)g_w + 0.5f);
    *y = g_gridTop + (float)(k / g_cols) * g_cellH;
}

static int Cell_At(float mx, float my)
{
    float off = ((float)g_page - g_scroll) * (float)g_w;
    float lx = mx - off - g_gridLeft, ly = my - g_gridTop;
    int c, r, v;

    if (lx < 0 || ly < 0) return -1;
    c = (int)(lx / g_cellW);
    r = (int)(ly / g_cellH);
    if (c >= g_cols || r >= g_rows) return -1;
    v = g_page * g_perPage + r * g_cols + c;
    return v < g_visCount ? v : -1;
}

static float DotsY(void)
{
    return (float)g_h - 52.0f * g_sc;
}

/* Index of the page dot under the point, or -1. */
static int Dot_At(float mx, float my)
{
    float spacing = 26.0f * g_sc, left = ((float)g_w - (float)(g_pages - 1) * spacing) / 2.0f;
    int i;

    if (g_pages < 2 || fabsf(my - DotsY()) > 14.0f * g_sc) return -1;
    for (i = 0; i < g_pages; i++) {
        if (fabsf(mx - (left + (float)i * spacing)) <= spacing / 2.0f) return i;
    }
    return -1;
}

/* ---------------------------------------------------------------- drawing */

static void Surface_Destroy(void)
{
    if (g_gfx) GdipDeleteGraphics(g_gfx);
    if (g_surf) GdipDisposeImage(g_surf);
    if (g_bg) GdipDisposeImage(g_bg);
    g_gfx = NULL;
    g_surf = g_bg = NULL;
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
    bi.bmiHeader.biWidth = g_w;
    bi.bmiHeader.biHeight = -g_h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    screen = GetDC(NULL);
    g_dc = CreateCompatibleDC(screen);
    g_dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &g_bits, NULL, 0);
    ReleaseDC(NULL, screen);
    if (!g_dc || !g_dib || !g_bits) return FALSE;
    g_oldBmp = (HBITMAP)SelectObject(g_dc, g_dib);
    if (GdipCreateBitmapFromScan0(g_w, g_h, g_w * 4, GDIP_PIXELFORMAT_32PARGB, (BYTE *)g_bits, &g_surf) != 0 ||
        GdipGetImageGraphicsContext(g_surf, &g_gfx) != 0) {
        return FALSE;
    }
    GdipSetSmoothingMode(g_gfx, GDIP_SMOOTHING_ANTIALIAS);
    GdipSetInterpolationMode(g_gfx, GDIP_INTERP_BICUBIC_HQ);
    GdipSetPixelOffsetMode(g_gfx, GDIP_PIXELOFFSET_HQ);
    GdipSetTextRenderingHint(g_gfx, GDIP_TEXT_ANTIALIAS);
    return TRUE;
}

/*
 * Copies the screen, shrinks it and stretches it back for a cheap blur, then darkens it.
 * Done once, before the launchpad window is shown, so the dock and desktop are in the picture.
 */
static void Background_Create(void)
{
    HDC scr = GetDC(NULL), mem = CreateCompatibleDC(scr);
    HBITMAP bm = CreateCompatibleBitmap(scr, g_w, g_h), old;
    GpImage *shot = NULL, *small = NULL;
    GpGraphics *g = NULL;
    int sw = g_w / 18, sh = g_h / 18;
    GpBrush *dim = NULL;

    if (sw < 8) sw = 8;
    if (sh < 8) sh = 8;
    old = (HBITMAP)SelectObject(mem, bm);
    BitBlt(mem, 0, 0, g_w, g_h, scr, g_mon.left, g_mon.top, SRCCOPY | CAPTUREBLT);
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
        if (GdipCreateBitmapFromScan0(g_w, g_h, 0, GDIP_PIXELFORMAT_32PARGB, NULL, &g_bg) == 0 && g_bg &&
            GdipGetImageGraphicsContext(g_bg, &g) == 0 && g) {
            GdipSetInterpolationMode(g, GDIP_INTERP_BICUBIC_HQ);
            GdipSetPixelOffsetMode(g, GDIP_PIXELOFFSET_HQ);
            GdipDrawImageRect(g, small, 0, 0, (float)g_w, (float)g_h);
            if (GdipCreateSolidFill(ARGB(120, 12, 14, 24), &dim) == 0) {
                GdipFillRectangle(g, dim, 0, 0, (float)g_w, (float)g_h);
                GdipDeleteBrush(dim);
            }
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

static void DrawLabelText(const wchar_t *text, float x, float y, float w, float h, HFONT font, UINT32 argb)
{
    Text_Draw(g_bits, g_w, g_h, text, (int)floorf(x + 0.5f), (int)floorf(y + 0.5f), (int)floorf(w + 0.5f), (int)floorf(h + 0.5f),
              font, argb, TEXT_CENTER);
}

static void Present(void)
{
    POINT dst, src = {0, 0};
    SIZE sz;
    BLENDFUNCTION bf;

    dst.x = g_mon.left;
    dst.y = g_mon.top;
    sz.cx = g_w;
    sz.cy = g_h;
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = (BYTE)(g_fade * 255.0f);
    bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(g_wnd, NULL, &dst, &sz, g_dc, &src, 0, &bf, ULW_ALPHA);
}

static void DrawCell(int v)
{
    const App *a = &g_list.items[g_vis[v]];
    float x, y, ix, iy;

    Cell_Origin(v, &x, &y);
    if (x > (float)g_w || x + g_cellW < 0) return;

    if (v == g_hover || v == g_sel) FillRound(x + 6.0f * g_sc, y + 2.0f * g_sc, g_cellW - 12.0f * g_sc, g_cellH - 4.0f * g_sc,
                                18.0f * g_sc, ARGB(v == g_sel ? 72 : 48, 255, 255, 255));
    ix = x + floorf((g_cellW - g_iconSz) / 2.0f);      /* whole pixels keep the icons sharp */
    iy = y + floorf(8.0f * g_sc);
    if (a->icon) {
        Icons_Draw(g_gfx, a->icon, ix, iy, g_iconSz, g_iconSz);
    }
    else FillRound(ix, iy, g_iconSz, g_iconSz, g_iconSz * 0.22f, ARGB(60, 255, 255, 255));

    {
        float lx = x + 4.0f * g_sc, ly = iy + g_iconSz + 8.0f * g_sc, lw = g_cellW - 8.0f * g_sc, lh = 24.0f * g_sc;
        DrawLabelText(a->name, lx + g_sc, ly + g_sc, lw, lh, g_fontLabel, ARGB(150, 0, 0, 0));
        DrawLabelText(a->name, lx, ly, lw, lh, g_fontLabel, ARGB(255, 255, 255, 255));
    }
    if (g_host && g_host->isPinned && g_host->isPinned(a->path)) {
        float r = 2.6f * g_sc;
        GpBrush *br = NULL;
        if (GdipCreateSolidFill(ARGB(210, 255, 255, 255), &br) == 0) {
            GdipFillEllipse(g_gfx, br, x + g_cellW / 2.0f - r, y + g_cellH - 9.0f * g_sc, 2.0f * r, 2.0f * r);
            GdipDeleteBrush(br);
        }
    }
}

static void Render(void)
{
    int p0, p, k;

    if (!g_gfx || !g_dc) return;
    if (g_bg) {
        GdipDrawImageRect(g_gfx, g_bg, 0, 0, (float)g_w, (float)g_h);
    } else {
        GdipGraphicsClear(g_gfx, ARGB(255, 28, 30, 42));
    }

    if (!g_loaded) {
        DrawLabelText(L"正在加载应用…", 0, (float)g_h / 2.0f - 20.0f * g_sc, (float)g_w, 40.0f * g_sc, g_fontBig, ARGB(230, 255, 255, 255));
    } else if (g_visCount == 0) {
        DrawLabelText(L"没有找到应用", 0, (float)g_h / 2.0f - 20.0f * g_sc, (float)g_w, 40.0f * g_sc, g_fontBig, ARGB(230, 255, 255, 255));
    } else {
        p0 = (int)floorf(g_scroll);
        for (p = p0; p <= p0 + 1; p++) {
            if (p < 0 || p >= g_pages) continue;
            for (k = 0; k < g_perPage; k++) {
                int v = p * g_perPage + k;
                if (v >= g_visCount) break;
                DrawCell(v);
            }
        }
        if (g_appDrag && g_pressCell >= 0 && g_pressCell < g_visCount) {
            const App *a = &g_list.items[g_vis[g_pressCell]];
            if (a->icon) {
                float s = g_iconSz * 0.9f;
                Icons_Draw(g_gfx, a->icon, (float)g_dragPt.x - s / 2.0f, (float)g_dragPt.y - s / 2.0f, s, s);
            }
        }
        if (g_pages > 1) {
            float spacing = 26.0f * g_sc, left = ((float)g_w - (float)(g_pages - 1) * spacing) / 2.0f, r = 5.0f * g_sc;
            int i, cur = (int)floorf(g_scroll + 0.5f);
            for (i = 0; i < g_pages; i++) {
                GpBrush *br = NULL;
                float cx = left + (float)i * spacing;
                if (GdipCreateSolidFill(i == cur ? ARGB(255, 255, 255, 255) : ARGB(90, 255, 255, 255), &br) == 0) {
                    GdipFillEllipse(g_gfx, br, cx - r, DotsY() - r, 2.0f * r, 2.0f * r);
                    GdipDeleteBrush(br);
                }
            }
        }
    }
    Present();
}

/* ---------------------------------------------------------------- animation and icon loading */

static void Anim_Kick(void)
{
    if (g_timer || !g_wnd) return;
    g_lastTick = GetTickCount64();
    SetTimer(g_wnd, TIMER_ANIM, ANIM_MS, NULL);
    g_timer = TRUE;
}

/* Loads a few icons, starting at the current page. Returns TRUE when it loaded any. */
static BOOL LoadIcons(int budget)
{
    int start = g_page * g_perPage, i, did = 0;
    for (i = 0; i < g_visCount && did < budget; i++) {
        App *a = &g_list.items[g_vis[(start + i) % g_visCount]];
        if (a->tried) continue;
        a->tried = TRUE;
        a->icon = Icons_ForPath(a->path, g_iconPx);
        did++;
    }
    return did > 0;
}

static void OnAnim(void)
{
    ULONGLONG now = GetTickCount64();
    float dt = (float)(now - g_lastTick) / 1000.0f;
    BOOL changed = FALSE, more = FALSE;

    if (dt > 0.05f) dt = 0.05f;
    g_lastTick = now;

    if (g_fade < 1.0f) {
        g_fade += dt / 0.18f;
        if (g_fade > 1.0f) g_fade = 1.0f;
        changed = TRUE;
    }
    if (!g_drag && fabsf(g_scroll - (float)g_page) > 0.001f) {
        g_scroll += ((float)g_page - g_scroll) * (1.0f - expf(-dt * 14.0f));
        if (fabsf(g_scroll - (float)g_page) < 0.002f) g_scroll = (float)g_page;
        changed = TRUE;
    }
    if (g_loaded && LoadIcons(2)) {
        changed = TRUE;
        more = TRUE;
    }
    if (changed) Render();
    if (!changed && !more && !g_drag && g_fade >= 1.0f) {
        KillTimer(g_wnd, TIMER_ANIM);
        g_timer = FALSE;
    }
}

static void SetPage(int page)
{
    if (page < 0) page = 0;
    if (page >= g_pages) page = g_pages - 1;
    if (page == g_page) return;
    g_page = page;
    g_hover = -1;
    Anim_Kick();
}

/* Takes over a freshly built list and keeps the icons already loaded for apps that are still there. Frees nl. */
static BOOL MergeList(AppList *nl)
{
    int i, j;
    BOOL changed = !g_loaded || !List_Same(&g_list, nl);

    if (changed) {
        for (i = 0; i < nl->count; i++) {
            for (j = 0; j < g_list.count; j++) {
                if ((g_list.items[j].icon || g_list.items[j].tried) && wcscmp(g_list.items[j].path, nl->items[i].path) == 0) {
                    nl->items[i].icon = g_list.items[j].icon;
                    nl->items[i].tried = g_list.items[j].tried;
                    g_list.items[j].icon = NULL;
                    break;
                }
            }
        }
        List_FreeIcons(&g_list);
        free(g_list.items);
        g_list = *nl;
    } else {
        free(nl->items);
    }
    free(nl);
    return changed;
}

/* The index found new or removed apps while the launchpad is open: update the grid, staying on the same page. */
void Launchpad_OnIndexChanged(void)
{
    AppList *nl;
    int keep;

    if (!g_wnd) return;
    nl = (AppList *)calloc(1, sizeof(AppList));
    if (!nl) return;
    BuildFromIndex(nl);
    if (!MergeList(nl) && g_loaded) return;

    free(g_vis);
    g_vis = (int *)malloc(sizeof(int) * (size_t)(g_list.count + 1));
    g_loaded = g_list.count > 0;
    if (g_vis) {
        keep = g_page;
        Filter_Apply();
        g_page = keep < g_pages ? keep : g_pages - 1;
        g_scroll = (float)g_page;
    } else {
        g_visCount = 0;
    }
    Render();
    Anim_Kick();
}
/* ---------------------------------------------------------------- actions */

static void LaunchApp(int v, BOOL admin)
{
    wchar_t path[MAX_PATH];
    if (v < 0 || v >= g_visCount) return;
    wcscpy(path, g_list.items[g_vis[v]].path);
    Launchpad_Close();
    Util_Launch(path, NULL, admin);
}

static void ShowAppMenu(int v)
{
    wchar_t path[MAX_PATH];
    AppMenuState st;
    POINT pt;
    int cmd;
    const App *a = &g_list.items[g_vis[v]];

    wcsncpy(path, a->path, MAX_PATH - 1);
    path[MAX_PATH - 1] = L'\0';
    st.canAdmin = !a->store;
    st.canReveal = Icons_CanReveal(path);
    st.canPin = g_host && g_host->pin;
    st.pinned = g_host && g_host->isPinned && g_host->isPinned(path);
    st.running = FALSE;
    st.activate = TRUE;

    GetCursorPos(&pt);
    cmd = AppMenu_Track(g_wnd, &st, pt, TPM_LEFTALIGN | TPM_TOPALIGN);

    if (cmd == APPMENU_OPEN) {
        LaunchApp(v, FALSE);
    } else if (cmd == APPMENU_ADMIN) {
        LaunchApp(v, TRUE);
    } else if (cmd == APPMENU_REVEAL) {
        Icons_ShowInFolder(path);
        Launchpad_Close();
    } else if (cmd == APPMENU_PIN && g_host && g_host->pin) {
        g_host->pin(path);
    } else if (cmd == APPMENU_UNPIN && g_host && g_host->unpin) {
        g_host->unpin(path);
    }
    if (g_wnd) Render();
}
/* ---------------------------------------------------------------- search box */

/*
 * Arrow keys pick an app: through the grid (left and right go one app, up and down one row, across pages),
 * and from the bottom of the grid down into the dock's apps and back. Left and right keep moving the text
 * cursor until an app is picked. Returns TRUE when the key was used.
 */
static BOOL NavKey(WPARAM vk)
{
    int n = g_visCount, dockN = (g_host && g_host->dockCount) ? g_host->dockCount() : 0;

    if (vk != VK_UP && vk != VK_DOWN && vk != VK_LEFT && vk != VK_RIGHT) return FALSE;
    if (!g_loaded) return FALSE;

    if (g_dockSel >= 0) {
        if (vk == VK_LEFT) {
            if (g_dockSel > 0) Dock_Pick(g_dockSel - 1);
        } else if (vk == VK_RIGHT) {
            if (g_dockSel < dockN - 1) Dock_Pick(g_dockSel + 1);
        } else if (vk == VK_UP && n > 0) {
            int base = g_page * g_perPage, r, v = -1;
            for (r = g_rows - 1; r >= 0 && v < 0; r--) {
                int c = base + r * g_cols + g_navCol;
                if (c < n) v = c;
            }
            Dock_Pick(-1);
            g_sel = v >= 0 ? v : n - 1;
        }
    } else if (g_sel < 0) {
        if (vk == VK_LEFT || vk == VK_RIGHT) return FALSE;      /* text cursor */
        if (vk == VK_DOWN) {
            if (n > 0) g_sel = g_page * g_perPage;
            else if (dockN > 0) Dock_Pick(0);
        }
    } else {
        int k = g_sel % g_perPage, r = k / g_cols, c = k % g_cols;
        if (vk == VK_LEFT) {
            if (g_sel > 0) g_sel--;
        } else if (vk == VK_RIGHT) {
            if (g_sel < n - 1) g_sel++;
        } else if (vk == VK_UP) {
            if (r > 0) g_sel -= g_cols;
        } else if (r + 1 < g_rows && g_sel + g_cols < n) {      /* down */
            g_sel += g_cols;
        } else if (dockN > 0) {
            int ord = (c * dockN + g_cols / 2) / g_cols;        /* the dock app below this column */
            g_navCol = c;
            g_sel = -1;
            Dock_Pick(ord < dockN ? ord : dockN - 1);
        }
    }
    g_hover = -1;
    if (g_sel >= 0) SetPage(g_sel / g_perPage);
    Render();
    return TRUE;
}

static LRESULT CALLBACK EditProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR ref)
{
    (void)id;
    (void)ref;
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_ESCAPE) {
            PostMessageW(g_wnd, WM_CLOSE, 0, 0);
            return 0;
        }
        if (wParam == VK_RETURN) {
            if (g_dockSel >= 0 && g_host && g_host->dockActivate) {
                int ord = g_dockSel;
                g_host->dockActivate(ord);
                Launchpad_Close();
            } else {
                LaunchApp(g_sel >= 0 ? g_sel : (g_hover >= 0 ? g_hover : g_page * g_perPage), FALSE);
            }
            return 0;
        }
        if (NavKey(wParam)) return 0;
        if (wParam == VK_NEXT) {
            SetPage(g_page + 1);
            return 0;
        }
        if (wParam == VK_PRIOR) {
            SetPage(g_page - 1);
            return 0;
        }
    } else if (msg == WM_CHAR && (wParam == VK_RETURN || wParam == VK_ESCAPE)) {
        return 0;   /* no beep */
    }
    return DefSubclassProc(h, msg, wParam, lParam);
}

static void CreateSearchBox(void)
{
    int w = (int)(280.0f * g_sc), h = (int)(36.0f * g_sc);
    int x = g_mon.left + (g_w - w) / 2, y = g_mon.top + (int)(64.0f * g_sc);
    RECT inner;

    g_editBrush = CreateSolidBrush(RGB(70, 72, 86));
    g_editFont = CreateFontW(-(int)(18.0f * g_sc), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    g_edit = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"EDIT", L"", WS_POPUP | WS_VISIBLE | ES_AUTOHSCROLL | ES_CENTER,
                             x, y, w, h, g_wnd, NULL, g_inst, NULL);
    if (!g_edit) return;
    SendMessageW(g_edit, WM_SETFONT, (WPARAM)g_editFont, TRUE);
    SendMessageW(g_edit, CUE_BANNER, TRUE, (LPARAM)L"搜索");
    SetRect(&inner, (int)(14.0f * g_sc), (int)(8.0f * g_sc), w - (int)(14.0f * g_sc), h);
    SendMessageW(g_edit, EM_SETRECTNP, 0, (LPARAM)&inner);
    SetWindowRgn(g_edit, CreateRoundRectRgn(0, 0, w + 1, h + 1, h, h), TRUE);
    SetWindowSubclass(g_edit, EditProc, 1, 0);
}

/* ---------------------------------------------------------------- window */

static void EndDrag(BOOL commit)
{
    if (g_appDrag) {
        g_appDrag = FALSE;
        g_overDock = FALSE;
        if (g_host && g_host->dockDragEnd) g_host->dockDragEnd();
        Render();
    }
    if (g_drag && commit) {
        float moved = g_scroll - (float)g_page;
        int target = g_page;
        if (moved > 0.15f || g_velocity < -0.6f) target = g_page + 1;       /* dragged or flicked to the left */
        else if (moved < -0.15f || g_velocity > 0.6f) target = g_page - 1;
        if (target < 0) target = 0;
        if (target >= g_pages) target = g_pages - 1;
        g_page = target;
    }
    g_down = FALSE;
    g_drag = FALSE;
    if (GetCapture() == g_wnd) ReleaseCapture();
    Anim_Kick();
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_LBUTTONDOWN:
        g_down = TRUE;
        g_drag = FALSE;
        g_downPt.x = GET_X_LPARAM(lParam);
        g_downPt.y = GET_Y_LPARAM(lParam);
        g_dragStartScroll = g_scroll;
        g_pressCell = Cell_At((float)g_downPt.x, (float)g_downPt.y);
        g_lastMoveX = (float)g_downPt.x;
        g_lastMoveTick = GetTickCount64();
        g_velocity = 0.0f;
        SetCapture(hwnd);
        return 0;

    case WM_MOUSEMOVE: {
        float mx = (float)GET_X_LPARAM(lParam), my = (float)GET_Y_LPARAM(lParam);
        if (g_down) {
            float dx = mx - (float)g_downPt.x, dy = my - (float)g_downPt.y;
            ULONGLONG now = GetTickCount64();
            /* Pulling an app (mostly vertically, or on a single page) picks it up to drop it on the dock; sideways swipes the pages. */
            if (!g_drag && !g_appDrag && g_pressCell >= 0 && g_pressCell < g_visCount &&
                (fabsf(dx) > 8.0f * g_sc || fabsf(dy) > 8.0f * g_sc) && (g_pages < 2 || fabsf(dy) >= fabsf(dx))) {
                g_appDrag = TRUE;
                g_hover = -1;
                g_sel = -1;
                Dock_Pick(-1);
            }
            if (g_appDrag) {
                g_dragPt.x = (LONG)mx;
                g_dragPt.y = (LONG)my;
                g_overDock = g_host && g_host->dockDragOver && g_host->dockDragOver(g_mon.left + (int)mx, g_mon.top + (int)my);
                Render();
                return 0;
            }
            if (!g_drag && g_pages > 1 && fabsf(dx) > 8.0f * g_sc) {
                g_drag = TRUE;
                g_hover = -1;
                Anim_Kick();
            }
            if (g_drag) {
                float s = g_dragStartScroll - dx / (float)g_w;
                if (s < -0.25f) s = -0.25f;
                if (s > (float)(g_pages - 1) + 0.25f) s = (float)(g_pages - 1) + 0.25f;
                g_scroll = s;
                if (now > g_lastMoveTick) g_velocity = (mx - g_lastMoveX) / (float)(now - g_lastMoveTick);
                g_lastMoveX = mx;
                g_lastMoveTick = now;
                Render();
            }
        } else {
            int v = Cell_At(mx, my);
            if (v != g_hover) {
                g_hover = v;
                g_sel = -1;                 /* the mouse takes over from the keyboard */
                Dock_Pick(-1);
                Render();
            }
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        float mx = (float)GET_X_LPARAM(lParam), my = (float)GET_Y_LPARAM(lParam);
        int v, dot;
        BOOL wasDrag = g_drag;

        if (!g_down) return 0;
        if (g_appDrag) {
            /* Dropped: on the dock it is pinned there, anywhere else the drag is cancelled. */
            wchar_t path[MAX_PATH];
            BOOL over = g_overDock;
            int cell = g_pressCell;
            path[0] = L'\0';
            if (cell >= 0 && cell < g_visCount) wcsncpy(path, g_list.items[g_vis[cell]].path, MAX_PATH - 1);
            path[MAX_PATH - 1] = L'\0';
            /* Pin first: the dock still has the gap open that shows where the app goes. */
            if (over && path[0] && g_host && g_host->dockDrop) g_host->dockDrop(path, g_mon.left + (int)mx, g_mon.top + (int)my);
            EndDrag(FALSE);
            Render();
            return 0;
        }
        if (wasDrag && GetTickCount64() - g_lastMoveTick > 120) g_velocity = 0.0f;   /* held still before letting go */
        EndDrag(TRUE);
        if (wasDrag) return 0;
        v = Cell_At(mx, my);
        dot = Dot_At(mx, my);
        if (v >= 0) LaunchApp(v, FALSE);
        else if (dot >= 0) SetPage(dot);
        else Launchpad_Close();   /* a click on empty space closes it, like on macOS */
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (g_down && (HWND)lParam != hwnd) EndDrag(FALSE);
        return 0;

    case WM_RBUTTONUP: {
        int v = Cell_At((float)GET_X_LPARAM(lParam), (float)GET_Y_LPARAM(lParam));
        if (v >= 0) ShowAppMenu(v);
        return 0;
    }

    case WM_MOUSEWHEEL:
        g_wheel += GET_WHEEL_DELTA_WPARAM(wParam);
        while (g_wheel >= WHEEL_DELTA) {
            SetPage(g_page - 1);
            g_wheel -= WHEEL_DELTA;
        }
        while (g_wheel <= -WHEEL_DELTA) {
            SetPage(g_page + 1);
            g_wheel += WHEEL_DELTA;
        }
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) Launchpad_Close();
        else NavKey(wParam);
        return 0;

    case WM_COMMAND:
        if ((HWND)lParam == g_edit && HIWORD(wParam) == EN_CHANGE && g_loaded && g_vis) {
            Filter_Apply();
            Render();
            Anim_Kick();
        }
        return 0;

    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wParam, RGB(255, 255, 255));
        SetBkColor((HDC)wParam, RGB(70, 72, 86));
        return (LRESULT)g_editBrush;

    case WM_TIMER:
        if (wParam == TIMER_ANIM) OnAnim();
        return 0;

    case WM_ACTIVATEAPP:
        if (!wParam && g_wnd) Launchpad_Close();   /* another program was activated */
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_ANIM);
        g_timer = FALSE;
        g_down = g_drag = FALSE;
        Dock_Pick(-1);
        g_sel = -1;
        free(g_vis);               /* the app list itself is kept for the next open */
        g_vis = NULL;
        g_visCount = 0;
        Surface_Destroy();
        if (g_fontLabel) DeleteObject(g_fontLabel);
        if (g_fontBig) DeleteObject(g_fontBig);
        g_fontLabel = g_fontBig = NULL;
        if (g_editFont) DeleteObject(g_editFont);
        if (g_editBrush) DeleteObject(g_editBrush);
        g_editFont = NULL;
        g_editBrush = NULL;
        g_edit = NULL;     /* destroyed together with its owner */
        g_wnd = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void Fonts_Create(void)
{
    if (g_fontLabel) DeleteObject(g_fontLabel);
    if (g_fontBig) DeleteObject(g_fontBig);
    g_fontLabel = Text_CreateFont((int)floorf(14.0f * g_sc + 0.5f), FW_NORMAL);
    g_fontBig = Text_CreateFont((int)floorf(22.0f * g_sc + 0.5f), FW_NORMAL);
}

void Launchpad_Show(HINSTANCE hInst, const LaunchpadHost *host)
{
    WNDCLASSEXW wc;
    MONITORINFO mi;

    if (g_wnd) return;
    g_inst = hInst;
    g_host = host;
    g_sc = Util_DpiScale();

    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi)) return;
    g_mon = mi.rcMonitor;
    g_w = g_mon.right - g_mon.left;
    g_h = g_mon.bottom - g_mon.top;

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = WND_CLASS;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;

    g_fade = 0.0f;
    g_page = 0;
    g_scroll = 0.0f;
    g_hover = -1;
    g_wheel = 0;
    g_visCount = 0;
    g_pages = 1;
    g_down = g_drag = FALSE;

    Grid_Compute();
    Fonts_Create();
    Background_Create();   /* must happen before our window covers the screen */
    if (!Surface_Create()) {
        Surface_Destroy();
        return;
    }

    /* The list comes from the index, which is already in memory; icons loaded earlier are kept. */
    {
        AppList *nl = (AppList *)calloc(1, sizeof(AppList));
        if (nl) {
            BuildFromIndex(nl);
            MergeList(nl);
        }
    }
    g_loaded = g_list.count > 0;
    g_vis = (int *)malloc(sizeof(int) * (size_t)(g_list.count + 1));
    if (!g_vis) {
        Surface_Destroy();
        return;
    }

    g_wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WND_CLASS, L"WinDock Launchpad", WS_POPUP,
                            g_mon.left, g_mon.top, g_w, g_h, NULL, NULL, hInst, NULL);
    if (!g_wnd) {
        free(g_vis);
        g_vis = NULL;
        Surface_Destroy();
        return;
    }
    CreateSearchBox();
    Filter_Apply();
    Render();
    ShowWindow(g_wnd, SW_SHOW);
    SetForegroundWindow(g_wnd);
    UpdateWindow(g_wnd);
    if (g_edit) SetFocus(g_edit);
    Anim_Kick();
}

void Launchpad_Close(void)
{
    if (g_wnd) DestroyWindow(g_wnd);
}

BOOL Launchpad_IsVisible(void)
{
    return g_wnd != NULL;
}

void Launchpad_Shutdown(void)
{
    Launchpad_Close();
    List_FreeIcons(&g_list);
    free(g_list.items);
    g_list.items = NULL;
    g_list.count = g_list.cap = 0;
}
