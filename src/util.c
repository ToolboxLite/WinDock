#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <appmodel.h>
#include <shobjidl.h>
#include <knownfolders.h>
#include "util.h"
/* MinGW's libuuid does not supply IID_IXmlReader. */
#include <initguid.h>
#include <xmllite.h>

static const wchar_t *AppsFolderId(const wchar_t *path)
{
    static const wchar_t prefix[] = L"shell:AppsFolder\\";
    size_t n = ARRAYSIZE(prefix) - 1;
    return path && !_wcsnicmp(path, prefix, n) && path[n] ? path + n : NULL;
}

/* AppsFolder also contains desktop IDs and known-folder paths. Only package IDs
   have the form PackageFamilyName!ApplicationId. */
static const wchar_t *PackageSeparator(const wchar_t *id)
{
    if (!id || wcspbrk(id, L"\\/:")) return NULL;
    const wchar_t *sep = wcschr(id, L'!');
    const wchar_t *publisher = wcschr(id, L'_');
    return sep && sep[1] && publisher && publisher > id && publisher + 1 < sep ? sep : NULL;
}

const wchar_t *Util_PackageId(const wchar_t *path)
{
    const wchar_t *id = AppsFolderId(path);
    return PackageSeparator(id) ? id : NULL;
}

HRESULT Util_ShellId(const wchar_t *path, PIDLIST_ABSOLUTE *pidl)
{
    const wchar_t *id = AppsFolderId(path);
    *pidl = NULL;
    if (id) {
        IShellItem *item = NULL;
        if (SUCCEEDED(SHCreateItemInKnownFolder(&FOLDERID_AppsFolder, 0, id, &IID_IShellItem, (void **)&item))) {
            HRESULT hr = SHGetIDListFromObject((IUnknown *)item, pidl);
            item->lpVtbl->Release(item);
            if (SUCCEEDED(hr) && *pidl) return hr;
        }
    }
    return SHParseDisplayName(path, NULL, pidl, 0, NULL);
}

static HRESULT ActivatePackage(const wchar_t *id, const wchar_t *args)
{
    IApplicationActivationManager *manager = NULL;
    DWORD pid = 0;
    HRESULT hr = CoCreateInstance(&CLSID_ApplicationActivationManager, NULL, CLSCTX_LOCAL_SERVER,
                                  &IID_IApplicationActivationManager, (void **)&manager);
    if (FAILED(hr)) return hr;
    CoAllowSetForegroundWindow((IUnknown *)manager, NULL);
    hr = manager->lpVtbl->ActivateApplication(manager, id, args, AO_NONE, &pid);
    manager->lpVtbl->Release(manager);
    return hr;
}

/* Ask the user's normal Windows Explorer to open a single AppsFolder item.
   Only a valid AUMID may be passed as an Explorer argument. */
static BOOL OpenPackageInExplorer(const wchar_t *id)
{
    wchar_t item[MAX_PATH], family[MAX_PATH], app[MAX_PATH];
    UINT32 familyLen = ARRAYSIZE(family), appLen = ARRAYSIZE(app);
    if (ParseApplicationUserModelId(id, &familyLen, family, &appLen, app) != ERROR_SUCCESS ||
        wcspbrk(id, L"\" ,\t\r\n\\/")) return FALSE;
    /* Explorer treats the shell namespace as a command-line path. Quoting it
       is required for application IDs containing punctuation. */
    int n = swprintf(item, ARRAYSIZE(item), L"\"shell:AppsFolder\\%ls\"", id);
    if (n <= 0 || n >= MAX_PATH) return FALSE;
    /* Let ShellExecute route this through the existing interactive Explorer
       instance. Starting the explorer executable by absolute path can create
       a second process without the shell activation context. */
    return (INT_PTR)ShellExecuteW(NULL, L"open", L"explorer.exe", item, NULL, SW_SHOWNORMAL) > 32;
}

BOOL Util_Launch(const wchar_t *path, const wchar_t *args, BOOL admin)
{
    const wchar_t *id = AppsFolderId(path);
    if (!id || admin)
        return (INT_PTR)ShellExecuteW(NULL, admin ? L"runas" : L"open", path, args, NULL, SW_SHOWNORMAL) > 32;

    /* Pass the AUMID itself to Windows, never an execution alias or package exe. */
    BOOL packaged = PackageSeparator(id) != NULL;
    HRESULT activation = packaged ? ActivatePackage(id, args) : S_FALSE;
    if (packaged && SUCCEEDED(activation)) return TRUE;
    BOOL canUseExplorer = packaged && (!args || !*args);

    PIDLIST_ABSOLUTE pidl = NULL;
    HRESULT hr = Util_ShellId(path, &pidl);
    if (SUCCEEDED(hr) && pidl) {
        SHELLEXECUTEINFOW info = { .cbSize = sizeof(info),
            .fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC,
            .lpIDList = pidl, .lpParameters = args, .nShow = SW_SHOWNORMAL };
        BOOL ok = ShellExecuteExW(&info);
        DWORD error = GetLastError();
        CoTaskMemFree(pidl);
        if (ok) return TRUE;
        hr = error ? HRESULT_FROM_WIN32(error) : E_FAIL;
    }
    /* Explorer is the last resort. When activation was denied, its process can fail to start (0xc0000142). */
    if (canUseExplorer && (activation == E_ACCESSDENIED || hr == E_ACCESSDENIED) &&
        OpenPackageInExplorer(id)) return TRUE;
    /* Some classic Shell registrations support the parsing name only. */
    if (!packaged) {
        SHELLEXECUTEINFOW info = { .cbSize = sizeof(info), .fMask = SEE_MASK_FLAG_NO_UI,
            .lpFile = path, .lpParameters = args, .nShow = SW_SHOWNORMAL };
        if (ShellExecuteExW(&info)) return TRUE;
    }
    wchar_t msg[768], reason[256] = {0};
    HRESULT failure = packaged ? activation : hr;
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, failure,
                   0, reason, ARRAYSIZE(reason), NULL);
    if (packaged)
        swprintf(msg, ARRAYSIZE(msg), L"无法启动 %ls\n\n应用激活 0x%08lX\n系统菜单 0x%08lX\n%ls",
                 id, (unsigned long)activation, (unsigned long)hr, reason);
    else
        swprintf(msg, ARRAYSIZE(msg), L"无法启动 %ls\n\n系统菜单 0x%08lX\n%ls", id, (unsigned long)hr, reason);
    msg[ARRAYSIZE(msg)-1] = 0;
    MessageBoxW(NULL, msg, L"WinDock", MB_OK | MB_ICONWARNING | MB_TOPMOST);
    return FALSE;
}
static BOOL LogoVariant(const wchar_t *root, const wchar_t *relative, wchar_t out[MAX_PATH])
{
    static const wchar_t *variants[] = {
        L".targetsize-256_altform-unplated", L".targetsize-256", L".scale-400",
        L".scale-200", L".targetsize-64", L".scale-100", L""
    };
    wchar_t base[MAX_PATH];
    if (!PathIsRelativeW(relative) || wcsstr(relative, L"..") ||
        !PathCombineW(base, root, relative)) return FALSE;
    wchar_t *ext = PathFindExtensionW(base);
    if (_wcsicmp(ext, L".png")) return FALSE;
    *ext = 0;
    for (size_t i = 0; i < ARRAYSIZE(variants); ++i) {
        int n = swprintf(out, MAX_PATH, L"%ls%ls.png", base, variants[i]);
        if (n > 0 && n < MAX_PATH && PathFileExistsW(out)) return TRUE;
    }
    return FALSE;
}

/* One package can expose several apps with different artwork. Match the manifest
   Application Id before reading VisualElements, independent of namespace prefix. */
static BOOL PackageLogoAt(const wchar_t *appId, const wchar_t *root, wchar_t out[MAX_PATH])
{
    wchar_t manifest[MAX_PATH];
    IStream *stream = NULL;
    IXmlReader *reader = NULL;
    BOOL match = FALSE, found = FALSE;
    if (!PathCombineW(manifest, root, L"AppxManifest.xml") ||
        FAILED(SHCreateStreamOnFileEx(manifest, STGM_READ | STGM_SHARE_DENY_NONE,
                                      0, FALSE, NULL, &stream))) return FALSE;
    if (SUCCEEDED(CreateXmlReader(&IID_IXmlReader, (void **)&reader, NULL))) {
        XmlNodeType type;
        HRESULT hr = reader->lpVtbl->SetInput(reader, (IUnknown *)stream);
        while (SUCCEEDED(hr) && reader->lpVtbl->Read(reader, &type) == S_OK) {
            const wchar_t *name, *value;
            if (type != XmlNodeType_Element || reader->lpVtbl->GetLocalName(reader, &name, NULL) != S_OK) continue;
            if (!wcscmp(name, L"Application")) {
                match = reader->lpVtbl->MoveToAttributeByName(reader, L"Id", NULL) == S_OK &&
                        reader->lpVtbl->GetValue(reader, &value, NULL) == S_OK && !_wcsicmp(value, appId);
                reader->lpVtbl->MoveToElement(reader);
            } else if (match && !wcscmp(name, L"VisualElements")) {
                if ((reader->lpVtbl->MoveToAttributeByName(reader, L"Square44x44Logo", NULL) == S_OK ||
                     reader->lpVtbl->MoveToAttributeByName(reader, L"SmallLogo", NULL) == S_OK) &&
                    reader->lpVtbl->GetValue(reader, &value, NULL) == S_OK)
                    found = LogoVariant(root, value, out);
                break;
            }
        }
        reader->lpVtbl->Release(reader);
    }
    stream->lpVtbl->Release(stream);
    return found;
}

BOOL Util_PackageLogo(const wchar_t *path, wchar_t out[MAX_PATH])
{
    const wchar_t *id = AppsFolderId(path), *sep = PackageSeparator(id);
    if (!sep || sep - id >= MAX_PATH) return FALSE;
    wchar_t family[MAX_PATH];
    wmemcpy(family, id, sep - id);
    family[sep - id] = 0;
    wchar_t names[4096], *packages[32];
    UINT32 count = ARRAYSIZE(packages), len = ARRAYSIZE(names);
    wchar_t root[MAX_PATH];
    if (GetPackagesByPackageFamily(family, &count, packages, &len, names) == ERROR_SUCCESS) {
        for (UINT32 i = 0; i < count; ++i) {
            len = ARRAYSIZE(root);
            if (GetPackagePathByFullName(packages[i], &len, root) == ERROR_SUCCESS &&
                PackageLogoAt(sep + 1, root, out)) return TRUE;
        }
        if (count) return FALSE;
    }
    /* If the user catalog is unavailable, use machine metadata for artwork only. */
    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\PackageRepository\\Packages",
        0, KEY_READ, &key) != ERROR_SUCCESS) return FALSE;
    BOOL found = FALSE;
    const wchar_t *publisher = wcsrchr(family, L'_');
    size_t prefix = publisher - family + 1;
    for (DWORD i = 0; !found; ++i) {
        wchar_t name[256];
        DWORD size = sizeof(root);
        if (RegEnumKeyW(key, i, name, ARRAYSIZE(name)) != ERROR_SUCCESS) break;
        if (_wcsnicmp(name, family, prefix) || _wcsicmp(wcsrchr(name, L'_'), publisher)) continue;
        if (RegGetValueW(key, name, L"Path", RRF_RT_REG_SZ, NULL, root, &size) == ERROR_SUCCESS)
            found = PackageLogoAt(sep + 1, root, out);
    }
    RegCloseKey(key);
    return found;
}

BOOL Util_DataDir(wchar_t *out, size_t cap)
{
    wchar_t appdata[MAX_PATH], root[MAX_PATH], old[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA | CSIDL_FLAG_CREATE, NULL, SHGFP_TYPE_CURRENT, appdata))) return FALSE;

    /* Plugin data lives under %APPDATA%\WinToolboxLite\<tool id>\ (see AGENTS.md). */
    _snwprintf(root, MAX_PATH - 1, L"%ls\\WinToolboxLite", appdata);
    root[MAX_PATH - 1] = L'\0';
    _snwprintf(out, cap - 1, L"%ls\\windock", root);
    out[cap - 1] = L'\0';
    CreateDirectoryW(root, NULL);

    /* Earlier versions used %APPDATA%\WinDock. Move that folder once so settings and usage survive. */
    _snwprintf(old, MAX_PATH - 1, L"%ls\\WinDock", appdata);
    old[MAX_PATH - 1] = L'\0';
    if (!PathIsDirectoryW(out) && PathIsDirectoryW(old)) MoveFileW(old, out);

    CreateDirectoryW(out, NULL);
    return PathIsDirectoryW(out);
}

wchar_t *Util_ReadTextFile(const wchar_t *path)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    DWORD size, got = 0;
    char *raw;
    wchar_t *text;
    int n;
    const char *p;

    if (f == INVALID_HANDLE_VALUE) return NULL;
    size = GetFileSize(f, NULL);
    if (size == INVALID_FILE_SIZE || size > 4u * 1024 * 1024) {
        CloseHandle(f);
        return NULL;
    }
    raw = (char *)malloc((size_t)size + 1);
    if (!raw) {
        CloseHandle(f);
        return NULL;
    }
    if (!ReadFile(f, raw, size, &got, NULL)) got = 0;
    CloseHandle(f);
    raw[got] = '\0';

    p = raw;
    if (got >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) {
        p += 3;
        got -= 3;
    }
    n = MultiByteToWideChar(CP_UTF8, 0, p, (int)got, NULL, 0);
    text = (wchar_t *)malloc(((size_t)n + 1) * sizeof(wchar_t));
    if (text) {
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, p, (int)got, text, n);
        text[n] = L'\0';
    }
    free(raw);
    return text;
}

BOOL Util_WriteTextFile(const wchar_t *path, const wchar_t *text)
{
    int len = (int)wcslen(text);
    int n = WideCharToMultiByte(CP_UTF8, 0, text, len, NULL, 0, NULL, NULL);
    char *raw;
    HANDLE f;
    DWORD put = 0;
    BOOL ok;

    raw = (char *)malloc((size_t)n + 1);
    if (!raw) return FALSE;
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, text, len, raw, n, NULL, NULL);

    f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        free(raw);
        return FALSE;
    }
    ok = WriteFile(f, raw, (DWORD)n, &put, NULL) && put == (DWORD)n;
    CloseHandle(f);
    free(raw);
    return ok;
}

float Util_DpiScale(void)
{
    HDC dc = GetDC(NULL);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(NULL, dc);
    if (dpi < 96) dpi = 96;
    return (float)dpi / 96.0f;
}

BOOL Util_HasExt(const wchar_t *path, const wchar_t *ext)
{
    const wchar_t *e = PathFindExtensionW(path);
    return e && _wcsicmp(e, ext) == 0;
}

void TextBuf_Append(TextBuf *b, const wchar_t *s)
{
    size_t add = wcslen(s);
    if (b->len + add + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 1024;
        wchar_t *d;
        while (cap < b->len + add + 1) cap *= 2;
        d = (wchar_t *)realloc(b->data, cap * sizeof(wchar_t));
        if (!d) return;
        b->data = d;
        b->cap = cap;
    }
    memcpy(b->data + b->len, s, add * sizeof(wchar_t));
    b->len += add;
    b->data[b->len] = L'\0';
}

void TextBuf_Free(TextBuf *b)
{
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}
