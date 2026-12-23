/*
 * The dock window: a layered, always-on-top window drawn with GDI+ into a premultiplied
 * 32-bit surface. Icons magnify under the cursor, bounce on launch, and can be dragged to
 * reorder or off the dock to remove. Files dropped on the dock are pinned or opened.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <appmodel.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include "dock.h"
#include "launchpad.h"
#include "config.h"
#include "icons.h"
#include "hotkey.h"
#include "index.h"
#include "organizer.h"
#include "spotlight.h"
#include "util.h"
#include "text.h"
#include "theme.h"
#include "appmenu.h"
#include "resource.h"

#define MUTEX_NAME      L"Local\\WinDock_SingleInstance"
#define TIMER_ANIM      1
#define TIMER_POLL      2
#define ANIM_MS         15
#define POLL_MS         50
#define BOUNCE_MS       1100
#define PI_F            3.14159265f

#define MAX_ITEMS       (CONFIG_MAX_PINNED + 4)

enum {
    IDM_OPEN = 100, IDM_SHOW_IN_FOLDER, IDM_REMOVE,
    IDM_ORGANIZE, IDM_UNDO_ORGANIZE, IDM_OPEN_ORGANIZED,
    IDM_OPEN_TRASH, IDM_EMPTY_TRASH, IDM_PICK_APPS, IDM_RESET,
    IDM_SIZE_S = 110, IDM_SIZE_M, IDM_SIZE_L,
    IDM_ZOOM_OFF = 120, IDM_ZOOM_M, IDM_ZOOM_L,
    IDM_AUTOHIDE = 130, IDM_AUTOSTART, IDM_EXIT, IDM_QUIT_APP, IDM_RUN_ADMIN, IDM_HOTKEY, IDM_RESCAN,
    IDM_THEME_SYSTEM = 140, IDM_THEME_DARK, IDM_THEME_LIGHT,
    IDM_DOCK_ON = 150, IDM_SEARCH_ON
};

#define WM_TRAY         (WM_APP + 30)   /* tray icon callback, shown while the dock is turned off */
#define TRAY_ID         1

typedef enum ItemKind { ITEM_APP = 0, ITEM_SEP, ITEM_TRASH, ITEM_APPS } ItemKind;

typedef struct DockItem {
    ItemKind kind;
    wchar_t path[MAX_PATH];     /* pinned file, folder or shortcut */
    wchar_t target[MAX_PATH];   /* program used to detect that the app is running, or empty */
    wchar_t label[96];
    GpImage *icon;              /* exactly the resting size, drawn 1:1 so it is as sharp as on the desktop */
    GpImage *iconBig;           /* the fully magnified size */
    BOOL running;
    float scale;                /* current magnification, 1 = none */
    float x, w;                 /* layout: left edge and width in window coordinates */
    float shift, velocity;      /* animated displacement from the current slot */
    ULONGLONG bounceStart;      /* tick count of the launch bounce, 0 = none */
} DockItem;

typedef struct Metrics {
    float b;        /* icon size in pixels */
    float padH, padV, gap, sepW, shelfH, radius, range, margin;
} Metrics;

static HINSTANCE g_inst;
static HWND g_hwnd;
static BOOL g_embedded;
static DockSettings g_cfg;
static DockItem g_items[MAX_ITEMS];
static int g_count, g_pinned;

static float g_sc = 1.0f;
static Metrics g_m;
static RECT g_work, g_mon;           /* work area and the primary monitor */
static int g_winW, g_winH, g_cachePx, g_basePx;   /* icon bitmap sizes: largest (zoomed) and resting */
static float g_shelfX, g_shelfW;

static HDC g_memDC;
static HBITMAP g_dib, g_oldBmp;
static void *g_bits;
static GpImage *g_surf;
static GpGraphics *g_gfx;
static HFONT g_font;                    /* label font, drawn with GDI so the text is hinted */
static BOOL g_dark = TRUE;              /* follows the Windows app mode, like the search panel */
#define PAL (*Theme_Get(g_dark))

static UINT g_msgOpen, g_msgOrganize, g_msgToggle, g_msgSettings, g_msgRescan;
static int g_followUp;                 /* 1 while the second rescan after a change is pending */
#define HOTKEY_ID       1
#define TIMER_RESCAN    3
#define RESCAN_DELAY    3000           /* ms of quiet before an automatic rescan */
#define FOLLOWUP_DELAY  8000

/* interaction state */
static BOOL g_hover, g_tracking, g_menuOpen, g_fileDrag;
static float g_mouseX, g_mouseY;
static int g_kbSel = -1;               /* item picked with the keyboard from the launchpad: it is shown like a hovered one */
static int g_dropAt = -1;              /* pin slot (0..g_pinned) a dragged app would land in, or -1 */
static BOOL g_trayOn, g_menuFromTray;
static UINT g_msgTaskbar;
static BOOL g_pressed, g_dragging;
static int g_pressIdx, g_dragIdx;
static POINT g_pressPt;
static float g_hideT, g_hideTarget;
static BOOL g_userHidden, g_fullscreen;
static BOOL g_trashFull;
static BOOL g_animTimer, g_animating;
static ULONGLONG g_lastTick;
static int g_pollCount;

/* ---------------------------------------------------------------- items */

static void Item_LoadIcon(DockItem *it)
{
    Icons_Free(it->icon);
    Icons_Free(it->iconBig);
    it->icon = it->iconBig = NULL;
    if (it->kind == ITEM_APP) {
        it->icon = Icons_ForPath(it->path, g_basePx);
        if (g_cachePx > g_basePx + 2) it->iconBig = Icons_ForPath(it->path, g_cachePx);
    } else if (it->kind == ITEM_TRASH) {
        it->icon = Icons_ForRecycleBin(g_trashFull, g_basePx);
        if (g_cachePx > g_basePx + 2) it->iconBig = Icons_ForRecycleBin(g_trashFull, g_cachePx);
    }
}

static void Item_InitApp(DockItem *it, const wchar_t *path)
{
    ZeroMemory(it, sizeof(*it));
    it->kind = ITEM_APP;
    it->scale = 1.0f;
    wcsncpy(it->path, path, MAX_PATH - 1);
    Icons_Label(it->path, it->label, 96);
    if (_wcsicmp(path, L"shell:ControlPanelFolder") == 0) wcscpy(it->label, L"控制面板");
    if (Util_HasExt(it->path, L".exe")) {
        wcscpy(it->target, it->path);
    } else if (Util_HasExt(it->path, L".lnk")) {
        if (!Icons_ResolveShortcut(it->path, it->target, MAX_PATH) || !Util_HasExt(it->target, L".exe")) it->target[0] = L'\0';
    }
    Item_LoadIcon(it);
}

static void Item_InitSpecial(DockItem *it, ItemKind kind, const wchar_t *label)
{
    ZeroMemory(it, sizeof(*it));
    it->kind = kind;
    it->scale = 1.0f;
    wcsncpy(it->label, label, 95);
    Item_LoadIcon(it);
}

static void Items_AddTail(void)
{
    Item_InitSpecial(&g_items[g_pinned], ITEM_APPS, L"应用");
    Item_InitSpecial(&g_items[g_pinned + 1], ITEM_SEP, L"");
    Item_InitSpecial(&g_items[g_pinned + 2], ITEM_TRASH, L"回收站");
    g_count = g_pinned + 3;
}

/* Replaces all pinned items. Icons use the current cache size, so call Metrics_Compute first. */
static void Items_SetPinned(wchar_t paths[][MAX_PATH], int n)
{
    int i;
    for (i = 0; i < g_count; i++) {
        Icons_Free(g_items[i].icon);
        Icons_Free(g_items[i].iconBig);
    }
    ZeroMemory(g_items, sizeof(g_items));
    g_pinned = 0;
    g_count = 0;
    for (i = 0; i < n && i < CONFIG_MAX_PINNED; i++) {
        Item_InitApp(&g_items[g_pinned], paths[i]);
        g_pinned++;
    }
    Items_AddTail();
}

static void Items_ReloadIcons(void)
{
    int i;
    for (i = 0; i < g_count; i++) Item_LoadIcon(&g_items[i]);
}

static int Pin_Find(const wchar_t *path)
{
    int i;
    for (i = 0; i < g_pinned; i++) {
        if (_wcsicmp(g_items[i].path, path) == 0) return i;
    }
    return -1;
}

static void SaveConfig(void)
{
    const wchar_t *paths[CONFIG_MAX_PINNED];
    int i;
    for (i = 0; i < g_pinned; i++) paths[i] = g_items[i].path;
    Config_Save(&g_cfg, paths, g_pinned);
}

static BOOL Pin_Insert(int index, const wchar_t *path)
{
    if (g_pinned >= CONFIG_MAX_PINNED || g_count >= MAX_ITEMS) return FALSE;
    if (Pin_Find(path) >= 0) return FALSE;
    if (index < 0 || index > g_pinned) index = g_pinned;
    memmove(&g_items[index + 1], &g_items[index], sizeof(DockItem) * (size_t)(g_count - index));
    Item_InitApp(&g_items[index], path);
    g_pinned++;
    g_count++;
    return TRUE;
}

static void Pin_Remove(int index)
{
    if (index < 0 || index >= g_pinned) return;
    Icons_Free(g_items[index].icon);
    Icons_Free(g_items[index].iconBig);
    memmove(&g_items[index], &g_items[index + 1], sizeof(DockItem) * (size_t)(g_count - index - 1));
    g_pinned--;
    g_count--;
    ZeroMemory(&g_items[g_count], sizeof(DockItem));
}

static void Pin_Move(int from, int to)
{
    DockItem tmp = g_items[from];
    float step = tmp.w + g_m.gap;
    /* Preserve screen positions across the reorder, then ease into the new slots. */
    for (int i = min(from, to); i <= max(from, to); ++i)
        if (i != from) g_items[i].shift += from < to ? step : -step;
    if (from < to) memmove(&g_items[from], &g_items[from + 1], sizeof(DockItem) * (size_t)(to - from));
    else memmove(&g_items[to + 1], &g_items[to], sizeof(DockItem) * (size_t)(from - to));
    g_items[to] = tmp;
    g_items[to].shift = g_items[to].velocity = 0;
}

/* ---------------------------------------------------------------- surface and metrics */

static void Surface_Destroy(void)
{
    if (g_gfx) GdipDeleteGraphics(g_gfx);
    if (g_surf) GdipDisposeImage(g_surf);
    g_gfx = NULL;
    g_surf = NULL;
    if (g_memDC && g_oldBmp) SelectObject(g_memDC, g_oldBmp);
    if (g_dib) DeleteObject(g_dib);
    if (g_memDC) DeleteDC(g_memDC);
    g_dib = NULL;
    g_memDC = NULL;
    g_oldBmp = NULL;
    g_bits = NULL;
}

static void Fonts_Create(void)
{
    if (g_font) DeleteObject(g_font);
    g_font = Text_CreateFont((int)floorf(13.0f * g_sc + 0.5f), FW_NORMAL);
}

static BOOL Surface_Create(void)
{
    BITMAPINFO bi;
    HDC screen;

    Surface_Destroy();
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = g_winW;
    bi.bmiHeader.biHeight = -g_winH;    /* top-down, so the memory layout matches GDI+ scan0 */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    screen = GetDC(NULL);
    g_memDC = CreateCompatibleDC(screen);
    g_dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &g_bits, NULL, 0);
    ReleaseDC(NULL, screen);
    if (!g_memDC || !g_dib || !g_bits) {
        Surface_Destroy();
        return FALSE;
    }
    g_oldBmp = (HBITMAP)SelectObject(g_memDC, g_dib);
    if (GdipCreateBitmapFromScan0(g_winW, g_winH, g_winW * 4, GDIP_PIXELFORMAT_32PARGB, (BYTE *)g_bits, &g_surf) != 0 ||
        GdipGetImageGraphicsContext(g_surf, &g_gfx) != 0) {
        Surface_Destroy();
        return FALSE;
    }
    GdipSetSmoothingMode(g_gfx, GDIP_SMOOTHING_ANTIALIAS);
    GdipSetInterpolationMode(g_gfx, GDIP_INTERP_BICUBIC_HQ);
    GdipSetPixelOffsetMode(g_gfx, GDIP_PIXELOFFSET_HQ);
    GdipSetTextRenderingHint(g_gfx, GDIP_TEXT_ANTIALIAS);
    return TRUE;
}

static float UnmagWidth(void)
{
    float w = 2.0f * g_m.padH;
    int i;
    for (i = 0; i < g_count; i++) {
        w += (g_items[i].kind == ITEM_SEP) ? g_m.sepW : g_m.b;
        if (i > 0) w += g_m.gap;
    }
    return w;
}

/* Recomputes sizes from the settings, the item count, the DPI and the work area. */
static void Metrics_Compute(void)
{
    float z = (float)g_cfg.zoom / 100.0f;
    float b = (float)g_cfg.iconSize * g_sc;
    float workW, extra = 0, u = 0;
    int iter;

    {
        MONITORINFO mi;
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi)) g_mon = mi.rcMonitor;
    }
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &g_work, 0);
    workW = (float)(g_work.right - g_work.left);

    for (iter = 0; iter < 40; iter++) {
        g_m.b = b;
        g_m.padH = 0.30f * b;
        g_m.padV = 0.22f * b;
        g_m.gap = 0.14f * b;
        g_m.sepW = 0.10f * b;
        u = UnmagWidth();
        extra = (z - 1.0f) * b * 4.0f + 2.0f * b;
        if (u + extra <= workW * 0.98f || b <= 16.0f) break;
        b *= 0.93f;
    }
    g_m.shelfH = b + 2.0f * g_m.padV;
    g_m.radius = 0.36f * b;
    g_m.range = 2.6f * (b + g_m.gap);
    g_m.margin = 6.0f * g_sc;

    g_winW = (int)ceilf(u + extra);
    g_winH = (int)ceilf(z * b + 2.0f * g_m.padV + 0.7f * b + 34.0f * g_sc);
    g_basePx = (int)floorf(b + 0.5f);
    g_cachePx = (int)ceilf(b * z);
    if (g_basePx < 16) g_basePx = 16;
    if (g_basePx > 256) g_basePx = 256;
    if (g_cachePx > 256) g_cachePx = 256;
}

/* Applies new metrics: reloads icons when their cached size changed and rebuilds the surface. */
static void Dock_Rebuild(BOOL forceIcons)
{
    int oldPx = g_cachePx, oldBase = g_basePx, i;

    g_sc = Util_DpiScale();
    g_kbSel = -1;
    Metrics_Compute();
    Fonts_Create();
    if (forceIcons || oldPx != g_cachePx || oldBase != g_basePx) Items_ReloadIcons();
    Surface_Create();
    for (i = 0; i < g_count; i++) {
        g_items[i].scale = 1.0f;
        g_items[i].shift = g_items[i].velocity = 0.0f;
    }
}

/* ---------------------------------------------------------------- running programs */

typedef struct RunList {
    wchar_t exe[96][MAX_PATH];
    wchar_t appId[96][MAX_PATH];
    int n;
} RunList;

static BOOL WindowEligible(HWND h)
{
    wchar_t cls[64];
    LONG_PTR ex;
    BOOL cloaked = FALSE;

    if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return FALSE;
    ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return FALSE;
    if (GetWindowTextLengthW(h) == 0) return FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return FALSE;
    if (GetClassNameW(h, cls, 64) > 0 &&
        (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 ||
         wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0)) {
        return FALSE;
    }
    return TRUE;
}

static BOOL WindowIdentity(HWND h, wchar_t *exe, wchar_t *appId)
{
    DWORD pid = 0, n = MAX_PATH;
    UINT32 size = MAX_PATH;
    HANDLE p;

    GetWindowThreadProcessId(h, &pid);
    p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return FALSE;
    if (!QueryFullProcessImageNameW(p, 0, exe, &n)) exe[0] = 0;
    if (appId && GetApplicationUserModelId(p, &size, appId) != ERROR_SUCCESS) appId[0] = 0;
    CloseHandle(p);
    return exe[0] || (appId && appId[0]);
}

static BOOL CALLBACK CollectCb(HWND h, LPARAM lp)
{
    RunList *rl = (RunList *)lp;
    wchar_t exe[MAX_PATH], appId[MAX_PATH];
    int i;

    if (rl->n >= 96 || !WindowEligible(h) || !WindowIdentity(h, exe, appId)) return TRUE;
    for (i = 0; i < rl->n; i++) {
        if (!_wcsicmp(rl->exe[i], exe) && !_wcsicmp(rl->appId[i], appId)) return TRUE;
    }
    wcscpy(rl->appId[rl->n], appId);
    wcscpy(rl->exe[rl->n++], exe);
    return TRUE;
}

/* Returns TRUE when any item changed its running state. */
static BOOL Running_Refresh(void)
{
    static RunList rl;
    BOOL changed = FALSE;
    int i, j;

    rl.n = 0;
    EnumWindows(CollectCb, (LPARAM)&rl);
    for (i = 0; i < g_pinned; i++) {
        BOOL run = FALSE;
        const wchar_t *id = Util_PackageId(g_items[i].path);
        if (id) {
            for (j = 0; j < rl.n && !run; ++j) run = !_wcsicmp(rl.appId[j], id);
        } else if (g_items[i].target[0]) {
            for (j = 0; j < rl.n && !run; j++) run = _wcsicmp(rl.exe[j], g_items[i].target) == 0;
        }
        if (run != g_items[i].running) {
            g_items[i].running = run;
            changed = TRUE;
        }
    }
    return changed;
}

typedef struct FindCtx {
    const wchar_t *target;
    const wchar_t *appId;
    HWND found;
} FindCtx;

static BOOL CALLBACK FindCb(HWND h, LPARAM lp)
{
    FindCtx *c = (FindCtx *)lp;
    wchar_t exe[MAX_PATH], appId[MAX_PATH];
    if (!WindowEligible(h) || !WindowIdentity(h, exe, c->appId ? appId : NULL)) return TRUE;
    if (c->appId ? _wcsicmp(appId, c->appId) : _wcsicmp(exe, c->target)) return TRUE;
    c->found = h;
    return FALSE;
}

/* Brings the top window of a running program to the front. */
static BOOL ActivateRunning(const DockItem *it)
{
    FindCtx c;
    c.target = it->target;
    c.appId = Util_PackageId(it->path);
    if (!c.appId && (!it->running || !it->target[0])) return FALSE;
    c.found = NULL;
    EnumWindows(FindCb, (LPARAM)&c);
    if (!c.found) return FALSE;
    if (IsIconic(c.found)) ShowWindow(c.found, SW_RESTORE);
    return SetForegroundWindow(c.found) || GetForegroundWindow() == c.found;
}

/* ---------------------------------------------------------------- when the dock shows */

static void Anim_Start(void);
static BOOL g_summoned, g_onDesktop;
static HWND g_manualForeground;

static BOOL FillsMonitor(HWND h)
{
    RECT r;
    /* With an auto-hidden taskbar a regular maximized window can fill the monitor. */
    if (IsZoomed(h) && (GetWindowLongPtrW(h, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return FALSE;
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))) &&
        !GetWindowRect(h, &r)) return FALSE;
    return r.left <= g_mon.left + 2 && r.top <= g_mon.top + 2 && r.right >= g_mon.right - 2 && r.bottom >= g_mon.bottom - 2;
}

static HWND ForegroundApp(void)
{
    HWND h = GetForegroundWindow();
    wchar_t cls[64];
    DWORD pid = 0;

    if (!h || !WindowEligible(h) || IsIconic(h)) return NULL;
    if (MonitorFromWindow(h, MONITOR_DEFAULTTONULL) != MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY)) return NULL;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId()) return NULL;
    if (GetClassNameW(h, cls, 64) > 0 &&
        (wcsncmp(cls, L"XamlExplorerHost", 16) == 0 || wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
         wcsncmp(cls, L"TopLevelWindowForOverflow", 25) == 0)) {
        return NULL;
    }
    return h;
}

static void UpdateHideTarget(void)
{
    HWND h = GetForegroundWindow();
    BOOL hide;
    if (g_menuOpen || g_pressed) return;
    /* Keep the previous state during focus transitions and Dock interaction. */
    if (h && h != g_hwnd) {
        wchar_t cls[64] = {0};
        GetClassNameW(h, cls, 64);
        g_onDesktop = h == GetShellWindow() || wcscmp(cls, L"Progman") == 0 ||
                      wcscmp(cls, L"WorkerW") == 0;
        if (h != g_manualForeground) g_manualForeground = NULL;
    }
    hide = g_cfg.smartHide && !g_onDesktop && !g_summoned && !g_manualForeground;
    g_hideTarget = hide ? 1.0f : 0.0f;
    if (g_hideT != g_hideTarget) Anim_Start();
}
/* ---------------------------------------------------------------- layout */

static float BounceOffset(const DockItem *it, ULONGLONG now)
{
    double t;
    if (!it->bounceStart) return 0.0f;
    t = (double)(now - it->bounceStart) / 1000.0;
    if (t < 0 || t > BOUNCE_MS / 1000.0) return 0.0f;
    return (float)(0.75 * g_m.b * fabs(sin(t * 3.14159265 * 2.2)) * exp(-t * 1.6));
}

static void Layout_Update(float dt, BOOL snap)
{
    float z = (float)g_cfg.zoom / 100.0f;
    float k = snap ? 1.0f : 1.0f - expf(-dt * 20.0f);
    float centers[MAX_ITEMS];
    float u = UnmagWidth(), x, total = 0;
    BOOL zoomOn = (g_hover || g_kbSel >= 0) && !g_dragging && !g_fileDrag && g_dropAt < 0 && z > 1.001f;
    float room = g_m.b + g_m.gap, gapExtra;
    float focusX = g_mouseX;
    ULONGLONG now = GetTickCount64();
    int i;

    x = ((float)g_winW - u) / 2.0f + g_m.padH;
    for (i = 0; i < g_count; i++) {
        float w0 = g_items[i].kind == ITEM_SEP ? g_m.sepW : g_m.b;
        centers[i] = x + w0 / 2.0f;
        x += w0 + g_m.gap;
    }

    if (g_kbSel >= 0 && g_kbSel < g_count) focusX = centers[g_kbSel];

    for (i = 0; i < g_count; i++) {
        DockItem *it = &g_items[i];
        float t = 1.0f, diff;
        if (it->kind == ITEM_SEP) {
            it->scale = 1.0f;
            continue;
        }
        if (zoomOn) {
            float d = fabsf(centers[i] - focusX);
            if (d < g_m.range) t = 1.0f + (z - 1.0f) * 0.5f * (1.0f + cosf(PI_F * d / g_m.range));
        }
        diff = t - it->scale;
        if (snap || fabsf(diff) < 0.002f) {
            it->scale = t;
        } else {
            it->scale += diff * k;
            g_animating = TRUE;
        }
    }

    /* Icons from the drop slot on slide right to open a gap for the app being dragged in, and slide back when it leaves. */
    for (i = 0; i < g_count; i++) {
        DockItem *it = &g_items[i];
        float want = (g_dropAt >= 0 && i >= g_dropAt) ? room : 0.0f, d = want - it->shift;
        if (snap || (fabsf(d) < 0.1f && fabsf(it->velocity) < 2.0f)) {
            it->shift = want;
            it->velocity = 0;
        } else {
            /* Exact critically damped spring, continuous even when the target changes. */
            const float rate = 26.0f;
            float decay = expf(-rate * dt), c = it->velocity - rate * d;
            it->shift = want + (c * dt - d) * decay;
            it->velocity = (it->velocity - rate * c * dt) * decay;
            g_animating = TRUE;
        }
    }
    gapExtra = g_count > 0 ? g_items[g_count - 1].shift : 0.0f;

    for (i = 0; i < g_count; i++) {
        float w = g_items[i].kind == ITEM_SEP ? g_m.sepW : g_m.b * g_items[i].scale;
        g_items[i].w = w;
        total += w;
    }
    total += g_m.gap * (float)(g_count - 1);
    total += gapExtra;
    x = ((float)g_winW - total) / 2.0f;
    g_shelfX = x - g_m.padH;
    g_shelfW = total + 2.0f * g_m.padH;
    for (i = 0; i < g_count; i++) {
        g_items[i].x = x + g_items[i].shift;
        x += g_items[i].w + g_m.gap;
        if (g_items[i].bounceStart) {
            if (now - g_items[i].bounceStart < BOUNCE_MS) g_animating = TRUE;
            else g_items[i].bounceStart = 0;
        }
    }
}

static int HitIndex(float x)
{
    float half = g_m.gap * 0.5f;
    int i;
    for (i = 0; i < g_count; i++) {
        if (x >= g_items[i].x - half && x < g_items[i].x + g_items[i].w + half) return i;
    }
    return -1;
}

/* ---------------------------------------------------------------- drawing */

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

static void DrawShelf(void)
{
    float x = g_shelfX, y = (float)g_winH - g_m.shelfH, w = g_shelfW, h = g_m.shelfH;
    GpPath *p = RoundRectPath(x, y, w, h, g_m.radius);
    GpBrush *br = NULL;
    GpPen *pen = NULL;

    if (!p) return;
    /* The same fill and outline as the search panel. */
    if (GdipCreateSolidFill(PAL.tint, &br) == 0) {
        GdipFillPath(g_gfx, br, p);
        GdipDeleteBrush(br);
    }
    if (GdipCreatePen1(PAL.border, g_sc, GDIP_UNIT_WORLD, &pen) == 0) {
        GdipDrawPath(g_gfx, pen, p);
        GdipDeletePen(pen);
    }
    GdipDeletePath(p);
}
static void DrawAppsIcon(float x, float y, float s)
{
    GpPath *p = RoundRectPath(x, y, s, s, s * 0.225f);
    GpBrush *br = NULL;
    GdipRect rc;
    float dot = s * 0.15f, gap = s * 0.08f, off = (s - 3.0f * dot - 2.0f * gap) / 2.0f;
    int i;

    if (!p) return;
    rc.X = (INT)x;
    rc.Y = (INT)y;
    rc.Width = (INT)s + 1;
    rc.Height = (INT)s + 1;
    if (GdipCreateLineBrushFromRectI(&rc, ARGB(255, 255, 176, 64), ARGB(255, 240, 70, 110),
                                     GDIP_GRADIENT_VERTICAL, GDIP_WRAP_TILE, &br) == 0) {
        GdipFillPath(g_gfx, br, p);
        GdipDeleteBrush(br);
    }
    GdipDeletePath(p);
    for (i = 0; i < 9; i++) {
        float cx = x + off + (float)(i % 3) * (dot + gap);
        float cy = y + off + (float)(i / 3) * (dot + gap);
        FillRound(cx, cy, dot, dot, dot * 0.3f, ARGB(240, 255, 255, 255));
    }
}

static void DrawLabel(const wchar_t *text, float cx, float bottomY)
{
    float w, h, x, y;
    int tw, th;

    if (!g_font || !text[0]) return;
    tw = Text_Width(g_font, text);
    th = Text_Height(g_font);
    if (tw > (int)(600.0f * g_sc)) tw = (int)(600.0f * g_sc);

    w = (float)tw + ceilf(18.0f * g_sc);
    h = (float)th + ceilf(8.0f * g_sc);
    x = floorf(cx - w / 2.0f + 0.5f);       /* whole pixels, so the text is not placed between pixels */
    if (x < 4.0f) x = 4.0f;
    if (x + w > (float)g_winW - 4.0f) x = (float)g_winW - 4.0f - w;
    y = floorf(bottomY - h + 0.5f);
    if (y < 2.0f) y = 2.0f;

    FillRound(x, y, w, h, h * 0.32f, Theme_WithAlpha(PAL.tint, 238));
    Text_Draw(g_bits, g_winW, g_winH, text, (int)x, (int)y, (int)w, (int)h, g_font, PAL.text, TEXT_CENTER);
}

static void DrawItemIcon(const DockItem *it, float x, float y, float s)
{
    if (it->kind == ITEM_APPS) {
        DrawAppsIcon(x, y, s);
    } else if (it->icon || it->iconBig) {
        /* Whole pixels, and a straight 1:1 copy whenever the bitmap has exactly the size wanted, keep the icon as sharp as the desktop. */
        int si = (int)floorf(s + 0.5f);
        GpImage *img = (it->iconBig && si > g_basePx) ? it->iconBig : (it->icon ? it->icon : it->iconBig);
        Icons_Draw(g_gfx, img, floorf(x + 0.5f), floorf(y + 0.5f), (float)si, (float)si);
    } else {
        FillRound(x, y, s, s, s * 0.2f, ARGB(190, 150, 155, 170));
    }
}

static BOOL DragIsOutside(void)
{
    return g_mouseY < (float)g_winH - g_m.shelfH - g_m.b * 1.1f;
}

static void Present(void)
{
    float shift = 0, e;
    POINT dst, src = {0, 0};
    SIZE sz;
    BLENDFUNCTION bf;
    int workW = g_work.right - g_work.left;

    e = g_hideT * g_hideT * (3.0f - 2.0f * g_hideT);
    shift = e * (g_m.shelfH + g_m.margin + 3.0f * g_sc);
    dst.x = g_work.left + (workW - g_winW) / 2;
    dst.y = g_work.bottom - g_winH - (int)g_m.margin + (int)shift;
    sz.cx = g_winW;
    sz.cy = g_winH;
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(g_hwnd, NULL, &dst, &sz, g_memDC, &src, 0, &bf, ULW_ALPHA);
}

static void Render(void)
{
    ULONGLONG now = GetTickCount64();
    float iconBottom = (float)g_winH - g_m.padV;
    float shift = 0;
    int i, hoverIdx = -1;

    if (!g_gfx || !g_memDC) return;
    GdipGraphicsClear(g_gfx, 0);

    /* While hidden or sliding, only the part above the work area bottom is drawn. */
    if (g_hideT > 0.0f) {
        float e = g_hideT * g_hideT * (3.0f - 2.0f * g_hideT);
        shift = e * (g_m.shelfH + g_m.margin + 3.0f * g_sc);
        GdipSetClipRectI(g_gfx, 0, 0, g_winW, (INT)((float)g_winH + g_m.margin - shift), GDIP_COMBINE_REPLACE);
    } else {
        GdipResetClip(g_gfx);
    }

    DrawShelf();

    if (g_kbSel >= 0 && g_kbSel < g_count) hoverIdx = g_kbSel;
    else if (g_hover && !g_dragging) hoverIdx = HitIndex(g_mouseX);

    for (i = 0; i < g_count; i++) {
        const DockItem *it = &g_items[i];
        float s, x, y;

        if (it->kind == ITEM_SEP) {
            GpPen *pen = NULL;
            float cx = it->x + it->w / 2.0f;
            if (GdipCreatePen1(PAL.border, g_sc, GDIP_UNIT_WORLD, &pen) == 0) {
                GdipDrawLine(g_gfx, pen, cx, (float)g_winH - g_m.shelfH + g_m.padV * 0.7f,
                             cx, (float)g_winH - g_m.padV * 0.7f);
                GdipDeletePen(pen);
            }
            continue;
        }
        if (g_dragging && i == g_dragIdx) continue;

        s = g_m.b * it->scale;
        x = it->x;
        y = iconBottom - s - BounceOffset(it, now);
        DrawItemIcon(it, x, y, s);

        if (it->running) {
            float r = 2.4f * g_sc, cx = x + s / 2.0f, cy = (float)g_winH - g_m.padV * 0.42f;
            GpBrush *br = NULL;
            if (GdipCreateSolidFill(Theme_WithAlpha(PAL.text, 210), &br) == 0) {
                GdipFillEllipse(g_gfx, br, cx - r - g_sc, cy - r - g_sc, 2.0f * (r + g_sc), 2.0f * (r + g_sc));
                GdipSetSolidFillColor(br, Theme_WithAlpha(PAL.tint, 255));
                GdipFillEllipse(g_gfx, br, cx - r, cy - r, 2.0f * r, 2.0f * r);
                GdipDeleteBrush(br);
            }
        }
    }

    if (g_dragging && g_dragIdx >= 0 && g_dragIdx < g_count) {
        const DockItem *it = &g_items[g_dragIdx];
        float s = g_m.b * 1.15f;
        float cy = g_mouseY;
        float minY = 34.0f * g_sc + s / 2.0f, maxY = iconBottom - s / 2.0f;
        if (cy < minY) cy = minY;
        if (cy > maxY - 8.0f * g_sc) cy = maxY - 8.0f * g_sc;
        DrawItemIcon(it, g_mouseX - s / 2.0f, cy - s / 2.0f, s);
        if (DragIsOutside()) DrawLabel(L"移除", g_mouseX, cy - s / 2.0f - 4.0f * g_sc);
    } else if (hoverIdx >= 0 && g_items[hoverIdx].kind != ITEM_SEP && g_items[hoverIdx].label[0]) {
        const DockItem *it = &g_items[hoverIdx];
        float s = g_m.b * it->scale;
        float top = iconBottom - s - BounceOffset(it, now);
        DrawLabel(it->label, it->x + it->w / 2.0f, top - 6.0f * g_sc);
    }

    Present();
}

/* Recomputes the layout and draws one frame. Starts the animation timer when something still moves. */
static void Anim_Start(void);

static void Redraw(BOOL snap)
{
    g_animating = FALSE;
    Layout_Update(0.0f, snap);
    Render();
    if (g_animating) Anim_Start();
}

static void Anim_Start(void)
{
    if (g_animTimer || !g_hwnd) return;
    g_lastTick = GetTickCount64();
    SetTimer(g_hwnd, TIMER_ANIM, ANIM_MS, NULL);
    g_animTimer = TRUE;
}

static void OnAnim(void)
{
    ULONGLONG now = GetTickCount64();
    float dt = (float)(now - g_lastTick) / 1000.0f;

    if (dt > 0.05f) dt = 0.05f;
    g_lastTick = now;
    g_animating = FALSE;

    if (g_hideT != g_hideTarget) {
        float step = dt * 5.0f;
        if (g_hideT < g_hideTarget) g_hideT = fminf(g_hideT + step, g_hideTarget);
        else g_hideT = fmaxf(g_hideT - step, g_hideTarget);
        g_animating = TRUE;
    }
    Layout_Update(dt, FALSE);
    Render();
    if (!g_animating) {
        KillTimer(g_hwnd, TIMER_ANIM);
        g_animTimer = FALSE;
    }
}

/* ---------------------------------------------------------------- visibility */

static void ApplyVisibility(void)
{
    /* The app list (launchpad) is shown on its own, so the dock stays hidden while it is open. */
    BOOL want = g_cfg.dockOn && !g_userHidden && !g_fullscreen && !Launchpad_IsVisible();
    if (want != IsWindowVisible(g_hwnd)) ShowWindow(g_hwnd, want ? SW_SHOWNOACTIVATE : SW_HIDE);
}

/* While the dock is turned off a tray icon stays, so the settings can still be reached. */
static void Tray_Update(void)
{
    NOTIFYICONDATAW nid;
    BOOL want = !g_cfg.dockOn;

    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hwnd;
    nid.uID = TRAY_ID;
    if (want && !g_trayOn) {
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        nid.uCallbackMessage = WM_TRAY;
        nid.hIcon = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                      GetSystemMetrics(SM_CYSMICON), LR_SHARED);
        wcscpy(nid.szTip, L"WinDock（右键打开设置）");
        g_trayOn = Shell_NotifyIconW(NIM_ADD, &nid);
    } else if (!want && g_trayOn) {
        Shell_NotifyIconW(NIM_DELETE, &nid);
        g_trayOn = FALSE;
    }
}

/* The search hotkey is registered only while the search is turned on. */
static void SearchHotkey_Apply(void)
{
    UnregisterHotKey(g_hwnd, HOTKEY_ID);
    if (g_cfg.searchOn) RegisterHotKey(g_hwnd, HOTKEY_ID, g_cfg.hkMod | MOD_NOREPEAT, g_cfg.hkVk);
    else Spotlight_Hide();
}

static void CheckFullscreen(void)
{
    QUERY_USER_NOTIFICATION_STATE st;
    BOOL fs = FALSE;
    if (SUCCEEDED(SHQueryUserNotificationState(&st))) {
        fs = st == QUNS_RUNNING_D3D_FULL_SCREEN || st == QUNS_PRESENTATION_MODE;
        if (st == QUNS_BUSY) {
            HWND h = ForegroundApp();
            fs = h && FillsMonitor(h);
        }
    }
    if (fs != g_fullscreen) {
        g_fullscreen = fs;
        ApplyVisibility();
    }
}

static void CheckTrash(void)
{
    SHQUERYRBINFO info;
    BOOL full;
    int i;

    ZeroMemory(&info, sizeof(info));
    info.cbSize = sizeof(info);
    if (FAILED(SHQueryRecycleBinW(NULL, &info))) return;
    full = info.i64NumItems > 0;
    if (full == g_trashFull) return;
    g_trashFull = full;
    for (i = 0; i < g_count; i++) {
        if (g_items[i].kind == ITEM_TRASH) Item_LoadIcon(&g_items[i]);
    }
    Redraw(FALSE);
}

/* ---------------------------------------------------------------- startup with Windows */

#define RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"

static BOOL Autostart_Get(void)
{
    return RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, L"WinDock", RRF_RT_REG_SZ, NULL, NULL, NULL) == ERROR_SUCCESS;
}

static void Autostart_Set(BOOL on)
{
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t exe[MAX_PATH], cmd[MAX_PATH + 4];
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        _snwprintf(cmd, MAX_PATH + 4, L"\"%ls\"", exe);
        cmd[MAX_PATH + 3] = L'\0';
        RegSetValueExW(key, L"WinDock", 0, REG_SZ, (const BYTE *)cmd, (DWORD)((wcslen(cmd) + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, L"WinDock");
    }
    RegCloseKey(key);
}

/* ---------------------------------------------------------------- actions */

static void OpenTrash(void)
{
    ShellExecuteW(NULL, L"open", L"shell:RecycleBinFolder", NULL, NULL, SW_SHOWNORMAL);
}

static void ApplySettingsChange(BOOL forceIcons);

static BOOL HostIsPinned(const wchar_t *path)
{
    return Pin_Find(path) >= 0;
}

static void HostPin(const wchar_t *path)
{
    if (Pin_Find(path) >= 0) return;
    if (g_pinned >= CONFIG_MAX_PINNED) {
        wchar_t msg[80];
        _snwprintf(msg, 80, L"Dock 最多放 %d 个项目。", CONFIG_MAX_PINNED);
        msg[79] = L'\0';
        MessageBoxW(NULL, msg, DOCK_APP_NAME, MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
        return;
    }
    if (Pin_Insert(g_pinned, path)) ApplySettingsChange(FALSE);
    Redraw(TRUE);
}

static void HostUnpin(const wchar_t *path)
{
    int idx = Pin_Find(path);
    if (idx < 0) return;
    Pin_Remove(idx);
    ApplySettingsChange(FALSE);
    Redraw(TRUE);
}

static void Item_Activate(int idx);

/* The apps in the dock, numbered from 0, for picking them with the keyboard in the launchpad. */
static int DockAppIndex(int ord)
{
    int i, n = 0;
    for (i = 0; i < g_count; i++) {
        if (g_items[i].kind != ITEM_APP) continue;
        if (n++ == ord) return i;
    }
    return -1;
}

static BOOL DockUsable(void)
{
    return g_cfg.dockOn && g_hwnd && IsWindowVisible(g_hwnd);
}

static int HostDockCount(void)
{
    int i, n = 0;
    if (!DockUsable()) return 0;
    for (i = 0; i < g_count; i++) {
        if (g_items[i].kind == ITEM_APP) n++;
    }
    return n;
}

static void HostDockSelect(int ord)
{
    int idx = ord < 0 ? -1 : DockAppIndex(ord);
    if (idx == g_kbSel) return;
    g_kbSel = idx;
    Redraw(FALSE);
}

static void HostDockActivate(int ord)
{
    int idx = DockAppIndex(ord);
    g_kbSel = -1;
    if (idx >= 0) Item_Activate(idx);
    Redraw(FALSE);
}

/* Where a point on the screen falls on the dock: TRUE over the shelf (or the zone the magnified icons reach). */
static BOOL DockPoint(int sx, int sy, float *cx)
{
    RECT wr;
    float top;
    if (!DockUsable() || g_hideT > 0.01f || !GetWindowRect(g_hwnd, &wr)) return FALSE;
    top = (float)g_winH - g_m.shelfH - g_m.b * 0.6f;
    if (sx < wr.left || sx >= wr.right || (float)(sy - wr.top) < top || sy >= wr.bottom) return FALSE;
    *cx = (float)(sx - wr.left);
    return TRUE;
}

/*
 * The pin slot a point lands in: before the first icon whose middle is to its right. Positions are taken as
 * they would be without the gap that is open, so the slot does not flicker as the icons slide.
 */
static int DropSlot(float cx)
{
    int i;
    float gapExtra = g_count > 0 ? g_items[g_count - 1].shift : 0.0f;
    for (i = 0; i < g_pinned; i++) {
        float mid = g_items[i].x - g_items[i].shift + gapExtra / 2.0f + g_items[i].w / 2.0f;
        if (cx < mid) return i;
    }
    return g_pinned;
}

static BOOL HostDockDragOver(int sx, int sy)
{
    float cx;
    if (!DockPoint(sx, sy, &cx)) {
        if (g_dropAt >= 0 || g_hover) {
            g_dropAt = -1;
            g_hover = FALSE;
            Redraw(FALSE);
        }
        return FALSE;
    }
    g_kbSel = -1;
    g_mouseX = cx;
    g_mouseY = (float)g_winH - g_m.shelfH / 2.0f;
    g_hover = TRUE;
    g_dropAt = DropSlot(cx);
    Redraw(FALSE);
    return TRUE;
}

static void HostDockDragEnd(void)
{
    g_dropAt = -1;
    g_hover = FALSE;
    Redraw(FALSE);
}

static BOOL HostDockDrop(const wchar_t *path, int sx, int sy)
{
    float cx;
    int at;
    if (!DockPoint(sx, sy, &cx)) return FALSE;
    if (Pin_Find(path) >= 0) return TRUE;
    if (g_pinned >= CONFIG_MAX_PINNED) {
        HostPin(path);                  /* shows the "dock is full" message */
        return FALSE;
    }
    at = g_dropAt >= 0 ? g_dropAt : DropSlot(cx);       /* where the gap was open */
    g_dropAt = -1;
    if (Pin_Insert(at, path)) ApplySettingsChange(FALSE);
    Redraw(TRUE);
    return TRUE;
}

static const LaunchpadHost g_host = {
    HostIsPinned, HostPin, HostUnpin, HostDockCount, HostDockSelect, HostDockActivate,
    HostDockDragOver, HostDockDrop, HostDockDragEnd
};

static void OpenLaunchpad(void)
{
    Launchpad_Show(g_inst, &g_host);
    /* The dock is hidden while the app list is open; ApplyVisibility brings it back after it closes. */
    ApplyVisibility();
}

/* Registers a new hotkey; keeps the old one when the new one is taken. */
static BOOL DockHotkeyApply(UINT mod, UINT vk)
{
    if (!g_cfg.searchOn) {              /* the search is off: remember the key, register it when the search is turned on */
        g_cfg.hkMod = mod;
        g_cfg.hkVk = vk;
        SaveConfig();
        return TRUE;
    }
    UnregisterHotKey(g_hwnd, HOTKEY_ID);
    if (RegisterHotKey(g_hwnd, HOTKEY_ID, mod | MOD_NOREPEAT, vk)) {
        g_cfg.hkMod = mod;
        g_cfg.hkVk = vk;
        SaveConfig();
        return TRUE;
    }
    RegisterHotKey(g_hwnd, HOTKEY_ID, g_cfg.hkMod | MOD_NOREPEAT, g_cfg.hkVk);
    return FALSE;
}
static void Item_Activate(int idx)
{
    DockItem *it;

    if (idx < 0 || idx >= g_count) return;
    it = &g_items[idx];
    switch (it->kind) {
    case ITEM_APPS:
        OpenLaunchpad();
        break;
    case ITEM_TRASH:
        OpenTrash();
        break;
    case ITEM_APP:
        if (ActivateRunning(it)) break;
        it->bounceStart = GetTickCount64();
        if (!Util_Launch(it->path, NULL, FALSE)) it->bounceStart = 0;
        Anim_Start();
        break;
    default:
        break;
    }
}

static void ShowInFolder(const wchar_t *path)
{
    wchar_t args[MAX_PATH + 16];
    _snwprintf(args, MAX_PATH + 16, L"/select,\"%ls\"", path);
    args[MAX_PATH + 15] = L'\0';
    ShellExecuteW(NULL, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL);
}

static void ApplySettingsChange(BOOL forceIcons)
{
    Dock_Rebuild(forceIcons);
    SaveConfig();
    Redraw(TRUE);
}

static BOOL CALLBACK CloseCb(HWND h, LPARAM lp)
{
    wchar_t exe[MAX_PATH];
    if (WindowEligible(h) && WindowIdentity(h, exe, NULL) && _wcsicmp(exe, (const wchar_t *)lp) == 0) {
        PostMessageW(h, WM_CLOSE, 0, 0);
    }
    return TRUE;
}

/* The dock's own settings, shared by the Apps icon and the tray. */
static void AddSettingsItems(HMENU menu, BOOL withLaunchpad)
{
    HMENU sizeMenu = CreatePopupMenu(), zoomMenu = CreatePopupMenu(), themeMenu = CreatePopupMenu();

    AppendMenuW(sizeMenu, MF_STRING, IDM_SIZE_S, L"小");
    AppendMenuW(sizeMenu, MF_STRING, IDM_SIZE_M, L"中");
    AppendMenuW(sizeMenu, MF_STRING, IDM_SIZE_L, L"大");
    CheckMenuRadioItem(sizeMenu, IDM_SIZE_S, IDM_SIZE_L,
                       g_cfg.iconSize <= 40 ? IDM_SIZE_S : (g_cfg.iconSize <= 52 ? IDM_SIZE_M : IDM_SIZE_L), MF_BYCOMMAND);
    AppendMenuW(zoomMenu, MF_STRING, IDM_ZOOM_OFF, L"关闭");
    AppendMenuW(zoomMenu, MF_STRING, IDM_ZOOM_M, L"中");
    AppendMenuW(zoomMenu, MF_STRING, IDM_ZOOM_L, L"大");
    CheckMenuRadioItem(zoomMenu, IDM_ZOOM_OFF, IDM_ZOOM_L,
                       g_cfg.zoom <= 100 ? IDM_ZOOM_OFF : (g_cfg.zoom <= 170 ? IDM_ZOOM_M : IDM_ZOOM_L), MF_BYCOMMAND);
    AppendMenuW(themeMenu, MF_STRING, IDM_THEME_SYSTEM, L"跟随系统");
    AppendMenuW(themeMenu, MF_STRING, IDM_THEME_DARK, L"深色");
    AppendMenuW(themeMenu, MF_STRING, IDM_THEME_LIGHT, L"浅色");
    CheckMenuRadioItem(themeMenu, IDM_THEME_SYSTEM, IDM_THEME_LIGHT,
                       g_cfg.theme == 1 ? IDM_THEME_DARK : (g_cfg.theme == 2 ? IDM_THEME_LIGHT : IDM_THEME_SYSTEM), MF_BYCOMMAND);
    AppendMenuW(menu, MF_STRING | (g_cfg.dockOn ? MF_CHECKED : 0), IDM_DOCK_ON, L"显示 Dock");
    AppendMenuW(menu, MF_STRING | (g_cfg.searchOn ? MF_CHECKED : 0), IDM_SEARCH_ON, L"启用应用搜索");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)themeMenu, L"主题");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)sizeMenu, L"图标大小");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)zoomMenu, L"放大效果");
    AppendMenuW(menu, MF_STRING | (g_cfg.smartHide ? MF_CHECKED : 0), IDM_AUTOHIDE, L"打开窗口时隐藏");
    AppendMenuW(menu, MF_STRING | (g_cfg.searchOn ? 0 : MF_GRAYED), IDM_HOTKEY, L"呼出快捷键...");
    if (withLaunchpad) AppendMenuW(menu, MF_STRING, IDM_PICK_APPS, L"打开应用（启动台）");
    AppendMenuW(menu, MF_STRING, IDM_RESCAN, L"重新扫描应用");
    AppendMenuW(menu, MF_STRING, IDM_RESET, L"恢复默认项目");
    if (!g_embedded) {
        AppendMenuW(menu, MF_STRING | (Autostart_Get() ? MF_CHECKED : 0), IDM_AUTOSTART, L"开机自动启动");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING, IDM_EXIT, L"退出 WinDock");
    }
}

/*
 * The file "run as administrator" starts for a dock item: the item itself, or wt.exe for Windows Terminal.
 * FALSE for folders and shell items such as This PC, which cannot be elevated.
 */
static BOOL AdminTarget(const DockItem *it, wchar_t *out)
{
    if (_wcsnicmp(it->path, L"shell:", 6) == 0) {
        wchar_t dir[MAX_PATH];
        if (!StrStrIW(it->path, L"WindowsTerminal") ||
            FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, dir)) ||
            !PathAppendW(dir, L"Microsoft\\WindowsApps\\wt.exe") || !PathFileExistsW(dir)) {
            return FALSE;
        }
        wcscpy(out, dir);
        return TRUE;
    }
    if (PathIsDirectoryW(it->path)) return FALSE;
    wcsncpy(out, it->path, MAX_PATH - 1);
    out[MAX_PATH - 1] = L'\0';
    return TRUE;
}

/*
 * The dock settings, as chosen from the Apps or tray menu. Returns TRUE when the command
 * was one of them. Exiting destroys the window, so the caller must not touch it afterwards.
 */
static BOOL SettingsCommand(int cmd)
{
    switch (cmd) {
    case IDM_RESET: {
        static wchar_t defaults[CONFIG_MAX_PINNED][MAX_PATH];
        int n = 0;
        Config_DefaultItems(defaults, &n);
        Items_SetPinned(defaults, n);
        ApplySettingsChange(FALSE);
        return TRUE;
    }
    case IDM_SIZE_S: g_cfg.iconSize = 36; ApplySettingsChange(FALSE); return TRUE;
    case IDM_SIZE_M: g_cfg.iconSize = 48; ApplySettingsChange(FALSE); return TRUE;
    case IDM_SIZE_L: g_cfg.iconSize = 64; ApplySettingsChange(FALSE); return TRUE;
    case IDM_ZOOM_OFF: g_cfg.zoom = 100; ApplySettingsChange(FALSE); return TRUE;
    case IDM_ZOOM_M: g_cfg.zoom = 160; ApplySettingsChange(FALSE); return TRUE;
    case IDM_ZOOM_L: g_cfg.zoom = 200; ApplySettingsChange(FALSE); return TRUE;
    case IDM_AUTOHIDE:
        g_cfg.smartHide = !g_cfg.smartHide;
        SaveConfig();
        UpdateHideTarget();
        return TRUE;
    case IDM_AUTOSTART:
        Autostart_Set(!Autostart_Get());
        return TRUE;
    case IDM_HOTKEY:
        Hotkey_ShowDialog(g_inst, g_cfg.hkMod, g_cfg.hkVk, DockHotkeyApply);
        return TRUE;
    case IDM_THEME_SYSTEM:
    case IDM_THEME_DARK:
    case IDM_THEME_LIGHT:
        g_cfg.theme = cmd == IDM_THEME_DARK ? 1 : (cmd == IDM_THEME_LIGHT ? 2 : 0);
        Theme_SetMode(g_cfg.theme);
        g_dark = Theme_IsDark();
        SaveConfig();
        return TRUE;
    case IDM_DOCK_ON:
        g_cfg.dockOn = !g_cfg.dockOn;
        SaveConfig();
        ApplyVisibility();
        Tray_Update();
        return TRUE;
    case IDM_SEARCH_ON:
        g_cfg.searchOn = !g_cfg.searchOn;
        SaveConfig();
        SearchHotkey_Apply();
        return TRUE;
    case IDM_RESCAN:
        Index_Rescan();
        return TRUE;
    case IDM_EXIT:
        DestroyWindow(g_hwnd);
        return TRUE;
    default:
        return FALSE;
    }
}

/* Only Apps and the tray expose Dock settings. */
static void ShowMenu(int idx)
{
    HMENU menu;
    POINT pt;
    int cmd = 0;
    const DockItem *it = (idx >= 0 && idx < g_count) ? &g_items[idx] : NULL;

    if (!g_menuFromTray && (!it || it->kind == ITEM_SEP)) return;
    menu = CreatePopupMenu();
    if (!menu) return;

    if (it && it->kind == ITEM_TRASH) {
        AppendMenuW(menu, MF_STRING, IDM_OPEN_TRASH, L"打开回收站");
        SetMenuDefaultItem(menu, IDM_OPEN_TRASH, FALSE);
        AppendMenuW(menu, MF_STRING | (g_trashFull ? 0 : MF_GRAYED), IDM_EMPTY_TRASH, L"清空回收站");
    } else if (it && it->kind == ITEM_APPS) {
        AppendMenuW(menu, MF_STRING, IDM_PICK_APPS, L"打开应用（启动台）");
        SetMenuDefaultItem(menu, IDM_PICK_APPS, FALSE);
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING, IDM_ORGANIZE, L"整理桌面...");
        AppendMenuW(menu, MF_STRING, IDM_UNDO_ORGANIZE, L"撤销上次整理");
        AppendMenuW(menu, MF_STRING, IDM_OPEN_ORGANIZED, L"打开整理文件夹");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AddSettingsItems(menu, FALSE);
    } else if (g_menuFromTray) {
        AddSettingsItems(menu, TRUE);
    }

    GetCursorPos(&pt);
    if (!g_menuFromTray) {
        /* Open the menu above the highest point the magnified icons reach, so it never covers or hides behind the dock. */
        RECT wr;
        int top;
        GetWindowRect(g_hwnd, &wr);
        top = wr.top + (int)((float)g_winH - g_m.padV - g_m.b * ((float)g_cfg.zoom / 100.0f) - 8.0f * g_sc);
        if (pt.y > top) pt.y = top;
    }
    g_menuOpen = TRUE;
    if (it && it->kind == ITEM_APP) {
        AppMenuState st;
        wchar_t adminExe[MAX_PATH];
        st.canAdmin = AdminTarget(it, adminExe);
        st.canReveal = Icons_CanReveal(it->path);
        st.canPin = TRUE;
        st.pinned = TRUE;                       /* every program in the dock is pinned */
        st.running = it->running && it->target[0];
        int chosen;
        st.activate = TRUE;
        chosen = AppMenu_Track(g_hwnd, &st, pt, TPM_BOTTOMALIGN | TPM_LEFTALIGN);
        switch (chosen) {
        case APPMENU_OPEN:   cmd = IDM_OPEN; break;
        case APPMENU_ADMIN:  cmd = IDM_RUN_ADMIN; break;
        case APPMENU_QUIT:   cmd = IDM_QUIT_APP; break;
        case APPMENU_REVEAL: cmd = IDM_SHOW_IN_FOLDER; break;
        case APPMENU_UNPIN:  cmd = IDM_REMOVE; break;
        default: break;
        }
    } else {
        SetForegroundWindow(g_hwnd);
        cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, g_hwnd, NULL);
        PostMessageW(g_hwnd, WM_NULL, 0, 0);
    }
    g_menuOpen = FALSE;
    DestroyMenu(menu);   /* also destroys the submenus */

    switch (cmd) {
    case IDM_OPEN:
        Item_Activate(idx);
        break;
    case IDM_RUN_ADMIN:
        if (it) {
            DockItem *m = &g_items[idx];
            wchar_t exe[MAX_PATH];
            if (AdminTarget(m, exe)) {
                m->bounceStart = GetTickCount64();
                if ((INT_PTR)ShellExecuteW(NULL, L"runas", exe, NULL, NULL, SW_SHOWNORMAL) <= 32) m->bounceStart = 0;
                Anim_Start();
            }
        }
        break;
    case IDM_QUIT_APP:
        if (it) EnumWindows(CloseCb, (LPARAM)it->target);
        break;
    case IDM_SHOW_IN_FOLDER:
        if (it && !Icons_ShowInFolder(it->path)) ShowInFolder(it->path);
        break;
    case IDM_REMOVE:
        Pin_Remove(idx);
        ApplySettingsChange(FALSE);
        break;
    case IDM_ORGANIZE:
        Organizer_ShowDialog(g_inst);
        break;
    case IDM_UNDO_ORGANIZE:
        Organizer_Undo(NULL);
        break;
    case IDM_OPEN_ORGANIZED:
        Organizer_OpenFolder();
        break;
    case IDM_OPEN_TRASH:
        OpenTrash();
        break;
    case IDM_PICK_APPS:
        OpenLaunchpad();
        break;
    case IDM_EMPTY_TRASH:
        SHEmptyRecycleBinW(g_hwnd, NULL, 0);
        CheckTrash();
        break;
    default:
        if (SettingsCommand(cmd) && cmd == IDM_EXIT) return;      /* the window is gone */
        break;
    }
    g_hover = FALSE;
    Redraw(FALSE);
}
/* ---------------------------------------------------------------- files dropped on the dock */

static BOOL IsLaunchable(const DockItem *it)
{
    return it->kind == ITEM_APP && it->target[0] != L'\0';
}

static void DeleteToRecycleBin(const wchar_t *list)
{
    SHFILEOPSTRUCTW op;
    ZeroMemory(&op, sizeof(op));
    op.hwnd = g_hwnd;
    op.wFunc = FO_DELETE;
    op.pFrom = list;
    op.fFlags = FOF_ALLOWUNDO;
    SHFileOperationW(&op);
}

static BOOL OnDropFiles(HDROP drop, int idx, int at)
{
    UINT n, i;
    BOOL changed = FALSE;

    n = DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
    if (!n) return FALSE;
    for (i = 0; i < n; ++i) {
        UINT len = DragQueryFileW(drop, i, NULL, 0);
        if (!len || len >= MAX_PATH) return FALSE;
    }

    if (idx >= 0 && g_items[idx].kind == ITEM_TRASH) {
        wchar_t *list = (wchar_t *)calloc((size_t)n * MAX_PATH + 2, sizeof(wchar_t));
        size_t used = 0;
        if (list) {
            for (i = 0; i < n; i++) {
                UINT len = DragQueryFileW(drop, i, list + used, MAX_PATH);
                used += len + 1;
            }
            DeleteToRecycleBin(list);
            free(list);
        }
        CheckTrash();
    } else if (idx >= 0 && IsLaunchable(&g_items[idx])) {
        /* Dropped on a program: open the files with it. */
        for (i = 0; i < n; i++) {
            wchar_t file[MAX_PATH], args[MAX_PATH + 4];
            DragQueryFileW(drop, i, file, MAX_PATH);
            _snwprintf(args, MAX_PATH + 4, L"\"%ls\"", file);
            args[MAX_PATH + 3] = L'\0';
            ShellExecuteW(NULL, L"open", g_items[idx].target, args, NULL, SW_SHOWNORMAL);
        }
        g_items[idx].bounceStart = GetTickCount64();
        Anim_Start();
    } else {
        for (i = 0; i < n; i++) {
            wchar_t file[MAX_PATH];
            DragQueryFileW(drop, i, file, MAX_PATH);
            if (Pin_Insert(at, file)) {
                at++;
                changed = TRUE;
            }
        }
        if (changed) ApplySettingsChange(FALSE);
        if (!changed) return FALSE;
    }
    Redraw(FALSE);
    return TRUE;
}

/* WM_DROPFILES has no hover events. OLE supplies screen coordinates throughout the drag. */
static FORMATETC g_fileFormat = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
static BOOL g_registeredDrop, g_pinDrag;
static int g_fileTarget = -1;

static BOOL PinByDefault(HDROP files)
{
    wchar_t path[MAX_PATH];
    if (!DragQueryFileW(files, 0, path, MAX_PATH)) return FALSE;
    return Util_HasExt(path, L".lnk") || Util_HasExt(path, L".exe") ||
           Util_HasExt(path, L".url") || PathIsDirectoryW(path);
}

/* Use the unshifted slot for documents so moving the gap cannot change the action. */
static int FileTarget(float x, BOOL pin)
{
    int hit = HitIndex(x);
    if (hit >= 0 && g_items[hit].kind == ITEM_TRASH &&
        x >= g_items[hit].x && x < g_items[hit].x + g_items[hit].w) return hit;
    if (!pin) {
        float extra = g_count ? g_items[g_count - 1].shift * 0.5f : 0;
        for (int i = 0; i < g_pinned; ++i) {
            DockItem *it = &g_items[i];
            float center = it->x - it->shift + extra + it->w * 0.5f;
            if (IsLaunchable(it) && fabsf(x - center) < it->w * 0.32f) return i;
        }
    }
    return -1;
}

/* Static COM object, lifetime is the lifetime of the process. */
static ULONG WINAPI DropAddRef(IDropTarget *self) { (void)self; return 2; }
static ULONG WINAPI DropRelease(IDropTarget *self) { (void)self; return 1; }
static HRESULT WINAPI DropQuery(IDropTarget *self, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IDropTarget)) return E_NOINTERFACE;
    *out = self;
    DropAddRef(self);
    return S_OK;
}

static HRESULT WINAPI DropOver(IDropTarget *self, DWORD keys, POINTL pos, DWORD *effect)
{
    float x;
    DWORD allowed = *effect;
    (void)self; (void)keys;
    *effect = DROPEFFECT_NONE;
    if (!g_fileDrag || !(allowed & (DROPEFFECT_LINK | DROPEFFECT_COPY)) || !DockPoint(pos.x, pos.y, &x)) {
        if (g_dropAt >= 0) HostDockDragEnd();
        return S_OK;
    }
    g_fileTarget = FileTarget(x, g_pinDrag);
    int slot = g_fileTarget < 0 ? DropSlot(x) : -1;
    /* Close the gap before the pointer reaches the trash. Never slide it under the cursor. */
    DockItem *sep = &g_items[g_pinned + 1];
    if (slot >= 0 && (g_pinned >= CONFIG_MAX_PINNED || x >= sep->x - sep->shift * 0.5f)) {
        if (g_dropAt >= 0) HostDockDragEnd();
        return S_OK;
    }
    if (slot != g_dropAt || g_hover) {
        g_hover = FALSE;
        g_dropAt = slot;
        Redraw(FALSE);
    }
    /* Never report MOVE: the source must not delete a pinned or opened file. */
    *effect = (allowed & DROPEFFECT_LINK) ? DROPEFFECT_LINK : DROPEFFECT_COPY;
    return S_OK;
}

static HRESULT WINAPI DropEnter(IDropTarget *self, IDataObject *data, DWORD keys, POINTL pos, DWORD *effect)
{
    STGMEDIUM medium;
    g_fileDrag = SUCCEEDED(data->lpVtbl->GetData(data, &g_fileFormat, &medium));
    if (g_fileDrag) {
        g_pinDrag = PinByDefault((HDROP)medium.hGlobal);
        ReleaseStgMedium(&medium);
    }
    return DropOver(self, keys, pos, effect);
}

static HRESULT WINAPI DropLeave(IDropTarget *self)
{
    (void)self;
    g_fileDrag = FALSE;
    g_fileTarget = -1;
    HostDockDragEnd();
    return S_OK;
}

static HRESULT WINAPI DropCommit(IDropTarget *self, IDataObject *data, DWORD keys, POINTL pos, DWORD *effect)
{
    STGMEDIUM medium;
    DropOver(self, keys, pos, effect);
    int idx = g_fileTarget, slot = g_dropAt;
    DropLeave(self);
    if (*effect != DROPEFFECT_NONE) {
        if (FAILED(data->lpVtbl->GetData(data, &g_fileFormat, &medium))) *effect = DROPEFFECT_NONE;
        else {
            if (!OnDropFiles((HDROP)medium.hGlobal, idx, slot)) *effect = DROPEFFECT_NONE;
            ReleaseStgMedium(&medium);
        }
    }
    return S_OK;
}

static IDropTargetVtbl g_dropMethods = {
    DropQuery, DropAddRef, DropRelease, DropEnter, DropOver, DropLeave, DropCommit
};
static IDropTarget g_dropTarget = { &g_dropMethods };

/* ---------------------------------------------------------------- polling */

static void Poll(void)
{
    POINT p;

    GetCursorPos(&p);
    if (g_hover && g_dropAt < 0 && !g_pressed && !g_menuOpen && WindowFromPoint(p) != g_hwnd) {
        g_hover = FALSE;
        Redraw(FALSE);
    }

    g_pollCount++;
    g_summoned = Spotlight_IsVisible() || Launchpad_IsVisible();
    UpdateHideTarget();
    ApplyVisibility();

    if (g_pollCount % 20 == 0) {
        CheckFullscreen();
        /* Not while a menu is open: re-raising the dock would put it above the menu. */
        if (!g_menuOpen) SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (Running_Refresh()) Redraw(FALSE);
    }
    if (g_pollCount % 40 == 15) CheckTrash();
}
/* ---------------------------------------------------------------- window procedure */

static void EndPress(void)
{
    g_pressed = FALSE;
    g_dragging = FALSE;
    g_dragIdx = -1;
    if (GetCapture() == g_hwnd) ReleaseCapture();
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_MOUSEMOVE: {
        g_mouseX = (float)GET_X_LPARAM(lParam);
        g_mouseY = (float)GET_Y_LPARAM(lParam);
        g_kbSel = -1;                  /* the mouse takes over from the keyboard */
        if (!g_tracking) {
            TRACKMOUSEEVENT tme;
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            tme.dwHoverTime = 0;
            if (TrackMouseEvent(&tme)) g_tracking = TRUE;
        }
        g_hover = TRUE;
        if (g_pressed && !g_dragging && g_pressIdx >= 0 && g_pressIdx < g_pinned) {
            int dx = (int)g_mouseX - g_pressPt.x, dy = (int)g_mouseY - g_pressPt.y;
            if (dx * dx + dy * dy > (int)(36.0f * g_sc * g_sc)) {
                g_dragging = TRUE;
                g_dragIdx = g_pressIdx;
            }
        }
        if (g_dragging) {
            int j;
            Layout_Update(0.0f, FALSE);
            /* Hit test logical slots, never the moving icons. */
            for (j = 0; j < g_pinned; ++j) {
                float left = g_items[j].x - g_items[j].shift - g_m.gap * 0.5f;
                if (g_mouseX >= left && g_mouseX < left + g_items[j].w + g_m.gap) break;
            }
            if (j >= 0 && j < g_pinned && j != g_dragIdx) {
                Pin_Move(g_dragIdx, j);
                g_dragIdx = j;
            }
        }
        Redraw(FALSE);
        return 0;
    }

    case WM_MOUSELEAVE:
        g_tracking = FALSE;
        if (!g_pressed && !g_menuOpen) {
            g_hover = FALSE;
            Redraw(FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        int idx;
        g_mouseX = (float)GET_X_LPARAM(lParam);
        g_mouseY = (float)GET_Y_LPARAM(lParam);
        idx = HitIndex(g_mouseX);
        if (idx >= 0 && g_items[idx].kind != ITEM_SEP) {
            g_pressed = TRUE;
            g_pressIdx = idx;
            g_pressPt.x = (LONG)g_mouseX;
            g_pressPt.y = (LONG)g_mouseY;
            SetCapture(hwnd);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        BOOL wasDrag = g_dragging, outside;
        int pressIdx = g_pressIdx, dragIdx = g_dragIdx;
        g_mouseX = (float)GET_X_LPARAM(lParam);
        g_mouseY = (float)GET_Y_LPARAM(lParam);
        if (!g_pressed) return 0;
        outside = DragIsOutside();
        EndPress();
        if (wasDrag) {
            if (outside) {
                Pin_Remove(dragIdx);
                ApplySettingsChange(FALSE);
            } else SaveConfig();
        } else if (HitIndex(g_mouseX) == pressIdx) {
            Item_Activate(pressIdx);
        }
        Redraw(FALSE);
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (g_pressed && (HWND)lParam != hwnd) {
            g_pressed = FALSE;
            g_dragging = FALSE;
            g_dragIdx = -1;
            Redraw(FALSE);
        }
        return 0;

    case WM_RBUTTONUP:
        if (!g_pressed) {
            g_mouseX = (float)GET_X_LPARAM(lParam);
            g_mouseY = (float)GET_Y_LPARAM(lParam);
            ShowMenu(HitIndex(g_mouseX));
        }
        return 0;

    case WM_DROPFILES: {
        HDROP files = (HDROP)wParam;
        POINT pt;
        DragQueryPoint(files, &pt);
        OnDropFiles(files, FileTarget((float)pt.x, PinByDefault(files)), DropSlot((float)pt.x));
        DragFinish(files);
        return 0;
    }

    case WM_TRAY:
        if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_CONTEXTMENU) {
            g_menuFromTray = TRUE;
            ShowMenu(-1);
            g_menuFromTray = FALSE;
        } else if (LOWORD(lParam) == WM_LBUTTONUP) {
            OpenLaunchpad();
        }
        return 0;

    case WM_HOTKEY:
        if (!g_cfg.searchOn) return 0;
        Spotlight_Toggle(g_inst, &g_host);
        g_summoned = Spotlight_IsVisible();
        UpdateHideTarget();
        return 0;

    case WM_INDEX_DONE:
        if (Index_OnDone(lParam)) {
            Spotlight_OnIndexChanged();
            Launchpad_OnIndexChanged();
        }
        return 0;

    case WM_INDEX_CHANGED:     /* an app was installed or removed: rescan after things have settled */
        g_followUp = 0;
        SetTimer(hwnd, TIMER_RESCAN, RESCAN_DELAY, NULL);
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_RESCAN) {
            KillTimer(hwnd, TIMER_RESCAN);
            if (Spotlight_IsVisible()) {            /* never swap the index under an open result list */
                SetTimer(hwnd, TIMER_RESCAN, 1000, NULL);
            } else {
                Index_Rescan();
                if (!g_followUp) {                  /* the Apps folder lags behind uninstalls: look once more */
                    g_followUp = 1;
                    SetTimer(hwnd, TIMER_RESCAN, FOLLOWUP_DELAY, NULL);
                } else {
                    g_followUp = 0;
                }
            }
        } else if (wParam == TIMER_ANIM) OnAnim();
        else if (wParam == TIMER_POLL) Poll();
        return 0;

    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        Dock_Rebuild(TRUE);
        Redraw(TRUE);
        return 0;

    case WM_SETTINGCHANGE:
        if (lParam && lstrcmpW((LPCWSTR)lParam, L"ImmersiveColorSet") == 0) {      /* light or dark mode changed */
            BOOL dark = Theme_IsDark();
            if (dark != g_dark) {
                g_dark = dark;
                Redraw(TRUE);
            }
        }
        if (wParam == SPI_SETWORKAREA) {
            Dock_Rebuild(FALSE);
            Redraw(TRUE);
        }
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (g_registeredDrop) RevokeDragDrop(hwnd);
        KillTimer(hwnd, TIMER_ANIM);
        KillTimer(hwnd, TIMER_POLL);
        UnregisterHotKey(hwnd, HOTKEY_ID);
        if (g_trayOn) {
            g_cfg.dockOn = TRUE;        /* only so that Tray_Update removes the icon */
            Tray_Update();
        }
        Hotkey_CloseDialog();
        Spotlight_Shutdown();
        Index_Shutdown();
        Organizer_Close();
        Launchpad_Shutdown();
        PostQuitMessage(0);
        return 0;

    default:
        if (msg == g_msgOpen) {
            if (g_cfg.searchOn) Spotlight_Show(g_inst, &g_host);
            return 0;
        }
        if (g_msgTaskbar && msg == g_msgTaskbar) {      /* Explorer restarted: the tray icon is gone */
            g_trayOn = FALSE;
            Tray_Update();
            return 0;
        }
        if (msg == g_msgOrganize) {
            Organizer_ShowDialog(g_inst);
            return 0;
        }
        if (msg == g_msgSettings) {
            Hotkey_ShowDialog(g_inst, g_cfg.hkMod, g_cfg.hkVk, DockHotkeyApply);
            return 0;
        }
        if (msg == g_msgRescan) {
            Index_Rescan();
            return 0;
        }
        if (msg == g_msgToggle) {
            if (g_userHidden || g_hideTarget > 0.0f) {
                g_userHidden = FALSE;
                g_manualForeground = GetForegroundWindow();
            } else {
                g_userHidden = TRUE;
                g_manualForeground = NULL;
            }
            UpdateHideTarget();
            ApplyVisibility();
            return 0;
        }
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* ---------------------------------------------------------------- entry */

/* A WinDock running elevated would otherwise drop WM_CLOSE and the WinToolboxLite messages
 * sent by the base, which runs without administrator rights (UIPI). */
static void AllowBaseMessages(HWND hwnd)
{
    ChangeWindowMessageFilterEx(hwnd, WM_CLOSE, MSGFLT_ALLOW, NULL);
    ChangeWindowMessageFilterEx(hwnd, g_msgOpen, MSGFLT_ALLOW, NULL);
    ChangeWindowMessageFilterEx(hwnd, g_msgOrganize, MSGFLT_ALLOW, NULL);
    ChangeWindowMessageFilterEx(hwnd, g_msgToggle, MSGFLT_ALLOW, NULL);
    ChangeWindowMessageFilterEx(hwnd, g_msgSettings, MSGFLT_ALLOW, NULL);
    ChangeWindowMessageFilterEx(hwnd, g_msgRescan, MSGFLT_ALLOW, NULL);
}

int Dock_Run(HINSTANCE hInst, BOOL embedded)
{
    HANDLE mutex;
    INITCOMMONCONTROLSEX icc;
    WNDCLASSEXW wc;
    wchar_t paths[CONFIG_MAX_PINNED][MAX_PATH];
    int pinCount = 0, i;
    MSG msg;

    g_inst = hInst;
    g_embedded = embedded;

    mutex = CreateMutexW(NULL, TRUE, MUTEX_NAME);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return 0;
    }

    if (FAILED(OleInitialize(NULL))) {
        if (mutex) CloseHandle(mutex);
        return 1;
    }
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_HOTKEY_CLASS;
    InitCommonControlsEx(&icc);

    if (!Icons_Init()) {
        MessageBoxW(NULL, L"无法初始化 GDI+。", DOCK_APP_NAME, MB_OK | MB_ICONERROR);
        if (mutex) CloseHandle(mutex);
        OleUninitialize();
        return 1;
    }

    g_msgOpen = RegisterWindowMessageW(DOCK_MSG_OPEN);
    g_msgOrganize = RegisterWindowMessageW(DOCK_MSG_ORGANIZE);
    g_msgToggle = RegisterWindowMessageW(DOCK_MSG_TOGGLE);
    g_msgSettings = RegisterWindowMessageW(DOCK_MSG_SETTINGS);
    g_msgRescan = RegisterWindowMessageW(DOCK_MSG_RESCAN);
    g_msgTaskbar = RegisterWindowMessageW(L"TaskbarCreated");

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = DOCK_WND_CLASS;
    if (!RegisterClassExW(&wc)) {
        Icons_Shutdown();
        if (mutex) CloseHandle(mutex);
        OleUninitialize();
        return 1;
    }

    g_hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                             DOCK_WND_CLASS, DOCK_APP_NAME, WS_POPUP, 0, 0, 1, 1, NULL, NULL, hInst, NULL);
    if (!g_hwnd) {
        Icons_Shutdown();
        if (mutex) CloseHandle(mutex);
        OleUninitialize();
        return 1;
    }
    AllowBaseMessages(g_hwnd);
    g_registeredDrop = SUCCEEDED(RegisterDragDrop(g_hwnd, &g_dropTarget));
    if (!g_registeredDrop) DragAcceptFiles(g_hwnd, TRUE);

    g_sc = Util_DpiScale();
    Config_Load(&g_cfg, paths, &pinCount);
    Theme_SetMode(g_cfg.theme);
    g_dark = Theme_IsDark();


    /* Metrics need the item count, and icons need the cache size, so build in two passes. */
    g_pinned = 0;
    g_count = 0;
    Metrics_Compute();
    Items_SetPinned(paths, pinCount);
    Dock_Rebuild(FALSE);
    UpdateHideTarget();
    g_hideT = g_hideTarget;
    CheckTrash();
    Running_Refresh();

    Redraw(TRUE);
    ApplyVisibility();
    Tray_Update();
    SetTimer(g_hwnd, TIMER_POLL, POLL_MS, NULL);
    if (g_cfg.searchOn && !RegisterHotKey(g_hwnd, HOTKEY_ID, g_cfg.hkMod | MOD_NOREPEAT, g_cfg.hkVk)) {
        wchar_t key[64], msg2[200];
        Hotkey_Text(g_cfg.hkMod, g_cfg.hkVk, key, 64);
        _snwprintf(msg2, 200, L"无法注册呼出热键 %ls（可能被其他程序占用，比如另一个 CNLaunch）。\n可以在 Dock 的“应用（启动台）”图标上右键 > 呼出快捷键 里更换。", key);
        msg2[199] = L'\0';
        MessageBoxW(NULL, msg2, DOCK_APP_NAME, MB_OK | MB_ICONWARNING | MB_TOPMOST);
    }
    Index_Init(g_hwnd);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    for (i = 0; i < g_count; i++) {
        Icons_Free(g_items[i].icon);
        Icons_Free(g_items[i].iconBig);
    }
    Surface_Destroy();
    if (g_font) DeleteObject(g_font);
    Text_Shutdown();
    Icons_Shutdown();
    OleUninitialize();
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return (int)msg.wParam;
}
