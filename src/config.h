/*
 * Dock settings and the list of pinned items, stored as UTF-8 text in %APPDATA%\WinToolboxLite\windock\dock.ini:
 *   size=48        icon size in pixels at 96 dpi
 *   zoom=170       magnification in percent, 100 turns it off
 *   hidewhenopen=1   hide the dock while a window is open (it shows on the desktop)
 *   hotkey_mod=1     launcher hotkey: RegisterHotKey modifiers (MOD_ALT = 1) and virtual key (VK_SPACE = 32)
 *   hotkey_vk=32
 *   theme=0          0 follows Windows, 1 dark, 2 light
 *   dock=1           0 hides the dock (a tray icon opens the menu instead)
 *   search=1         0 turns the search hotkey off
 *   item=C:\path   one line per pinned item, in display order
 */
#ifndef WINDOCK_CONFIG_H
#define WINDOCK_CONFIG_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#define CONFIG_MAX_PINNED 64

typedef struct DockSettings {
    int iconSize;    /* 32..96 */
    int zoom;        /* 100..250 */
    BOOL smartHide;  /* hide while a window is open; shown on the desktop or when summoned */
    UINT hkMod, hkVk; /* hotkey that opens the search and brings the dock back */
    int theme;       /* 0 follows Windows, 1 dark, 2 light */
    BOOL dockOn;     /* show the dock */
    BOOL searchOn;   /* the search can be opened with the hotkey */
} DockSettings;

/* Loads the file. When it does not exist, fills defaults and the default pinned items. */
void Config_Load(DockSettings *s, wchar_t paths[][MAX_PATH], int *count);

/* The pinned items of a fresh install: This PC, Control Panel and the common folders. */
void Config_DefaultItems(wchar_t paths[][MAX_PATH], int *count);

/* Saves settings and the pinned item paths. Returns FALSE on write errors. */
BOOL Config_Save(const DockSettings *s, const wchar_t *const *paths, int count);

#endif /* WINDOCK_CONFIG_H */
