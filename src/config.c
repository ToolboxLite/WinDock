#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <shlobj.h>
#include <shlwapi.h>
#include "config.h"
#include "util.h"

static BOOL ConfigPath(wchar_t *out, size_t cap)
{
    wchar_t dir[MAX_PATH];
    if (!Util_DataDir(dir, MAX_PATH)) return FALSE;
    _snwprintf(out, cap, L"%ls\\dock.ini", dir);
    out[cap - 1] = L'\0';
    return TRUE;
}

static int Clamp(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static void AddPath(wchar_t paths[][MAX_PATH], int *count, const wchar_t *path)
{
    if (*count >= CONFIG_MAX_PINNED || !path[0]) return;
    wcsncpy(paths[*count], path, MAX_PATH - 1);
    paths[*count][MAX_PATH - 1] = L'\0';
    (*count)++;
}

static void AddKnownFolder(wchar_t paths[][MAX_PATH], int *count, int csidl)
{
    wchar_t p[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, csidl, NULL, SHGFP_TYPE_CURRENT, p)) && PathIsDirectoryW(p)) {
        AddPath(paths, count, p);
    }
}

void Config_DefaultItems(wchar_t paths[][MAX_PATH], int *count)
{
    wchar_t profile[MAX_PATH], dl[MAX_PATH];

    *count = 0;
    AddPath(paths, count, L"shell:MyComputerFolder");
    AddPath(paths, count, L"shell:ControlPanelFolder");
    AddKnownFolder(paths, count, CSIDL_DESKTOPDIRECTORY);
    AddKnownFolder(paths, count, CSIDL_PERSONAL);
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROFILE, NULL, SHGFP_TYPE_CURRENT, profile))) {
        _snwprintf(dl, MAX_PATH, L"%ls\\Downloads", profile);
        dl[MAX_PATH - 1] = L'\0';
        if (PathIsDirectoryW(dl)) AddPath(paths, count, dl);
    }
    AddKnownFolder(paths, count, CSIDL_MYPICTURES);
}

static void Defaults(DockSettings *s, wchar_t paths[][MAX_PATH], int *count)
{
    s->iconSize = 48;
    s->zoom = 160;
    s->smartHide = TRUE;
    s->hkMod = MOD_ALT;
    s->hkVk = VK_SPACE;
    s->theme = 0;
    s->dockOn = TRUE;
    s->searchOn = TRUE;
    Config_DefaultItems(paths, count);
}
void Config_Load(DockSettings *s, wchar_t paths[][MAX_PATH], int *count)
{
    wchar_t file[MAX_PATH];
    wchar_t *text, *line, *next;

    Defaults(s, paths, count);
    if (!ConfigPath(file, MAX_PATH) || !(text = Util_ReadTextFile(file))) {
        return;
    }

    /* The file exists, so its item list replaces the defaults, even when empty. */
    *count = 0;
    for (line = text; line && *line; line = next) {
        wchar_t *eq, *end;
        next = wcschr(line, L'\n');
        if (next) *next++ = L'\0';
        end = line + wcslen(line);
        while (end > line && (end[-1] == L'\r' || end[-1] == L' ')) *--end = L'\0';

        eq = wcschr(line, L'=');
        if (!eq) continue;
        *eq++ = L'\0';
        if (wcscmp(line, L"size") == 0) s->iconSize = Clamp(_wtoi(eq), 32, 96);
        else if (wcscmp(line, L"zoom") == 0) s->zoom = Clamp(_wtoi(eq), 100, 250);
        else if (wcscmp(line, L"hidewhenopen") == 0) s->smartHide = _wtoi(eq) != 0;
        else if (wcscmp(line, L"hotkey_mod") == 0) s->hkMod = (UINT)_wtoi(eq);
        else if (wcscmp(line, L"hotkey_vk") == 0 && _wtoi(eq) > 0) s->hkVk = (UINT)_wtoi(eq);
        else if (wcscmp(line, L"theme") == 0) s->theme = Clamp(_wtoi(eq), 0, 2);
        else if (wcscmp(line, L"dock") == 0) s->dockOn = _wtoi(eq) != 0;
        else if (wcscmp(line, L"search") == 0) s->searchOn = _wtoi(eq) != 0;
        else if (wcscmp(line, L"item") == 0) AddPath(paths, count, eq);
    }
    free(text);
}

BOOL Config_Save(const DockSettings *s, const wchar_t *const *paths, int count)
{
    wchar_t file[MAX_PATH], num[32];
    TextBuf b = {0};
    BOOL ok;
    int i;

    if (!ConfigPath(file, MAX_PATH)) return FALSE;
    _snwprintf(num, 32, L"size=%d\n", s->iconSize);
    TextBuf_Append(&b, num);
    _snwprintf(num, 32, L"zoom=%d\n", s->zoom);
    TextBuf_Append(&b, num);
    _snwprintf(num, 32, L"hidewhenopen=%d\n", s->smartHide ? 1 : 0);
    TextBuf_Append(&b, num);
    _snwprintf(num, 32, L"hotkey_mod=%u\n", s->hkMod);
    TextBuf_Append(&b, num);
    _snwprintf(num, 32, L"hotkey_vk=%u\n", s->hkVk);
    TextBuf_Append(&b, num);
    _snwprintf(num, 32, L"theme=%d\n", s->theme);
    TextBuf_Append(&b, num);
    _snwprintf(num, 32, L"dock=%d\n", s->dockOn ? 1 : 0);
    TextBuf_Append(&b, num);
    _snwprintf(num, 32, L"search=%d\n", s->searchOn ? 1 : 0);
    TextBuf_Append(&b, num);
    for (i = 0; i < count; i++) {
        TextBuf_Append(&b, L"item=");
        TextBuf_Append(&b, paths[i]);
        TextBuf_Append(&b, L"\n");
    }
    ok = b.data ? Util_WriteTextFile(file, b.data) : FALSE;
    TextBuf_Free(&b);
    return ok;
}
