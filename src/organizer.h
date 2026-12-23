/*
 * Desktop organizer: moves loose files from the user's desktop into
 * "Desktop\桌面整理\<group>" folders, grouped by file type or by modified month.
 * Folders and hidden files are left alone, and every run can be undone.
 */
#ifndef WINDOCK_ORGANIZER_H
#define WINDOCK_ORGANIZER_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

/* Opens the preview window (one instance), or brings it to the front. */
void Organizer_ShowDialog(HINSTANCE hInst);

/* Moves the files of the last run back. Asks nothing, reports the result in a message box. */
void Organizer_Undo(HWND owner);

/* Opens the destination folder in Explorer, creating it when needed. */
void Organizer_OpenFolder(void);

/* Closes the preview window if it is open. */
void Organizer_Close(void);

#endif /* WINDOCK_ORGANIZER_H */
