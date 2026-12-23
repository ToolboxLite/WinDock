/*
 * The right-click menu of an app, the same in the launchpad, the search and the dock:
 *   Open / Run as administrator / Close all windows / Show in folder / Add to or remove from the dock.
 * The caller fills in what is possible; what is not is grayed out (or left out, for "close all windows").
 */
#ifndef WINDOCK_APPMENU_H
#define WINDOCK_APPMENU_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

typedef enum AppMenuCmd {
    APPMENU_NONE = 0,
    APPMENU_OPEN,
    APPMENU_ADMIN,
    APPMENU_QUIT,       /* close all windows of the program */
    APPMENU_REVEAL,     /* show in folder */
    APPMENU_PIN,
    APPMENU_UNPIN
} AppMenuCmd;

typedef struct AppMenuState {
    BOOL canAdmin;      /* can be started elevated */
    BOOL canReveal;     /* has a file on disk */
    BOOL canPin;        /* can be put in the dock; when FALSE no pin entry is shown */
    BOOL pinned;        /* is in the dock now */
    BOOL running;       /* has windows open: shows "close all windows" */
    BOOL activate;      /* make the owner the foreground window first (needed for a window that is not active, such as the dock) */
} AppMenuState;

/*
 * Shows the menu at pt and returns the chosen command: an AppMenuCmd or 0 when dismissed.
 * `owner` must be a window of this thread. tpm are TrackPopupMenu alignment flags.
 */
int AppMenu_Track(HWND owner, const AppMenuState *st, POINT pt, UINT tpm);

#endif /* WINDOCK_APPMENU_H */
