#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include "organizer.h"
#include "util.h"

#define ORGANIZED_DIR_NAME L"桌面整理"
#define WND_CLASS          L"WinDockOrganizerWnd"
#define MAX_ENTRIES        5000

#define IDC_MODE    3001
#define IDC_LNK     3002
#define IDC_LIST    3003
#define IDC_STATUS  3004
#define IDC_RUN     3005
#define IDC_UNDO    3006
#define IDC_OPEN    3007
#define IDC_CLOSE   3008
#define IDC_HINT    3009
#define IDC_MODELBL 3010

enum { MODE_TYPE = 0, MODE_MONTH = 1 };

typedef struct Category {
    const wchar_t *name;
    const wchar_t *exts;    /* ".jpg.png": every extension starts with a dot */
} Category;

static const Category kCategories[] = {
    { L"图片",   L".jpg.jpeg.png.gif.bmp.webp.heic.heif.svg.ico.tif.tiff.raw.psd.ai" },
    { L"文档",   L".doc.docx.xls.xlsx.ppt.pptx.pdf.txt.md.rtf.csv.odt.ods.odp.epub.wps.xmind.log" },
    { L"压缩包", L".zip.rar.7z.tar.gz.bz2.xz.tgz.cab" },
    { L"音频",   L".mp3.wav.flac.aac.ogg.m4a.wma.ape.mid" },
    { L"视频",   L".mp4.mkv.avi.mov.wmv.flv.webm.m4v.rmvb.mpg.mpeg" },
    { L"程序",   L".exe.msi.msix.appx.bat.cmd.ps1.iso.apk.jar.reg" },
    { L"代码",   L".c.h.cpp.hpp.cs.java.py.js.ts.json.html.css.xml.yaml.yml.sql.go.rs.sh.php.vue" },
};
#define CATEGORY_COUNT ((int)(sizeof(kCategories) / sizeof(kCategories[0])))
static const wchar_t kOtherName[] = L"其他";

typedef struct Entry {
    wchar_t name[MAX_PATH];
    wchar_t group[64];
} Entry;

static HINSTANCE g_inst;
static HWND g_wnd, g_list, g_status, g_run, g_undo, g_mode, g_lnk;
static HFONT g_font;
static Entry *g_entries;
static int g_entryCount;

/* ---- paths ---- */

/* WINDOCK_DESKTOP_DIR overrides the desktop folder, for testing or for a different folder to tidy. */
static BOOL DesktopDir(wchar_t *out)
{
    DWORD n = GetEnvironmentVariableW(L"WINDOCK_DESKTOP_DIR", out, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return TRUE;
    return SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, SHGFP_TYPE_CURRENT, out));
}

static BOOL RootDir(wchar_t *out)
{
    wchar_t desk[MAX_PATH];
    if (!DesktopDir(desk)) return FALSE;
    _snwprintf(out, MAX_PATH, L"%ls\\%ls", desk, ORGANIZED_DIR_NAME);
    out[MAX_PATH - 1] = L'\0';
    return TRUE;
}

static BOOL LogPath(wchar_t *out)
{
    wchar_t dir[MAX_PATH];
    if (!Util_DataDir(dir, MAX_PATH)) return FALSE;
    _snwprintf(out, MAX_PATH, L"%ls\\last-organize.log", dir);
    out[MAX_PATH - 1] = L'\0';
    return TRUE;
}

/* ---- classification ---- */

static const wchar_t *CategoryFor(const wchar_t *name)
{
    wchar_t ext[16];
    const wchar_t *dot = PathFindExtensionW(name);
    size_t n = wcslen(dot);
    int i;

    if (n < 2 || n >= sizeof(ext) / sizeof(ext[0])) return kOtherName;
    for (i = 0; i < (int)n; i++) ext[i] = (wchar_t)towlower(dot[i]);
    ext[n] = L'\0';

    for (i = 0; i < CATEGORY_COUNT; i++) {
        const wchar_t *p = kCategories[i].exts;
        while ((p = wcsstr(p, ext)) != NULL) {
            wchar_t after = p[n];
            if (after == L'.' || after == L'\0') return kCategories[i].name;
            p += n;
        }
    }
    return kOtherName;
}

static void MonthGroup(const FILETIME *ft, wchar_t *out, size_t cap)
{
    FILETIME local;
    SYSTEMTIME st;
    if (FileTimeToLocalFileTime(ft, &local) && FileTimeToSystemTime(&local, &st)) {
        _snwprintf(out, cap, L"%04d-%02d", st.wYear, st.wMonth);
        out[cap - 1] = L'\0';
    } else {
        wcsncpy(out, kOtherName, cap - 1);
        out[cap - 1] = L'\0';
    }
}

/* ---- scanning ---- */

static void ClearEntries(void)
{
    free(g_entries);
    g_entries = NULL;
    g_entryCount = 0;
}

static void Scan(int mode, BOOL includeShortcuts)
{
    wchar_t desk[MAX_PATH], pattern[MAX_PATH + 4];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int cap = 64;

    ClearEntries();
    if (!DesktopDir(desk)) return;
    _snwprintf(pattern, MAX_PATH + 4, L"%ls\\*", desk);
    pattern[MAX_PATH + 3] = L'\0';

    g_entries = (Entry *)malloc(sizeof(Entry) * (size_t)cap);
    if (!g_entries) return;

    h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        Entry *e;
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        if (_wcsicmp(fd.cFileName, L"desktop.ini") == 0) continue;
        if (!includeShortcuts && (Util_HasExt(fd.cFileName, L".lnk") || Util_HasExt(fd.cFileName, L".url"))) continue;
        if (g_entryCount >= MAX_ENTRIES) break;

        if (g_entryCount == cap) {
            Entry *grown;
            cap *= 2;
            grown = (Entry *)realloc(g_entries, sizeof(Entry) * (size_t)cap);
            if (!grown) break;
            g_entries = grown;
        }
        e = &g_entries[g_entryCount++];
        wcsncpy(e->name, fd.cFileName, MAX_PATH - 1);
        e->name[MAX_PATH - 1] = L'\0';
        if (mode == MODE_MONTH) {
            MonthGroup(&fd.ftLastWriteTime, e->group, 64);
        } else {
            wcsncpy(e->group, CategoryFor(fd.cFileName), 63);
            e->group[63] = L'\0';
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

/* ---- moving and undoing ---- */

/* Builds a destination path that does not exist yet: "a.txt", then "a (1).txt", and so on. */
static void UniquePath(const wchar_t *dir, const wchar_t *name, wchar_t *out)
{
    int n;
    _snwprintf(out, MAX_PATH, L"%ls\\%ls", dir, name);
    out[MAX_PATH - 1] = L'\0';
    for (n = 1; PathFileExistsW(out) && n < 1000; n++) {
        wchar_t base[MAX_PATH];
        const wchar_t *ext = PathFindExtensionW(name);
        size_t baseLen = (size_t)(ext - name);
        if (baseLen >= MAX_PATH) baseLen = MAX_PATH - 1;
        wcsncpy(base, name, baseLen);
        base[baseLen] = L'\0';
        _snwprintf(out, MAX_PATH, L"%ls\\%ls (%d)%ls", dir, base, n, ext);
        out[MAX_PATH - 1] = L'\0';
    }
}

static int RunMove(HWND owner, int *failed)
{
    wchar_t desk[MAX_PATH], root[MAX_PATH], logFile[MAX_PATH];
    TextBuf log = {0};
    int i, moved = 0;

    *failed = 0;
    if (!DesktopDir(desk) || !RootDir(root) || !LogPath(logFile)) return 0;

    for (i = 0; i < g_entryCount; i++) {
        wchar_t src[MAX_PATH], dir[MAX_PATH], dst[MAX_PATH];
        const Entry *e = &g_entries[i];

        _snwprintf(src, MAX_PATH, L"%ls\\%ls", desk, e->name);
        src[MAX_PATH - 1] = L'\0';
        _snwprintf(dir, MAX_PATH, L"%ls\\%ls", root, e->group);
        dir[MAX_PATH - 1] = L'\0';

        if (SHCreateDirectoryExW(owner, dir, NULL) != ERROR_SUCCESS && !PathIsDirectoryW(dir)) {
            (*failed)++;
            continue;
        }
        UniquePath(dir, e->name, dst);
        if (MoveFileExW(src, dst, MOVEFILE_COPY_ALLOWED)) {
            TextBuf_Append(&log, src);
            TextBuf_Append(&log, L"\t");
            TextBuf_Append(&log, dst);
            TextBuf_Append(&log, L"\n");
            moved++;
        } else {
            (*failed)++;
        }
    }
    if (log.data) Util_WriteTextFile(logFile, log.data);
    TextBuf_Free(&log);
    return moved;
}

void Organizer_Undo(HWND owner)
{
    wchar_t logFile[MAX_PATH], root[MAX_PATH];
    wchar_t *text, *line, *next;
    int restored = 0, failed = 0;
    wchar_t msg[160];

    if (!LogPath(logFile) || !RootDir(root)) return;
    text = Util_ReadTextFile(logFile);
    if (!text) {
        MessageBoxW(owner, L"没有可以撤销的整理记录。", L"桌面整理", MB_OK | MB_ICONINFORMATION);
        return;
    }

    for (line = text; line && *line; line = next) {
        wchar_t *tab;
        next = wcschr(line, L'\n');
        if (next) *next++ = L'\0';
        tab = wcschr(line, L'\t');
        if (!tab) continue;
        *tab++ = L'\0';

        if (!PathFileExistsW(tab)) {
            failed++;
        } else {
            wchar_t back[MAX_PATH], parent[MAX_PATH];
            wchar_t srcDir[MAX_PATH];
            /* The original name may be taken again by a new file; keep both. */
            wcsncpy(srcDir, line, MAX_PATH - 1);
            srcDir[MAX_PATH - 1] = L'\0';
            PathRemoveFileSpecW(srcDir);
            UniquePath(srcDir, PathFindFileNameW(line), back);
            if (MoveFileExW(tab, back, MOVEFILE_COPY_ALLOWED)) {
                restored++;
                wcsncpy(parent, tab, MAX_PATH - 1);
                parent[MAX_PATH - 1] = L'\0';
                PathRemoveFileSpecW(parent);
                RemoveDirectoryW(parent);   /* only succeeds when empty */
            } else {
                failed++;
            }
        }
    }
    free(text);
    RemoveDirectoryW(root);
    if (failed == 0) DeleteFileW(logFile);

    _snwprintf(msg, 160, L"已还原 %d 个文件%ls", restored, failed ? L"，部分文件已被移动或删除，没有还原。" : L"。");
    msg[159] = L'\0';
    MessageBoxW(owner, msg, L"桌面整理", MB_OK | (failed ? MB_ICONWARNING : MB_ICONINFORMATION));
}

void Organizer_OpenFolder(void)
{
    wchar_t root[MAX_PATH];
    if (!RootDir(root)) return;
    CreateDirectoryW(root, NULL);
    ShellExecuteW(NULL, L"open", root, NULL, NULL, SW_SHOWNORMAL);
}

/* ---- window ---- */

static int S(int v)
{
    return (int)((float)v * Util_DpiScale() + 0.5f);
}

static int CurrentMode(void)
{
    int sel = (int)SendMessageW(g_mode, CB_GETCURSEL, 0, 0);
    return sel == MODE_MONTH ? MODE_MONTH : MODE_TYPE;
}

static BOOL UndoAvailable(void)
{
    wchar_t logFile[MAX_PATH];
    return LogPath(logFile) && PathFileExistsW(logFile);
}

static void Refresh(void)
{
    int i;
    wchar_t text[128];

    Scan(CurrentMode(), SendMessageW(g_lnk, BM_GETCHECK, 0, 0) == BST_CHECKED);

    SendMessageW(g_list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_list);
    for (i = 0; i < g_entryCount; i++) {
        LVITEMW it;
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT;
        it.iItem = i;
        it.pszText = g_entries[i].name;
        ListView_InsertItem(g_list, &it);
        ListView_SetItemText(g_list, i, 1, g_entries[i].group);
    }
    SendMessageW(g_list, WM_SETREDRAW, TRUE, 0);

    if (g_entryCount > 0) {
        _snwprintf(text, 128, L"桌面上有 %d 个可以整理的文件。", g_entryCount);
        text[127] = L'\0';
    } else {
        wcscpy(text, L"桌面上没有需要整理的文件。");
    }
    SetWindowTextW(g_status, text);
    EnableWindow(g_run, g_entryCount > 0);
    EnableWindow(g_undo, UndoAvailable());
}

static HWND MakeChild(HWND parent, const wchar_t *cls, const wchar_t *text, DWORD style, DWORD exStyle,
                      int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h),
                             parent, (HMENU)(INT_PTR)id, g_inst, NULL);
    return c;
}

static BOOL CALLBACK SetFontCb(HWND h, LPARAM font)
{
    SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    return TRUE;
}

static void CreateControls(HWND hwnd)
{
    NONCLIENTMETRICSW ncm;
    LVCOLUMNW col;
    const int W = 640;

    ZeroMemory(&ncm, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);

    MakeChild(hwnd, L"STATIC", L"把桌面上零散的文件移动到「桌面\\桌面整理」下的分类文件夹。文件夹和隐藏文件不会被移动，可以随时撤销。",
              SS_LEFT, 0, 16, 14, W - 32, 36, IDC_HINT);
    MakeChild(hwnd, L"STATIC", L"整理方式", SS_LEFT, 0, 16, 62, 70, 20, IDC_MODELBL);
    g_mode = MakeChild(hwnd, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0, 90, 58, 150, 120, IDC_MODE);
    SendMessageW(g_mode, CB_ADDSTRING, 0, (LPARAM)L"按文件类型");
    SendMessageW(g_mode, CB_ADDSTRING, 0, (LPARAM)L"按修改月份");
    SendMessageW(g_mode, CB_SETCURSEL, MODE_TYPE, 0);
    g_lnk = MakeChild(hwnd, L"BUTTON", L"同时整理快捷方式（.lnk、.url）", BS_AUTOCHECKBOX | WS_TABSTOP, 0, 262, 60, 300, 22, IDC_LNK);

    g_list = MakeChild(hwnd, WC_LISTVIEWW, L"", LVS_REPORT | LVS_SHOWSELALWAYS | WS_TABSTOP, WS_EX_CLIENTEDGE,
                       16, 94, W - 32, 290, IDC_LIST);
    ListView_SetExtendedListViewStyle(g_list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    ZeroMemory(&col, sizeof(col));
    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.pszText = L"文件";
    col.cx = S(380);
    ListView_InsertColumn(g_list, 0, &col);
    col.pszText = L"移动到";
    col.cx = S(190);
    ListView_InsertColumn(g_list, 1, &col);

    g_status = MakeChild(hwnd, L"STATIC", L"", SS_LEFT, 0, 16, 396, W - 32, 20, IDC_STATUS);
    g_run = MakeChild(hwnd, L"BUTTON", L"开始整理", BS_DEFPUSHBUTTON | WS_TABSTOP, 0, 16, 424, 100, 30, IDC_RUN);
    g_undo = MakeChild(hwnd, L"BUTTON", L"撤销上次整理", BS_PUSHBUTTON | WS_TABSTOP, 0, 126, 424, 110, 30, IDC_UNDO);
    MakeChild(hwnd, L"BUTTON", L"打开整理文件夹", BS_PUSHBUTTON | WS_TABSTOP, 0, 246, 424, 120, 30, IDC_OPEN);
    MakeChild(hwnd, L"BUTTON", L"关闭", BS_PUSHBUTTON | WS_TABSTOP, 0, W - 16 - 90, 424, 90, 30, IDC_CLOSE);

    EnumChildWindows(hwnd, SetFontCb, (LPARAM)g_font);
}

static void DoRun(HWND hwnd)
{
    wchar_t msg[160];
    int moved, failed = 0;

    EnableWindow(g_run, FALSE);
    moved = RunMove(hwnd, &failed);
    if (failed > 0) {
        _snwprintf(msg, 160, L"已整理 %d 个文件，%d 个文件移动失败（可能正在被使用）。", moved, failed);
    } else {
        _snwprintf(msg, 160, L"已整理 %d 个文件。需要的话可以点“撤销上次整理”。", moved);
    }
    msg[159] = L'\0';
    MessageBoxW(hwnd, msg, L"桌面整理", MB_OK | (failed ? MB_ICONWARNING : MB_ICONINFORMATION));
    Refresh();
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE:
        g_wnd = hwnd;
        CreateControls(hwnd);
        Refresh();
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_MODE:
            if (HIWORD(wParam) == CBN_SELCHANGE) Refresh();
            break;
        case IDC_LNK:
            Refresh();
            break;
        case IDC_RUN:
            DoRun(hwnd);
            break;
        case IDC_UNDO:
            Organizer_Undo(hwnd);
            Refresh();
            break;
        case IDC_OPEN:
            Organizer_OpenFolder();
            break;
        case IDC_CLOSE:
            DestroyWindow(hwnd);
            break;
        }
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE) Refresh();   /* the desktop may have changed meanwhile */
        return 0;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        ClearEntries();
        if (g_font) DeleteObject(g_font);
        g_font = NULL;
        g_wnd = g_list = g_status = g_run = g_undo = g_mode = g_lnk = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void Organizer_ShowDialog(HINSTANCE hInst)
{
    WNDCLASSEXW wc;
    RECT rc, work;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    int w, h;

    if (g_wnd) {
        if (IsIconic(g_wnd)) ShowWindow(g_wnd, SW_RESTORE);
        SetForegroundWindow(g_wnd);
        return;
    }
    g_inst = hInst;

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = WND_CLASS;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;

    SetRect(&rc, 0, 0, S(640), S(470));
    AdjustWindowRect(&rc, style, FALSE);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);

    CreateWindowExW(0, WND_CLASS, L"桌面整理", style,
                    work.left + (work.right - work.left - w) / 2, work.top + (work.bottom - work.top - h) / 2, w, h,
                    NULL, NULL, hInst, NULL);
    if (g_wnd) {
        ShowWindow(g_wnd, SW_SHOWNORMAL);
        /* Toggling topmost raises the window even when Windows refuses to give this process the foreground. */
        SetWindowPos(g_wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetWindowPos(g_wnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetForegroundWindow(g_wnd);
    }
}

void Organizer_Close(void)
{
    if (g_wnd) DestroyWindow(g_wnd);
}
