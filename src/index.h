/*
 * Search index, merged from CNLaunch: apps from the Start menu and the Store, desktop shortcuts,
 * Windows Settings pages and system tools, with pinyin search (initials and full pinyin) and
 * ranking that learns from what the user launches.
 *
 * The index is built on a worker thread. The result is posted to the notify window as
 * WM_INDEX_DONE, and that window passes it to Index_OnDone on the UI thread. All other
 * functions are for the UI thread only.
 */
#ifndef WINDOCK_INDEX_H
#define WINDOCK_INDEX_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#define WM_INDEX_DONE     (WM_APP + 20)   /* lParam: result of a rescan, give it to Index_OnDone */
#define WM_INDEX_CHANGED  (WM_APP + 21)   /* Start menu or installed apps changed: call Index_Rescan after a quiet period */

typedef enum IndexKind {
    IDX_APP = 0,    /* Start menu shortcut or Store app */
    IDX_SHORTCUT,   /* desktop shortcut */
    IDX_SETTING,    /* Windows Settings page */
    IDX_TOOL,       /* system tool, console or control panel applet */
    IDX_OTHER       /* anything else the shell lists */
} IndexKind;

typedef struct IndexItem {
    wchar_t *name;      /* display name */
    wchar_t *lname;     /* lower-cased name */
    wchar_t *initials;  /* pinyin initials, lower case */
    wchar_t *full;      /* full pinyin, lower case */
    wchar_t *path;      /* .lnk/.exe path, ms-settings: URI or shell:AppsFolder\AUMID */
    wchar_t *alias;     /* extra search keywords, lower case (may be NULL) */
    wchar_t *aliasIni;
    wchar_t *aliasFull;
    wchar_t *args;      /* fixed arguments for built-in tools (may be NULL) */
    wchar_t *iconPath;  /* take the icon from here instead of `path` (may be NULL) */
    IndexKind kind;
    BOOL appList;       /* belongs in the Launchpad app list: a program from the Start menu or the Store */
    int uses;           /* launch count (learned) */
} IndexItem;

/* Loads the cache file, starts watching for installs and uninstalls, and starts the first scan. */
BOOL Index_Init(HWND notify);
void Index_Shutdown(void);

/* Starts a scan on a worker thread unless one is running. */
void Index_Rescan(void);

/* Takes over the result of a scan. Returns TRUE when it differs from the index in use. */
BOOL Index_OnDone(LPARAM result);

int Index_Count(void);
const IndexItem *Index_At(int i);

/* Best matches for the query (spaces trimmed, case ignored), best first. An empty query lists the most used items. */
int Index_Search(const wchar_t *query, int *hits, int maxHits);

/*
 * Whether a name matches a query the way the search does: part of the name, pinyin initials, full pinyin,
 * or one of the keyword aliases (case ignored, spaces around the query trimmed). An empty query matches everything.
 * Works on any name, so other lists can reuse it.
 */
BOOL Index_NameMatches(const wchar_t *name, const wchar_t *query);

/* The program to start for "run as administrator", or NULL when the item cannot be elevated. */
const wchar_t *Index_AdminTarget(const IndexItem *it);

/* Starts the item and counts the launch. Returns FALSE when the shell refuses (or the user cancels the UAC prompt). */
BOOL Index_Launch(int i, BOOL admin);

#endif /* WINDOCK_INDEX_H */
