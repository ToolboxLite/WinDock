/*
 * Launchpad: a full-screen, macOS style grid of the apps installed on the system (Start menu
 * shortcuts and Store apps) over a blurred copy of the screen. Click an app to start it,
 * right-click it to add it to or remove it from the dock.
 */
#ifndef WINDOCK_LAUNCHPAD_H
#define WINDOCK_LAUNCHPAD_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

/*
 * What the launchpad needs from the dock. Paths are the ones the launchpad lists. The dock's apps are
 * numbered 0..dockCount()-1 from the left, so arrow keys can move from the grid into the dock:
 * dockSelect shows one as picked (-1 clears it), dockActivate starts it.
 */
typedef struct LaunchpadHost {
    BOOL (*isPinned)(const wchar_t *path);
    void (*pin)(const wchar_t *path);
    void (*unpin)(const wchar_t *path);
    int (*dockCount)(void);
    void (*dockSelect)(int ord);
    void (*dockActivate)(int ord);
    /* Dragging an app onto the dock, in screen coordinates. dockDragOver shows where it would land and returns
       TRUE while the point is over the dock; dockDrop pins the app there and returns TRUE when it did;
       dockDragEnd removes the drop marker. */
    BOOL (*dockDragOver)(int sx, int sy);
    BOOL (*dockDrop)(const wchar_t *path, int sx, int sy);
    void (*dockDragEnd)(void);
} LaunchpadHost;

/* Opens the launchpad on the primary monitor. Does nothing when it is already open. */
void Launchpad_Show(HINSTANCE hInst, const LaunchpadHost *host);

void Launchpad_Close(void);

/* TRUE while the launchpad is open. */
BOOL Launchpad_IsVisible(void);

/* The search index changed (an app was installed or removed): update the grid when it is open. */
void Launchpad_OnIndexChanged(void);

/* Closes the launchpad and frees its cached app list and icons. Call once at exit. */
void Launchpad_Shutdown(void);

#endif /* WINDOCK_LAUNCHPAD_H */
