/* Small helpers shared by the dock and the desktop organizer. */
#ifndef WINDOCK_UTIL_H
#define WINDOCK_UTIL_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shtypes.h>

/* %APPDATA%\WinToolboxLite\windock, created on demand. Returns FALSE when it cannot be created. */
BOOL Util_DataDir(wchar_t *out, size_t cap);

BOOL Util_Launch(const wchar_t *path, const wchar_t *args, BOOL admin);
const wchar_t *Util_PackageId(const wchar_t *path);
HRESULT Util_ShellId(const wchar_t *path, PIDLIST_ABSOLUTE *pidl);
BOOL Util_PackageLogo(const wchar_t *path, wchar_t out[MAX_PATH]);

/* Reads a whole file as UTF-8 (BOM allowed) into a new wchar_t buffer. Free with free(). NULL on failure. */
wchar_t *Util_ReadTextFile(const wchar_t *path);

/* Writes text as UTF-8 without BOM, replacing the file. */
BOOL Util_WriteTextFile(const wchar_t *path, const wchar_t *text);

/* Display scale of the primary monitor: 1.0 at 96 dpi. */
float Util_DpiScale(void);

/* TRUE when the extension of path equals ext (".exe"), ignoring case. */
BOOL Util_HasExt(const wchar_t *path, const wchar_t *ext);

/* Appends a single character or string to a growing text buffer. */
typedef struct TextBuf {
    wchar_t *data;
    size_t len, cap;
} TextBuf;
void TextBuf_Append(TextBuf *b, const wchar_t *s);
void TextBuf_Free(TextBuf *b);

#endif /* WINDOCK_UTIL_H */
