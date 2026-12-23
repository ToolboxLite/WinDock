#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdio.h>
#include <wchar.h>
#include <commctrl.h>
#include "hotkey.h"
#include "util.h"

#define WND_CLASS       L"WinDockHotkeyWnd"
#define IDC_HK          301
#define IDC_SET         302
#define IDC_DEFAULT     303
#define IDC_STATUS      304

static HWND g_wnd;
static HFONT g_font;
static HotkeyApply g_apply;
static UINT g_mod = MOD_ALT, g_vk = VK_SPACE;

static UINT hk_to_mod(UINT hm)
{
    UINT m = 0;
    if (hm & HOTKEYF_SHIFT) m |= MOD_SHIFT;
    if (hm & HOTKEYF_CONTROL) m |= MOD_CONTROL;
    if (hm & HOTKEYF_ALT) m |= MOD_ALT;
    return m;
}

static UINT mod_to_hk(UINT m)
{
    UINT h = 0;
    if (m & MOD_SHIFT) h |= HOTKEYF_SHIFT;
    if (m & MOD_CONTROL) h |= HOTKEYF_CONTROL;
    if (m & MOD_ALT) h |= HOTKEYF_ALT;
    return h;
}

void Hotkey_Text(UINT mod, UINT vk, wchar_t *out, int cap)
{
    wchar_t key[64] = L"";
    LONG sc = (LONG)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16;

    out[0] = 0;
    if (mod & MOD_CONTROL) wcscat(out, L"Ctrl+");
    if (mod & MOD_ALT) wcscat(out, L"Alt+");
    if (mod & MOD_SHIFT) wcscat(out, L"Shift+");
    if (mod & MOD_WIN) wcscat(out, L"Win+");
    if ((vk >= 0x21 && vk <= 0x2E) || vk == VK_DIVIDE || vk == VK_NUMLOCK) sc |= 1 << 24;
    if (!GetKeyNameTextW(sc, key, 64)) swprintf(key, 64, L"0x%02X", vk);
    wcsncat(out, key, (size_t)cap - wcslen(out) - 1);
}

static void SetStatus(const wchar_t *msg)
{
    SetDlgItemTextW(g_wnd, IDC_STATUS, msg);
}

static void Apply(UINT mod, UINT vk)
{
    wchar_t key[64], msg[160];

    Hotkey_Text(mod, vk, key, 64);
    if (g_apply && g_apply(mod, vk)) {
        g_mod = mod;
        g_vk = vk;
        _snwprintf(msg, 160, L"呼出热键已设置为 %ls。", key);
    } else {
        _snwprintf(msg, 160, L"无法注册 %ls（被系统或其他程序占用），已保持原设置。", key);
    }
    msg[159] = L'\0';
    SetStatus(msg);
}

static HWND MakeChild(HWND parent, const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExW(wcscmp(cls, L"EDIT") == 0 ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | style,
                             x, y, w, h, parent, (HMENU)(INT_PTR)id, NULL, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
    return c;
}

static int S(int v)
{
    return (int)((float)v * Util_DpiScale() + 0.5f);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CREATE: {
        HWND hk;
        NONCLIENTMETRICSW ncm;
        g_wnd = h;
        ZeroMemory(&ncm, sizeof(ncm));
        ncm.cbSize = sizeof(ncm);
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
        g_font = CreateFontIndirectW(&ncm.lfMessageFont);
        MakeChild(h, L"STATIC", L"按下想用的组合键，用来呼出搜索和 Dock：", 0, S(16), S(16), S(468), S(22), 0);
        hk = MakeChild(h, HOTKEY_CLASSW, L"", WS_TABSTOP | WS_BORDER, S(16), S(44), S(240), S(28), IDC_HK);
        SendMessageW(hk, HKM_SETRULES, HKCOMB_NONE | HKCOMB_S, HOTKEYF_ALT);
        SendMessageW(hk, HKM_SETHOTKEY, MAKEWORD(g_vk, mod_to_hk(g_mod)), 0);
        MakeChild(h, L"BUTTON", L"应用", WS_TABSTOP | BS_PUSHBUTTON, S(268), S(44), S(70), S(28), IDC_SET);
        MakeChild(h, L"BUTTON", L"恢复默认 (Alt+Space)", WS_TABSTOP | BS_PUSHBUTTON, S(346), S(44), S(138), S(28), IDC_DEFAULT);
        MakeChild(h, L"STATIC", L"", 0, S(16), S(90), S(468), S(38), IDC_STATUS);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_SET: {
            LRESULT r = SendDlgItemMessageW(h, IDC_HK, HKM_GETHOTKEY, 0, 0);
            if (!LOBYTE(r)) {
                SetStatus(L"请先按下要设置的快捷键。");
                break;
            }
            Apply(hk_to_mod(HIBYTE(r)), LOBYTE(r));
            break;
        }
        case IDC_DEFAULT:
            SendDlgItemMessageW(h, IDC_HK, HKM_SETHOTKEY, MAKEWORD(VK_SPACE, HOTKEYF_ALT), 0);
            Apply(MOD_ALT, VK_SPACE);
            break;
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        g_wnd = NULL;
        if (g_font) DeleteObject(g_font);
        g_font = NULL;
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void Hotkey_ShowDialog(HINSTANCE hInst, UINT mod, UINT vk, HotkeyApply apply)
{
    WNDCLASSEXW wc;
    RECT r = { 0, 0, S(500), S(144) }, work;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;

    if (g_wnd) {
        ShowWindow(g_wnd, SW_SHOWNORMAL);
        SetForegroundWindow(g_wnd);
        return;
    }
    g_apply = apply;
    g_mod = mod;
    g_vk = vk;

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = WND_CLASS;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;

    AdjustWindowRect(&r, style, FALSE);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    CreateWindowExW(0, WND_CLASS, L"WinDock - 呼出快捷键", style | WS_VISIBLE,
                    work.left + (work.right - work.left - (r.right - r.left)) / 2,
                    work.top + (work.bottom - work.top - (r.bottom - r.top)) / 2,
                    r.right - r.left, r.bottom - r.top, NULL, NULL, hInst, NULL);
    if (g_wnd) {
        SetWindowPos(g_wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetWindowPos(g_wnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetForegroundWindow(g_wnd);
    }
}

void Hotkey_CloseDialog(void)
{
    if (g_wnd) DestroyWindow(g_wnd);
}
