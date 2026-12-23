/*
 * Search index, merged from CNLaunch. The tables, the pinyin keys, the scoring and the usage
 * learning are CNLaunch's; scanning runs on a worker thread and results are cached on disk so the
 * launcher has data the moment it is opened.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include "index.h"
#include "icons.h"
#include "util.h"
#include "pytab.h"
#include "index_data.h"

#define MAX_HITS 16

typedef struct IndexData {
    IndexItem *items;
    int count, cap;
} IndexData;

static IndexData g_data;
static HWND g_notify;
static volatile LONG g_building;
static wchar_t g_cmdPath[MAX_PATH], g_terminalPath[MAX_PATH];

/* ---------------------------------------------------------------- pinyin */

/* First reading of a Han character, or NULL. */
static const char *pinyin_of(wchar_t c)
{
    int lo = 0, hi = (int)(sizeof(g_pytab) / sizeof(g_pytab[0])) - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (g_pytab[mid].cp == (unsigned short)c) return g_pytab[mid].py;
        if (g_pytab[mid].cp < (unsigned short)c) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

/* Builds initials ("txsp") and full pinyin ("tengxunshipin") of a name. */
static void make_keys(const wchar_t *s, wchar_t **initials, wchar_t **full)
{
    size_t n = wcslen(s), i, k = 0, f = 0;
    wchar_t *ini = (wchar_t *)calloc(n + 1, sizeof(wchar_t));
    wchar_t *ful = (wchar_t *)calloc(n * 8 + 1, sizeof(wchar_t));
    int newWord = 1;

    for (i = 0; i < n; i++) {
        wchar_t c = s[i];
        if (c < 0x80) {
            if (iswalnum(c)) {
                if (newWord || iswdigit(c)) ini[k++] = towlower(c);
                ful[f++] = towlower(c);
                newWord = 0;
            } else {
                newWord = 1;
            }
        } else {
            const char *py = pinyin_of(c);
            if (py) {
                ini[k++] = (wchar_t)py[0];
                for (; *py && *py != ','; py++) ful[f++] = (wchar_t)*py;
            }
            newWord = 1;
        }
    }
    ini[k] = 0;
    ful[f] = 0;
    *initials = ini;
    *full = ful;
}

/* ---------------------------------------------------------------- building the data */

static void Data_Free(IndexData *d)
{
    int i;
    for (i = 0; i < d->count; i++) {
        IndexItem *it = &d->items[i];
        free(it->name);
        free(it->lname);
        free(it->initials);
        free(it->full);
        free(it->path);
        free(it->alias);
        free(it->aliasIni);
        free(it->aliasFull);
        free(it->args);
        free(it->iconPath);
    }
    free(d->items);
    d->items = NULL;
    d->count = d->cap = 0;
}

/*
 * Appends an item without any filtering. `alias` is the keyword list, or NULL to look it up in g_alias
 * (an empty string means no keywords at all).
 */
static int Data_Push(IndexData *d, IndexKind kind, const wchar_t *name, const wchar_t *path, const wchar_t *alias,
                     const wchar_t *iconSrc, const wchar_t *args)
{
    IndexItem *it;
    size_t i;

    if (d->count == d->cap) {
        int cap = d->cap ? d->cap * 2 : 256;
        IndexItem *grown = (IndexItem *)realloc(d->items, sizeof(IndexItem) * (size_t)cap);
        if (!grown) return -1;
        d->items = grown;
        d->cap = cap;
    }
    it = &d->items[d->count];
    memset(it, 0, sizeof(*it));
    it->name = _wcsdup(name);
    it->lname = _wcsdup(name);
    _wcslwr(it->lname);
    make_keys(name, &it->initials, &it->full);
    it->path = _wcsdup(path);
    if (iconSrc && iconSrc[0]) it->iconPath = _wcsdup(iconSrc);
    if (args && args[0]) it->args = _wcsdup(args);
    if (!alias) {
        for (i = 0; i < sizeof(g_alias) / sizeof(g_alias[0]); i++) {
            if (wcsstr(it->lname, g_alias[i].match)) {
                alias = g_alias[i].aliases;
                break;
            }
        }
    }
    if (alias && alias[0]) {
        it->alias = _wcsdup(alias);
        _wcslwr(it->alias);
        make_keys(it->alias, &it->aliasIni, &it->aliasFull);
    }
    it->kind = kind;
    return d->count++;
}

static int is_junk(const wchar_t *n)
{
    wchar_t l[MAX_PATH];
    wcsncpy(l, n, MAX_PATH - 1);
    l[MAX_PATH - 1] = 0;
    _wcslwr(l);
    return wcsstr(l, L"uninstall") || wcsstr(l, L"卸载") || wcsstr(l, L"readme");
}

/* Ends with one of the listed extensions (compared without case). */
static int has_ext_in(const wchar_t *s, const wchar_t *const *list, size_t n)
{
    const wchar_t *e = wcsrchr(s, L'.');
    size_t i;
    if (!e) return 0;
    for (i = 0; i < n; i++) {
        if (_wcsicmp(e, list[i]) == 0) return 1;
    }
    return 0;
}

/* Documents, web pages and similar files: never an app, whether they are a shortcut's target or a display name. */
static const wchar_t *const k_docExt[] = {
    L".html", L".htm", L".mht", L".txt", L".md", L".log", L".ini", L".xml", L".json", L".rtf", L".pdf", L".chm", L".hlp",
    L".doc", L".docx", L".xls", L".xlsx", L".ppt", L".pptx", L".csv", L".url", L".website", L".png", L".jpg", L".gif"
};

/* What a Start menu shortcut may point at to count as a program. */
static const wchar_t *const k_runExt[] = {
    L".exe", L".com", L".bat", L".cmd", L".msc", L".cpl", L".vbs", L".ps1", L".jar", L".lnk", L".appref-ms"
};

/*
 * Names that cannot belong to an app: leftover file extensions ("Release Notes.html"), unresolved
 * resource strings ("ms-resource:AppName"), GUIDs, and package ids shown instead of a title
 * ("Microsoft.Windows.Cortana").
 */
static int bad_app_name(const wchar_t *name)
{
    const wchar_t *p;
    int dots = 0, ascii = 1, space = 0;

    if (!name[0]) return 1;
    if (!_wcsnicmp(name, L"ms-resource:", 12) || name[0] == L'@' || wcschr(name, L'{')) return 1;
    if (has_ext_in(name, k_docExt, sizeof(k_docExt) / sizeof(k_docExt[0]))) return 1;
    for (p = name; *p; p++) {
        if (*p == L'.') dots++;
        if (*p == L' ') space = 1;
        if (*p >= 0x80) ascii = 0;
    }
    if (ascii && !space && dots >= 2) return 1;
    return 0;
}

/* Reads a Start menu shortcut and decides whether it starts a program. Shortcuts the shell cannot read as a file path (Store apps, installer-advertised) are kept. */
static int lnk_starts_program(const wchar_t *lnk)
{
    wchar_t target[MAX_PATH];
    const wchar_t *file;
    DWORD attr;

    if (!Icons_ResolveShortcut(lnk, target, MAX_PATH)) return 1;
    PathUnquoteSpacesW(target);
    if (!target[0]) return 1;
    attr = GetFileAttributesW(target);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) return 0;   /* a folder */
    if (!has_ext_in(target, k_runExt, sizeof(k_runExt) / sizeof(k_runExt[0]))) return 0;  /* document, web page, installer, ... */
    file = PathFindFileNameW(target);
    if (!_wcsnicmp(file, L"unins", 5) || StrStrIW(file, L"uninstall")) return 0;
    return 1;
}

/* Adds an item unless it is junk or an item with the same name exists already. */
static void add_item_ex(IndexData *d, IndexKind kind, const wchar_t *file, const wchar_t *full, int stripExt,
                        const wchar_t *alias, const wchar_t *iconSrc, const wchar_t *args)
{
    wchar_t name[MAX_PATH];
    wchar_t *dot;
    int i;

    wcsncpy(name, file, MAX_PATH - 1);
    name[MAX_PATH - 1] = 0;
    dot = stripExt ? wcsrchr(name, L'.') : NULL;
    if (dot) *dot = 0;
    if (is_junk(name)) return;
    if (kind == IDX_APP && bad_app_name(name)) return;
    for (i = 0; i < d->count; i++) {
        if (_wcsicmp(d->items[i].name, name) == 0) return;
    }
    Data_Push(d, kind, name, full, alias, iconSrc, args);
}

static void add_item(IndexData *d, IndexKind kind, const wchar_t *file, const wchar_t *full, int stripExt)
{
    add_item_ex(d, kind, file, full, stripExt, NULL, NULL, NULL);
}

/* Built-in system tools, added if the Start menu did not already provide them. */
static void add_system_items(IndexData *d)
{
    wchar_t sys[MAX_PATH], exe[MAX_PATH], hosts[MAX_PATH], args[MAX_PATH + 3];
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    size_t i;

    if (n && n < MAX_PATH) {
        for (i = 0; i < sizeof(g_dialogs) / sizeof(g_dialogs[0]); i++) {
            if (!PathCombineW(exe, sys, g_dialogs[i].exe) || !PathFileExistsW(exe)) continue;
            add_item_ex(d, IDX_TOOL, g_dialogs[i].name, exe, 0, g_dialogs[i].alias, NULL, g_dialogs[i].args);
        }
        if (PathCombineW(exe, sys, L"rundll32.exe") && PathFileExistsW(exe)) {
            add_item_ex(d, IDX_TOOL, L"环境变量", exe, 0,
                        L"env path environment variables 系统变量 用户变量 java_home android_home",
                        SETTINGS_ICON, L"sysdm.cpl,EditEnvironmentVariables");
        }
        if (PathCombineW(exe, sys, L"notepad.exe") && PathFileExistsW(exe) &&
            PathCombineW(hosts, sys, L"drivers\\etc\\hosts") && PathFileExistsW(hosts)) {
            swprintf(args, MAX_PATH + 3, L"\"%ls\"", hosts);
            add_item_ex(d, IDX_TOOL, L"编辑 Hosts 文件", exe, 0, L"hosts 域名映射 本地域名 主机文件", NULL, args);
        }
    }
    for (i = 0; i < sizeof(g_system) / sizeof(g_system[0]); i++) {
        wchar_t full[MAX_PATH];
        int isUri = _wcsnicmp(g_system[i].target, L"ms-settings:", 12) == 0;
        if (isUri) {
            add_item_ex(d, IDX_SETTING, g_system[i].name, g_system[i].target, 0, g_system[i].alias, SETTINGS_ICON, NULL);
        } else if (SearchPathW(NULL, g_system[i].target, NULL, MAX_PATH, full, NULL)) {
            add_item_ex(d, IDX_TOOL, g_system[i].name, full, 0, g_system[i].alias, NULL, NULL);
        }
    }
}

static void scan_dir(IndexData *d, const wchar_t *dir, int depth, IndexKind lnkKind)
{
    wchar_t pat[MAX_PATH], full[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;

    swprintf(pat, MAX_PATH, L"%ls\\*", dir);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.cFileName[0] == L'.') continue;
        swprintf(full, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < 4) scan_dir(d, full, depth + 1, lnkKind);
        } else {
            wchar_t *ext = wcsrchr(fd.cFileName, L'.');
            if (!ext) continue;
            if (!_wcsicmp(ext, L".lnk") || !_wcsicmp(ext, L".appref-ms")) {
                if (lnkKind == IDX_APP && !_wcsicmp(ext, L".lnk") && !lnk_starts_program(full)) continue;
                add_item(d, lnkKind, fd.cFileName, full, 1);
            } else if (!_wcsicmp(ext, L".exe") || !_wcsicmp(ext, L".url")) {
                add_item(d, lnkKind == IDX_APP ? IDX_OTHER : lnkKind, fd.cFileName, full, 1);
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

/* Names of the entries Windows itself shows in its "All apps" list. */
typedef struct NameSet {
    wchar_t **v;
    int n, cap;
} NameSet;

static void NameSet_Add(NameSet *s, const wchar_t *name)
{
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 128;
        wchar_t **grown = (wchar_t **)realloc(s->v, sizeof(wchar_t *) * (size_t)cap);
        if (!grown) return;
        s->v = grown;
        s->cap = cap;
    }
    s->v[s->n] = _wcsdup(name);
    if (s->v[s->n]) s->n++;
}

static int NameSet_Has(const NameSet *s, const wchar_t *name)
{
    int i;
    for (i = 0; i < s->n; i++) {
        if (_wcsicmp(s->v[i], name) == 0) return 1;
    }
    return 0;
}

static void NameSet_Free(NameSet *s)
{
    int i;
    for (i = 0; i < s->n; i++) free(s->v[i]);
    free(s->v);
    s->v = NULL;
    s->n = s->cap = 0;
}

/*
 * Everything the shell lists in shell:AppsFolder, which is the list the Start menu shows: Store apps and
 * classic programs. Each accepted entry is added as an app (unless a Start menu shortcut of the same name
 * came first) and its name goes into `listed`. Entries that point at a document, a folder or an
 * uninstaller are skipped.
 */
static void scan_apps_folder(IndexData *d, NameSet *listed)
{
    IShellFolder *desk = NULL, *apps = NULL;
    LPITEMIDLIST pidl = NULL, child = NULL;
    IEnumIDList *en = NULL;
    ULONG got;

    if (FAILED(SHGetDesktopFolder(&desk))) return;
    if (SUCCEEDED(SHParseDisplayName(L"shell:AppsFolder", NULL, &pidl, 0, NULL))) {
        if (SUCCEEDED(desk->lpVtbl->BindToObject(desk, pidl, NULL, &IID_IShellFolder, (void **)&apps))) {
            if (SUCCEEDED(apps->lpVtbl->EnumObjects(apps, NULL, SHCONTF_NONFOLDERS, &en))) {
                while (en->lpVtbl->Next(en, 1, &child, &got) == S_OK && got == 1) {
                    STRRET sr;
                    wchar_t name[MAX_PATH], parse[MAX_PATH], full[MAX_PATH + 32];
                    if (SUCCEEDED(apps->lpVtbl->GetDisplayNameOf(apps, child, SHGDN_NORMAL, &sr)) &&
                        SUCCEEDED(StrRetToBufW(&sr, child, name, MAX_PATH)) &&
                        SUCCEEDED(apps->lpVtbl->GetDisplayNameOf(apps, child, SHGDN_FORPARSING, &sr)) &&
                        SUCCEEDED(StrRetToBufW(&sr, child, parse, MAX_PATH))) {
                        int ok = !is_junk(name) && !bad_app_name(name);
                        const wchar_t *file = PathFindFileNameW(parse);
                        /* "<known folder GUID>\dir\app.exe": it must be a program. Package and custom ids have no path. */
                        if (ok && wcschr(parse, L'\\')) {
                            ok = has_ext_in(parse, k_runExt, sizeof(k_runExt) / sizeof(k_runExt[0])) &&
                                 _wcsnicmp(file, L"unins", 5) != 0 && !StrStrIW(file, L"uninstall");
                        }
                        if (ok) {
                            swprintf(full, MAX_PATH + 32, L"shell:AppsFolder\\%ls", parse);
                            add_item(d, IDX_APP, name, full, 0);
                            NameSet_Add(listed, name);
                        }
                    }
                    CoTaskMemFree(child);
                }
                en->lpVtbl->Release(en);
            }
            apps->lpVtbl->Release(apps);
        }
        CoTaskMemFree(pidl);
    }
    desk->lpVtbl->Release(desk);
}

/*
 * A shortcut whose target is an existing program. Unlike
 * lnk_starts_program, a shortcut without a readable file target (folders, Control Panel, This PC) does not count.
 */
static int lnk_is_program(const wchar_t *lnk)
{
    wchar_t target[MAX_PATH];
    const wchar_t *file;
    DWORD attr;

    if (!Icons_ResolveShortcut(lnk, target, MAX_PATH)) return 0;
    PathUnquoteSpacesW(target);
    attr = GetFileAttributesW(target);
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) return 0;
    if (!has_ext_in(target, k_runExt, sizeof(k_runExt) / sizeof(k_runExt[0]))) return 0;
    file = PathFindFileNameW(target);
    return _wcsnicmp(file, L"unins", 5) != 0 && !StrStrIW(file, L"uninstall");
}

/*
 * Decides which items the Launchpad app list shows: everything Windows lists as an app, plus Start menu
 * shortcuts that start an existing program. Desktop shortcuts, system tools and settings pages, documents,
 * folders, links and leftovers are not in the list, but stay searchable.
 * When the shell listed nothing, every Start menu entry counts, so a failed enumeration cannot empty the list.
 */
static void mark_app_list(IndexData *d, const NameSet *listed)
{
    int i;
    for (i = 0; i < d->count; i++) {
        IndexItem *it = &d->items[i];
        BOOL lnk = Util_HasExt(it->path, L".lnk");

        it->appList = FALSE;
        if (it->kind == IDX_APP) {
            if (!lnk) it->appList = TRUE;                                   /* Store apps, ClickOnce, plain programs */
            else it->appList = listed->n == 0 || NameSet_Has(listed, it->name) || lnk_is_program(it->path);
        }
    }
}

static void find_console_targets(void)
{
    UINT n = GetSystemDirectoryW(g_cmdPath, MAX_PATH);
    if (!n || n >= MAX_PATH || !PathAppendW(g_cmdPath, L"cmd.exe") || !PathFileExistsW(g_cmdPath)) g_cmdPath[0] = 0;
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, g_terminalPath)) ||
        !PathAppendW(g_terminalPath, L"Microsoft\\WindowsApps\\wt.exe") || !PathFileExistsW(g_terminalPath)) {
        g_terminalPath[0] = 0;
    }
}

static void Data_Build(IndexData *d)
{
    static const int folders[] = { CSIDL_PROGRAMS, CSIDL_COMMON_PROGRAMS, CSIDL_DESKTOPDIRECTORY, CSIDL_COMMON_DESKTOPDIRECTORY };
    wchar_t dir[MAX_PATH];
    NameSet listed = {0};
    size_t i;

    add_system_items(d);   /* before the Start menu, so the real Windows Settings wins over same-named shortcuts */
    for (i = 0; i < 4; i++) {
        if (SUCCEEDED(SHGetFolderPathW(NULL, folders[i], NULL, 0, dir))) scan_dir(d, dir, 0, i < 2 ? IDX_APP : IDX_SHORTCUT);
    }
    scan_apps_folder(d, &listed);
    if (g_terminalPath[0]) {
        int found = 0, k;
        for (k = 0; k < d->count; k++) {
            if (!wcscmp(d->items[k].lname, L"终端") || !wcscmp(d->items[k].lname, L"windows terminal")) found = 1;
        }
        if (!found) add_item(d, IDX_APP, L"终端", g_terminalPath, 0);
    }
    for (i = 0; i < sizeof(g_builtin) / sizeof(g_builtin[0]); i++) {
        wchar_t full[MAX_PATH];
        if (SearchPathW(NULL, g_builtin[i].exe, NULL, MAX_PATH, full, NULL)) add_item(d, IDX_TOOL, g_builtin[i].name, full, 0);
    }
    mark_app_list(d, &listed);
    NameSet_Free(&listed);
}

/* ---------------------------------------------------------------- cache file: kind, name, path, args, iconPath, alias (tab separated) */

#define CACHE_APP_FLAG 0x100    /* added to the kind number when the item is in the app list */

static BOOL FilePath(const wchar_t *name, wchar_t *out)
{
    wchar_t dir[MAX_PATH];
    if (!Util_DataDir(dir, MAX_PATH)) return FALSE;
    _snwprintf(out, MAX_PATH, L"%ls\\%ls", dir, name);
    out[MAX_PATH - 1] = L'\0';
    return TRUE;
}

static void Cache_Save(const IndexData *d)
{
    wchar_t path[MAX_PATH], num[16];
    TextBuf b = {0};
    int i;

    if (!FilePath(L"index.cache", path)) return;
    for (i = 0; i < d->count; i++) {
        const IndexItem *it = &d->items[i];
        swprintf(num, 16, L"%d\t", (int)it->kind | (it->appList ? CACHE_APP_FLAG : 0));
        TextBuf_Append(&b, num);
        TextBuf_Append(&b, it->name);
        TextBuf_Append(&b, L"\t");
        TextBuf_Append(&b, it->path);
        TextBuf_Append(&b, L"\t");
        TextBuf_Append(&b, it->args ? it->args : L"");
        TextBuf_Append(&b, L"\t");
        TextBuf_Append(&b, it->iconPath ? it->iconPath : L"");
        TextBuf_Append(&b, L"\t");
        TextBuf_Append(&b, it->alias ? it->alias : L"");
        TextBuf_Append(&b, L"\n");
    }
    Util_WriteTextFile(path, b.data ? b.data : L"");
    TextBuf_Free(&b);
}

static void Cache_Load(IndexData *d)
{
    wchar_t path[MAX_PATH], *text, *line, *next;

    if (!FilePath(L"index.cache", path)) return;
    text = Util_ReadTextFile(path);
    if (!text) return;
    for (line = text; line && *line; line = next) {
        wchar_t *f[6], *p = line;
        int k, ok = 1, inList;

        next = wcschr(line, L'\n');
        if (next) *next++ = L'\0';
        for (k = 0; k < 6 && ok; k++) {
            wchar_t *tab;
            f[k] = p;
            if (k == 5) break;
            tab = wcschr(p, L'\t');
            if (!tab) {
                ok = 0;
                break;
            }
            *tab = L'\0';
            p = tab + 1;
        }
        if (!ok) continue;
        k = _wtoi(f[0]);
        inList = (k & CACHE_APP_FLAG) != 0;
        k &= ~CACHE_APP_FLAG;
        if (k < 0 || k > (int)IDX_OTHER || !f[1][0] || !f[2][0]) continue;
        if (k == (int)IDX_APP && bad_app_name(f[1])) continue;
        k = Data_Push(d, (IndexKind)k, f[1], f[2], f[5], f[4], f[3]);
        if (k >= 0) d->items[k].appList = inList;
    }
    free(text);
}

/* ---------------------------------------------------------------- usage learning */

static void Usage_Apply(const wchar_t *text)
{
    wchar_t *copy = _wcsdup(text), *line, *next;
    if (!copy) return;
    for (line = copy; line && *line; line = next) {
        wchar_t *tab, *e;
        int i;
        next = wcschr(line, L'\n');
        if (next) *next++ = L'\0';
        tab = wcschr(line, L'\t');
        if (!tab) continue;
        *tab++ = 0;
        if ((e = wcschr(tab, L'\r'))) *e = 0;
        for (i = 0; i < g_data.count; i++) {
            if (!_wcsicmp(g_data.items[i].name, tab)) {
                g_data.items[i].uses = _wtoi(line);
                break;
            }
        }
    }
    free(copy);
}

static void Usage_Load(void)
{
    wchar_t path[MAX_PATH], *text = NULL;

    if (FilePath(L"usage.txt", path)) text = Util_ReadTextFile(path);
    if (text) {
        Usage_Apply(text);
        free(text);
    }
}

static void Usage_Save(void)
{
    wchar_t path[MAX_PATH], num[16];
    TextBuf b = {0};
    int i;

    if (!FilePath(L"usage.txt", path)) return;
    for (i = 0; i < g_data.count; i++) {
        if (g_data.items[i].uses <= 0) continue;
        swprintf(num, 16, L"%d\t", g_data.items[i].uses);
        TextBuf_Append(&b, num);
        TextBuf_Append(&b, g_data.items[i].name);
        TextBuf_Append(&b, L"\n");
    }
    Util_WriteTextFile(path, b.data ? b.data : L"");
    TextBuf_Free(&b);
}

/* ---------------------------------------------------------------- watching for installs and uninstalls */

/*
 * A background thread waits for Start menu and desktop shortcut changes, and for changes to the
 * Uninstall and Store package registry keys, then tells the notify window. The window waits for a
 * quiet period before it calls Index_Rescan.
 */
static HANDLE g_watchStop;
static HANDLE g_watchThread;

static DWORD WINAPI watch_worker(LPVOID unused)
{
    static const int folders[] = { CSIDL_PROGRAMS, CSIDL_COMMON_PROGRAMS, CSIDL_DESKTOPDIRECTORY, CSIDL_COMMON_DESKTOPDIRECTORY };
    static const struct { HKEY root; const wchar_t *sub; } regs[] = {
        { HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall" },
        { HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall" },
        { HKEY_CURRENT_USER,  L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall" },
        { HKEY_CURRENT_USER,  L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Packages" },
    };
    enum { ND = 4, NR = 4 };
    HANDLE h[1 + ND + NR];
    HKEY keys[NR] = {0};
    int n = 0, regStart, i;
    wchar_t dir[MAX_PATH];
    (void)unused;

    h[n++] = g_watchStop;
    for (i = 0; i < ND; i++) {
        HANDLE c;
        if (FAILED(SHGetFolderPathW(NULL, folders[i], NULL, 0, dir))) continue;
        c = FindFirstChangeNotificationW(dir, TRUE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME);
        if (c != INVALID_HANDLE_VALUE) h[n++] = c;
    }
    regStart = n;
    for (i = 0; i < NR; i++) {
        HANDLE ev = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!ev) continue;
        if (RegOpenKeyExW(regs[i].root, regs[i].sub, 0, KEY_NOTIFY, &keys[n - regStart]) == ERROR_SUCCESS &&
            RegNotifyChangeKeyValue(keys[n - regStart], TRUE, REG_NOTIFY_CHANGE_NAME, ev, TRUE) == ERROR_SUCCESS) {
            h[n++] = ev;
        } else {
            if (keys[n - regStart]) {
                RegCloseKey(keys[n - regStart]);
                keys[n - regStart] = NULL;
            }
            CloseHandle(ev);
        }
    }

    for (;;) {
        DWORD r = WaitForMultipleObjects((DWORD)n, h, FALSE, INFINITE);
        int k = (int)(r - WAIT_OBJECT_0);
        if (r == WAIT_FAILED || k <= 0 || k >= n) break;        /* stop event or error */
        if (k < regStart) FindNextChangeNotification(h[k]);
        else RegNotifyChangeKeyValue(keys[k - regStart], TRUE, REG_NOTIFY_CHANGE_NAME, h[k], TRUE);
        if (g_notify) PostMessageW(g_notify, WM_INDEX_CHANGED, 0, 0);
    }

    for (i = 1; i < regStart; i++) FindCloseChangeNotification(h[i]);
    for (i = regStart; i < n; i++) {
        RegCloseKey(keys[i - regStart]);
        CloseHandle(h[i]);
    }
    return 0;
}

static void start_watch(void)
{
    g_watchStop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (g_watchStop) g_watchThread = CreateThread(NULL, 0, watch_worker, NULL, 0, NULL);
}

static void stop_watch(void)
{
    if (g_watchThread) {
        SetEvent(g_watchStop);
        WaitForSingleObject(g_watchThread, INFINITE);
        CloseHandle(g_watchThread);
        g_watchThread = NULL;
    }
    if (g_watchStop) {
        CloseHandle(g_watchStop);
        g_watchStop = NULL;
    }
}

/* ---------------------------------------------------------------- public interface */

static DWORD WINAPI BuildThread(LPVOID unused)
{
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    IndexData *d = (IndexData *)calloc(1, sizeof(IndexData));
    (void)unused;

    if (d) {
        Data_Build(d);
        Cache_Save(d);
        if (!g_notify || !PostMessageW(g_notify, WM_INDEX_DONE, 0, (LPARAM)d)) {
            Data_Free(d);
            free(d);
        }
    }
    if (SUCCEEDED(hr)) CoUninitialize();
    InterlockedExchange(&g_building, 0);
    return 0;
}

void Index_Rescan(void)
{
    HANDLE t;
    if (InterlockedCompareExchange(&g_building, 1, 0) != 0) return;
    t = CreateThread(NULL, 0, BuildThread, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else InterlockedExchange(&g_building, 0);
}

BOOL Index_Init(HWND notify)
{
    g_notify = notify;
    find_console_targets();
    Cache_Load(&g_data);
    Usage_Load();
    start_watch();
    Index_Rescan();
    return TRUE;
}

void Index_Shutdown(void)
{
    g_notify = NULL;
    stop_watch();
    Data_Free(&g_data);
}

static BOOL Data_Same(const IndexData *a, const IndexData *b)
{
    int i;
    if (a->count != b->count) return FALSE;
    for (i = 0; i < a->count; i++) {
        const IndexItem *x = &a->items[i], *y = &b->items[i];
        if (x->kind != y->kind || x->appList != y->appList || wcscmp(x->name, y->name) != 0 || wcscmp(x->path, y->path) != 0) return FALSE;
    }
    return TRUE;
}

BOOL Index_OnDone(LPARAM result)
{
    IndexData *nd = (IndexData *)result;
    BOOL changed;

    if (!nd) return FALSE;
    changed = !Data_Same(&g_data, nd);
    if (changed) {
        int i, j;
        for (i = 0; i < nd->count; i++) {      /* keep what was learned */
            for (j = 0; j < g_data.count; j++) {
                if (g_data.items[j].uses > 0 && _wcsicmp(g_data.items[j].name, nd->items[i].name) == 0) {
                    nd->items[i].uses = g_data.items[j].uses;
                    break;
                }
            }
        }
        Data_Free(&g_data);
        g_data = *nd;
    } else {
        Data_Free(nd);
    }
    free(nd);
    return changed;
}

int Index_Count(void)
{
    return g_data.count;
}

const IndexItem *Index_At(int i)
{
    return (i >= 0 && i < g_data.count) ? &g_data.items[i] : NULL;
}

/* ---------------------------------------------------------------- search */

static int score(const IndexItem *it, const wchar_t *q)
{
    const wchar_t *p;
    size_t ql = wcslen(q);

    if (!wcscmp(it->initials, q)) return 100;
    if (!wcsncmp(it->lname, q, ql)) return 95;
    if (!wcsncmp(it->initials, q, ql)) return 90;
    p = wcsstr(it->lname, q);
    if (p) return 70;
    if (!wcsncmp(it->full, q, ql)) return 85;
    if (wcsstr(it->initials, q)) return 60;
    if (wcsstr(it->full, q)) return 50;
    if (it->alias) {
        if (wcsstr(it->alias, q)) {
            /* prefer a match at the start of an alias word */
            const wchar_t *a = it->alias;
            for (; (a = wcsstr(a, q)); a++) {
                if (a == it->alias || a[-1] == L' ') return 88;
            }
            return 65;
        }
        if (!wcsncmp(it->aliasIni, q, ql) || !wcsncmp(it->aliasFull, q, ql)) return 55;
    }
    return 0;
}

int Index_Search(const wchar_t *query, int *hits, int maxHits)
{
    wchar_t q[128], *s, *e;
    int sc[MAX_HITS], count = 0, i;

    if (maxHits > MAX_HITS) maxHits = MAX_HITS;
    wcsncpy(q, query, 127);
    q[127] = 0;
    s = q;
    while (*s == L' ') s++;
    memmove(q, s, (wcslen(s) + 1) * sizeof(wchar_t));
    e = q + wcslen(q);
    while (e > q && e[-1] == L' ') *--e = 0;
    _wcslwr(q);

    for (i = 0; i < g_data.count; i++) {
        const IndexItem *it = &g_data.items[i];
        int v = q[0] ? score(it, q) : (it->uses ? 100 : 0);
        int pos;
        if (!v) continue;
        v = v * 100 + (it->uses > 60 ? 60 : it->uses) * 10 - (int)wcslen(it->name);   /* frequency boost; shorter names first on a tie */
        pos = count;
        if (pos == maxHits) {
            if (v <= sc[maxHits - 1]) continue;
            pos = maxHits - 1;
        } else {
            count++;
        }
        while (pos > 0 && sc[pos - 1] < v) {
            sc[pos] = sc[pos - 1];
            hits[pos] = hits[pos - 1];
            pos--;
        }
        sc[pos] = v;
        hits[pos] = i;
    }
    return count;
}

BOOL Index_NameMatches(const wchar_t *name, const wchar_t *query)
{
    wchar_t q[128], *s, *e;
    IndexItem tmp;
    BOOL hit;
    size_t i;

    wcsncpy(q, query, 127);
    q[127] = 0;
    s = q;
    while (*s == L' ') s++;
    memmove(q, s, (wcslen(s) + 1) * sizeof(wchar_t));
    e = q + wcslen(q);
    while (e > q && e[-1] == L' ') *--e = 0;
    if (!q[0]) return TRUE;
    _wcslwr(q);

    memset(&tmp, 0, sizeof(tmp));
    tmp.lname = _wcsdup(name);
    if (!tmp.lname) return FALSE;
    _wcslwr(tmp.lname);
    make_keys(name, &tmp.initials, &tmp.full);
    for (i = 0; i < sizeof(g_alias) / sizeof(g_alias[0]); i++) {
        if (wcsstr(tmp.lname, g_alias[i].match)) {
            tmp.alias = _wcsdup(g_alias[i].aliases);
            break;
        }
    }
    if (tmp.alias) {
        _wcslwr(tmp.alias);
        make_keys(tmp.alias, &tmp.aliasIni, &tmp.aliasFull);
    }
    hit = score(&tmp, q) > 0;
    free(tmp.lname);
    free(tmp.initials);
    free(tmp.full);
    free(tmp.alias);
    free(tmp.aliasIni);
    free(tmp.aliasFull);
    return hit;
}

/* ---------------------------------------------------------------- launching */

const wchar_t *Index_AdminTarget(const IndexItem *it)
{
    if (g_cmdPath[0] && (!wcscmp(it->lname, L"命令提示符") || !wcscmp(it->lname, L"command prompt") || !wcscmp(it->lname, L"cmd"))) {
        return g_cmdPath;
    }
    if (g_terminalPath[0] && (!wcscmp(it->lname, L"终端") || !wcscmp(it->lname, L"windows terminal") ||
                              !_wcsicmp(it->path, L"shell:AppsFolder\\Microsoft.WindowsTerminal_8wekyb3d8bbwe!App"))) {
        return g_terminalPath;
    }
    if (!_wcsnicmp(it->path, L"shell:", 6) || !_wcsnicmp(it->path, L"ms-settings:", 12)) return NULL;
    return it->path;
}

BOOL Index_Launch(int i, BOOL admin)
{
    const IndexItem *it = Index_At(i);
    const wchar_t *target;

    if (!it) return FALSE;
    target = admin ? Index_AdminTarget(it) : it->path;
    if (!target) return FALSE;
    /* Opening the WindowsApps wt.exe alias directly fails with 0xc0000142. Activate the package
       ID instead, as the dock's pinned Terminal item does. Elevated launches keep the alias. */
    if (!admin && g_terminalPath[0] && !_wcsicmp(target, g_terminalPath))
        target = L"shell:AppsFolder\\Microsoft.WindowsTerminal_8wekyb3d8bbwe!App";
    if (!Util_Launch(target, it->args, admin)) return FALSE;
    g_data.items[i].uses++;
    Usage_Save();
    return TRUE;
}
