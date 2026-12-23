/*
 * WinDock public interface.
 *
 * Standalone: the exe runs Dock_Run(hInst, FALSE).
 * Embedded:   WinToolboxLite starts the exe with --embedded (or a host calls Dock_Run(hInst, TRUE)).
 *             The menu then has no "exit" entry, and the host controls WinDock by posting WM_CLOSE
 *             or the registered messages below to the main window (class DOCK_WND_CLASS).
 */
#ifndef WINDOCK_DOCK_H
#define WINDOCK_DOCK_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#define DOCK_APP_NAME    L"WinDock"
#define DOCK_WND_CLASS   L"WinDockMainWnd"

/* Registered by name, so every process in the session gets the same ids. */
#define DOCK_MSG_OPEN      L"WinToolboxLite.Open"          /* opens the search */
#define DOCK_MSG_ORGANIZE  L"WinToolboxLite.Organize"      /* opens the desktop organizer */
#define DOCK_MSG_TOGGLE    L"WinToolboxLite.ToggleDock"    /* shows or hides the dock */
#define DOCK_MSG_SETTINGS  L"WinToolboxLite.Settings"      /* opens the hotkey window */
#define DOCK_MSG_RESCAN    L"WinToolboxLite.Rescan"        /* rescans the apps */

/* Runs the dock until its main window is destroyed. Returns the exit code. */
int Dock_Run(HINSTANCE hInst, BOOL embedded);

#endif /* WINDOCK_DOCK_H */
