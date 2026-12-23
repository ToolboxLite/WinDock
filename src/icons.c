#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <wchar.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <objbase.h>
#include <shobjidl.h>
#include <commoncontrols.h>
#include "icons.h"
#include "util.h"

#define SHIL_JUMBO_SIZE 4

static ULONG_PTR g_gdipToken;
static GpImageAttributes *g_edgeAttrs;   /* mirrors edge pixels while scaling, so icon borders stay crisp */
static const GUID kIidImageFactory = { 0xbcc18b79, 0xba16, 0x442f, { 0x80, 0xc4, 0x8a, 0x59, 0xc3, 0x0c, 0x46, 0x3b } };

/* IID_IImageList is not exported by MinGW's libuuid. */
static const GUID kIidImageList = { 0x46EB5926, 0x582E, 0x4017, { 0x9F, 0xDF, 0xE8, 0x99, 0x8D, 0xAA, 0x09, 0x50 } };

BOOL Icons_Init(void)
{
    GdipStartupInput in;
    ZeroMemory(&in, sizeof(in));
    in.GdiplusVersion = 1;
    if (GdiplusStartup(&g_gdipToken, &in, NULL) != 0) return FALSE;
    if (GdipCreateImageAttributes(&g_edgeAttrs) == 0 && g_edgeAttrs) {
        GdipSetImageAttributesWrapMode(g_edgeAttrs, GDIP_WRAP_TILE_FLIP_XY, 0, FALSE);
    }
    return TRUE;
}

void Icons_Shutdown(void)
{
    if (g_edgeAttrs) GdipDisposeImageAttributes(g_edgeAttrs);
    g_edgeAttrs = NULL;
    if (g_gdipToken) GdiplusShutdown(g_gdipToken);
    g_gdipToken = 0;
}

void Icons_Draw(GpGraphics *g, GpImage *img, float x, float y, float w, float h)
{
    UINT iw = 0, ih = 0;

    if (!g || !img) return;
    GdipGetImageWidth(img, &iw);
    GdipGetImageHeight(img, &ih);
    if ((int)iw == (int)(w + 0.5f) && (int)ih == (int)(h + 0.5f)) {
        /* Same size as the bitmap: a straight copy on whole pixels, no filtering. */
        x = floorf(x + 0.5f);
        y = floorf(y + 0.5f);
        GdipSetInterpolationMode(g, GDIP_INTERP_NEAREST);
        GdipDrawImageRect(g, img, x, y, w, h);
        GdipSetInterpolationMode(g, GDIP_INTERP_BICUBIC_HQ);
    } else if (g_edgeAttrs && iw && ih) {
        /* Plain DrawImage blends the outermost pixels with transparent black, which softens the icon edge. */
        GdipDrawImageRectRect(g, img, x, y, w, h, 0.0f, 0.0f, (float)iw, (float)ih, GDIP_UNIT_PIXEL, g_edgeAttrs, NULL, NULL);
    } else {
        GdipDrawImageRect(g, img, x, y, w, h);
    }
}

void Icons_Free(GpImage *icon)
{
    if (icon) GdipDisposeImage(icon);
}

/* Copies src into a new px by px bitmap with smooth scaling. */
static GpImage *Scaled(GpImage *src, int px)
{
    GpImage *dst = NULL;
    GpGraphics *g = NULL;

    if (GdipCreateBitmapFromScan0(px, px, 0, GDIP_PIXELFORMAT_32PARGB, NULL, &dst) != 0 || !dst) return NULL;
    if (GdipGetImageGraphicsContext(dst, &g) != 0 || !g) {
        GdipDisposeImage(dst);
        return NULL;
    }
    GdipSetInterpolationMode(g, GDIP_INTERP_BICUBIC_HQ);
    GdipSetPixelOffsetMode(g, GDIP_PIXELOFFSET_HQ);
    GdipGraphicsClear(g, 0);
    Icons_Draw(g, src, 0.0f, 0.0f, (float)px, (float)px);
    GdipDeleteGraphics(g);
    return dst;
}

/*
 * Converts an icon to a bitmap with correct alpha. GdipCreateBitmapFromHICON gives black
 * backgrounds for icons without a real alpha channel, so the icon is drawn twice, on black and on
 * white, and the alpha is recovered from the difference. The black rendering is the premultiplied color.
 */
static GpImage *FromHicon(HICON hi, int px)
{
    ICONINFO ii;
    BITMAP bm;
    BITMAPINFO bi;
    HDC dc;
    HBITMAP dib, oldBmp;
    void *bits = NULL;
    DWORD *onBlack, *out;
    int s, n, i;
    GpImage *src = NULL, *result = NULL;

    if (!GetIconInfo(hi, &ii)) return NULL;
    ZeroMemory(&bm, sizeof(bm));
    GetObjectW(ii.hbmColor ? ii.hbmColor : ii.hbmMask, sizeof(bm), &bm);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    s = bm.bmWidth;
    if (s <= 0 || s > 512) s = 256;
    n = s * s;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = s;
    bi.bmiHeader.biHeight = -s;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    dc = CreateCompatibleDC(NULL);
    dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!dc || !dib || !bits) {
        if (dib) DeleteObject(dib);
        if (dc) DeleteDC(dc);
        return NULL;
    }
    oldBmp = (HBITMAP)SelectObject(dc, dib);
    onBlack = (DWORD *)malloc((size_t)n * 4);
    out = (DWORD *)malloc((size_t)n * 4);
    if (!onBlack || !out) goto done;

    ZeroMemory(bits, (size_t)n * 4);
    DrawIconEx(dc, 0, 0, hi, s, s, 0, NULL, DI_NORMAL);
    GdiFlush();
    memcpy(onBlack, bits, (size_t)n * 4);

    memset(bits, 0xFF, (size_t)n * 4);
    DrawIconEx(dc, 0, 0, hi, s, s, 0, NULL, DI_NORMAL);
    GdiFlush();

    for (i = 0; i < n; i++) {
        DWORD b = onBlack[i], w = ((DWORD *)bits)[i];
        int ab = 255 - (int)(((w >> 0) & 0xFF) - ((b >> 0) & 0xFF));
        int ag = 255 - (int)(((w >> 8) & 0xFF) - ((b >> 8) & 0xFF));
        int ar = 255 - (int)(((w >> 16) & 0xFF) - ((b >> 16) & 0xFF));
        int a = ab > ag ? ab : ag;
        int r = (int)((b >> 16) & 0xFF), g = (int)((b >> 8) & 0xFF), bl = (int)(b & 0xFF);
        if (ar > a) a = ar;
        if (a < 0) a = 0;
        if (a > 255) a = 255;
        if (r > a) r = a;
        if (g > a) g = a;
        if (bl > a) bl = a;
        out[i] = ((DWORD)a << 24) | ((DWORD)r << 16) | ((DWORD)g << 8) | (DWORD)bl;
    }
    if (GdipCreateBitmapFromScan0(s, s, s * 4, GDIP_PIXELFORMAT_32PARGB, (BYTE *)out, &src) == 0 && src) {
        result = Scaled(src, px);   /* copies the pixels, so out can be freed */
        GdipDisposeImage(src);
    }

done:
    free(onBlack);
    free(out);
    SelectObject(dc, oldBmp);
    DeleteObject(dib);
    DeleteDC(dc);
    return result;
}
/* Icon from the shell's system image list, using the 256 px jumbo size when available. */
static GpImage *FromSysIndex(int index, int px)
{
    IImageList *il = NULL;
    HICON hi = NULL;
    GpImage *out = NULL;

    if (SUCCEEDED(SHGetImageList(SHIL_JUMBO_SIZE, &kIidImageList, (void **)&il)) && il) {
        il->lpVtbl->GetIcon(il, index, ILD_TRANSPARENT, &hi);
        il->lpVtbl->Release(il);
    }
    if (hi) {
        out = FromHicon(hi, px);
        DestroyIcon(hi);
    }
    return out;
}

/* shell:MyComputerFolder and shell:AppsFolder\... are parsed to an item ID list first. */
static BOOL IsShellPath(const wchar_t *path)
{
    return _wcsnicmp(path, L"shell:", 6) == 0;
}

static BOOL ShellInfo(const wchar_t *path, UINT flags, SHFILEINFOW *sfi)
{
    ZeroMemory(sfi, sizeof(*sfi));
    if (IsShellPath(path)) {
        PIDLIST_ABSOLUTE pidl = NULL;
        BOOL ok;
        if (FAILED(Util_ShellId(path, &pidl)) || !pidl) return FALSE;
        ok = SHGetFileInfoW((LPCWSTR)pidl, 0, sfi, sizeof(*sfi), flags | SHGFI_PIDL) != 0;
        CoTaskMemFree(pidl);
        return ok;
    }
    if (SHGetFileInfoW(path, 0, sfi, sizeof(*sfi), flags)) return TRUE;
    /* Missing files still get the generic icon for their extension. */
    return SHGetFileInfoW(path, FILE_ATTRIBUTE_NORMAL, sfi, sizeof(*sfi), flags | SHGFI_USEFILEATTRIBUTES) != 0;
}

int Icons_SysIndex(const wchar_t *path)
{
    SHFILEINFOW sfi;
    if (!ShellInfo(path, SHGFI_SYSICONINDEX | SHGFI_SMALLICON, &sfi)) return -1;
    return sfi.iIcon;
}

void *Icons_SmallImageList(void)
{
    SHFILEINFOW sfi;
    ZeroMemory(&sfi, sizeof(sfi));
    return (void *)SHGetFileInfoW(L"C:\\", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi),
                                  SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
}

/* Copies a 32-bit shell bitmap into a premultiplied GDI+ bitmap, fixing up alpha when the shell did not provide it. */
static GpImage *FromHbitmap(HBITMAP hbm)
{
    BITMAP bm;
    BITMAPINFO bi;
    HDC dc;
    BYTE *buf;
    int w, h, i, y;
    BOOL anyAlpha = FALSE, needPremul = FALSE, ok;
    GpImage *img = NULL;
    GdipBitmapData data;
    GdipRect rc;

    ZeroMemory(&bm, sizeof(bm));
    GetObjectW(hbm, sizeof(bm), &bm);
    w = bm.bmWidth;
    h = bm.bmHeight < 0 ? -bm.bmHeight : bm.bmHeight;
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024) return NULL;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;     /* top-down */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    buf = (BYTE *)malloc((size_t)w * (size_t)h * 4);
    if (!buf) return NULL;
    dc = GetDC(NULL);
    ok = GetDIBits(dc, hbm, 0, (UINT)h, buf, &bi, DIB_RGB_COLORS) == h;
    ReleaseDC(NULL, dc);
    if (!ok) {
        free(buf);
        return NULL;
    }

    for (i = 0; i < w * h; i++) {
        const BYTE *p = buf + (size_t)i * 4;
        if (p[3]) anyAlpha = TRUE;
        if (p[0] > p[3] + 2 || p[1] > p[3] + 2 || p[2] > p[3] + 2) needPremul = TRUE;
    }
    for (i = 0; i < w * h; i++) {
        BYTE *p = buf + (size_t)i * 4;
        if (!anyAlpha) {
            p[3] = 255;
        } else if (needPremul) {
            p[0] = (BYTE)(p[0] * p[3] / 255);
            p[1] = (BYTE)(p[1] * p[3] / 255);
            p[2] = (BYTE)(p[2] * p[3] / 255);
        }
    }

    if (GdipCreateBitmapFromScan0(w, h, 0, GDIP_PIXELFORMAT_32PARGB, NULL, &img) == 0 && img) {
        rc.X = 0;
        rc.Y = 0;
        rc.Width = w;
        rc.Height = h;
        if (GdipBitmapLockBits(img, &rc, GDIP_LOCK_WRITE, GDIP_PIXELFORMAT_32PARGB, &data) == 0) {
            for (y = 0; y < h; y++) memcpy((BYTE *)data.Scan0 + (size_t)y * (size_t)data.Stride, buf + (size_t)y * (size_t)w * 4, (size_t)w * 4);
            GdipBitmapUnlockBits(img, &data);
        } else {
            GdipDisposeImage(img);
            img = NULL;
        }
    }
    free(buf);
    return img;
}

/*
 * Asks the shell for the icon at exactly px by px, the way Explorer does for the desktop: it takes the
 * best size from the icon file and scales only when it has to. The system image list only has fixed
 * sizes, and scaling its 256 px icons down again makes them soft.
 */
static GpImage *FromFactory(const wchar_t *path, int px)
{
    IShellItemImageFactory *f = NULL;
    HBITMAP hbm = NULL;
    SIZE sz;
    HRESULT hr;
    GpImage *out;

    sz.cx = px;
    sz.cy = px;
    if (IsShellPath(path)) {
        PIDLIST_ABSOLUTE pidl = NULL;
        if (FAILED(Util_ShellId(path, &pidl)) || !pidl) return NULL;
        hr = SHCreateItemFromIDList(pidl, &kIidImageFactory, (void **)&f);
        CoTaskMemFree(pidl);
    } else {
        hr = SHCreateItemFromParsingName(path, NULL, &kIidImageFactory, (void **)&f);
    }
    if (FAILED(hr) || !f) return NULL;
    hr = f->lpVtbl->GetImage(f, sz, SIIGBF_ICONONLY, &hbm);
    f->lpVtbl->Release(f);
    if (FAILED(hr) || !hbm) return NULL;
    out = FromHbitmap(hbm);
    DeleteObject(hbm);
    return out;
}

GpImage *Icons_ForPath(const wchar_t *path, int px)
{
    SHFILEINFOW sfi;
    wchar_t logo[MAX_PATH];
    GpImage *src = NULL, *out;
    if (Util_PackageLogo(path, logo) && GdipLoadImageFromFile(logo, &src) == 0 && src) {
        out = Scaled(src, px);
        GdipDisposeImage(src);
        if (out) return out;
    }
    out = FromFactory(path, px);

    if (out) return out;
    if (!ShellInfo(path, SHGFI_SYSICONINDEX, &sfi)) return NULL;
    out = FromSysIndex(sfi.iIcon, px);
    if (!out && ShellInfo(path, SHGFI_ICON | SHGFI_LARGEICON, &sfi) && sfi.hIcon) {
        out = FromHicon(sfi.hIcon, px);
        DestroyIcon(sfi.hIcon);
    }
    return out;
}

GpImage *Icons_ForRecycleBin(BOOL full, int px)
{
    SHSTOCKICONINFO sii;
    GpImage *exact = FromFactory(L"shell:RecycleBinFolder", px);
    if (exact) return exact;
    ZeroMemory(&sii, sizeof(sii));
    sii.cbSize = sizeof(sii);
    if (FAILED(SHGetStockIconInfo(full ? SIID_RECYCLERFULL : SIID_RECYCLER, SHGSI_SYSICONINDEX, &sii))) return NULL;
    return FromSysIndex(sii.iSysImageIndex, px);
}

GpImage *Icons_Shield(int px)
{
    SHSTOCKICONINFO sii;
    GpImage *out = NULL;

    ZeroMemory(&sii, sizeof(sii));
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(SIID_SHIELD, SHGSI_ICON | SHGSI_SMALLICON, &sii)) && sii.hIcon) {
        out = FromHicon(sii.hIcon, px);
        DestroyIcon(sii.hIcon);
    }
    return out;
}

/* FileDescription from the version resource, or an empty string. */
static void FileDescription(const wchar_t *path, wchar_t *out, size_t cap)
{
    DWORD handle = 0, size;
    void *data;
    struct { WORD lang, codepage; } *tr = NULL;
    UINT trLen = 0;
    wchar_t key[64];
    wchar_t *desc = NULL;
    UINT descLen = 0;

    out[0] = L'\0';
    size = GetFileVersionInfoSizeW(path, &handle);
    if (!size) return;
    data = HeapAlloc(GetProcessHeap(), 0, size);
    if (!data) return;
    if (GetFileVersionInfoW(path, 0, size, data) &&
        VerQueryValueW(data, L"\\VarFileInfo\\Translation", (void **)&tr, &trLen) && tr && trLen >= 4) {
        _snwprintf(key, 64, L"\\StringFileInfo\\%04x%04x\\FileDescription", tr[0].lang, tr[0].codepage);
        key[63] = L'\0';
        if (VerQueryValueW(data, key, (void **)&desc, &descLen) && desc && descLen > 1) {
            wcsncpy(out, desc, cap - 1);
            out[cap - 1] = L'\0';
        }
    }
    HeapFree(GetProcessHeap(), 0, data);
}

void Icons_Label(const wchar_t *path, wchar_t *out, size_t cap)
{
    SHFILEINFOW sfi;

    out[0] = L'\0';
    if (Util_HasExt(path, L".exe")) FileDescription(path, out, cap);
    if (out[0]) return;

    if (ShellInfo(path, SHGFI_DISPLAYNAME, &sfi) && sfi.szDisplayName[0]) {
        wcsncpy(out, sfi.szDisplayName, cap - 1);
        out[cap - 1] = L'\0';
        return;
    }
    wcsncpy(out, PathFindFileNameW(path), cap - 1);
    out[cap - 1] = L'\0';
    PathRemoveExtensionW(out);
}

BOOL Icons_ResolveShortcut(const wchar_t *lnk, wchar_t *target, size_t cap)
{
    IShellLinkW *sl = NULL;
    IPersistFile *pf = NULL;
    wchar_t raw[MAX_PATH], expanded[MAX_PATH];
    BOOL ok = FALSE;

    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&sl))) return FALSE;
    if (SUCCEEDED(sl->lpVtbl->QueryInterface(sl, &IID_IPersistFile, (void **)&pf))) {
        if (SUCCEEDED(pf->lpVtbl->Load(pf, lnk, STGM_READ)) &&
            SUCCEEDED(sl->lpVtbl->GetPath(sl, raw, MAX_PATH, NULL, SLGP_RAWPATH)) && raw[0]) {
            DWORD n = ExpandEnvironmentStringsW(raw, expanded, MAX_PATH);
            if (n > 0 && n <= MAX_PATH) {
                wcsncpy(target, expanded, cap - 1);
                target[cap - 1] = L'\0';
                ok = TRUE;
            }
        }
        pf->lpVtbl->Release(pf);
    }
    sl->lpVtbl->Release(sl);
    return ok;
}

/* A file system path (drive or UNC) that exists, as opposed to shell:, ms-settings: and other URIs. */
BOOL Icons_CanReveal(const wchar_t *path)
{
    BOOL fs = (path[0] && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')) || (path[0] == L'\\' && path[1] == L'\\');
    return fs && PathFileExistsW(path);
}

BOOL Icons_ShowInFolder(const wchar_t *path)
{
    wchar_t target[MAX_PATH];
    const wchar_t *p = path;
    PIDLIST_ABSOLUTE pidl;
    HRESULT hr;

    if (!Icons_CanReveal(path)) return FALSE;
    /* A shortcut stands for its program: show the program, and fall back to the shortcut itself. */
    if (Util_HasExt(path, L".lnk") && Icons_ResolveShortcut(path, target, MAX_PATH) && Icons_CanReveal(target)) p = target;

    pidl = ILCreateFromPathW(p);
    if (!pidl) return FALSE;
    hr = SHOpenFolderAndSelectItems(pidl, 0, NULL, 0);
    ILFree(pidl);
    return SUCCEEDED(hr);
}
