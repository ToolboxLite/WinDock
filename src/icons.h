/* Shell icons as GDI+ bitmaps, plus display names and shortcut targets. */
#ifndef WINDOCK_ICONS_H
#define WINDOCK_ICONS_H

#include "gdip.h"

/* Starts and stops GDI+. Icons_Init returns FALSE when GDI+ cannot start. */
BOOL Icons_Init(void);
void Icons_Shutdown(void);

/* Icon of a file, folder or shortcut, or of a "shell:..." item such as shell:MyComputerFolder, scaled to px by px. NULL when the shell has none. */
GpImage *Icons_ForPath(const wchar_t *path, int px);
GpImage *Icons_ForRecycleBin(BOOL full, int px);

/* The UAC shield, px by px. */
GpImage *Icons_Shield(int px);
void Icons_Free(GpImage *icon);

/* Draws an icon bitmap into w by h at x, y. When the sizes match it is copied 1:1 on whole pixels, otherwise it is scaled without softening the edges. */
void Icons_Draw(GpGraphics *g, GpImage *img, float x, float y, float w, float h);

/* Index in the shell's small system image list (-1 on failure), and that list for a ListView. */
int Icons_SysIndex(const wchar_t *path);
void *Icons_SmallImageList(void);

/* Name shown under the icon: file description for programs, shell display name otherwise. */
void Icons_Label(const wchar_t *path, wchar_t *out, size_t cap);

/* Target path of a .lnk file. Returns FALSE when it cannot be resolved. */
BOOL Icons_ResolveShortcut(const wchar_t *lnk, wchar_t *target, size_t cap);

/* TRUE when path is a file or folder that exists on disk, so it can be shown in Explorer. FALSE for shell: and ms-settings: items. */
BOOL Icons_CanReveal(const wchar_t *path);

/* Opens the folder of a program in Explorer with it selected. For a .lnk it selects the program the shortcut starts. */
BOOL Icons_ShowInFolder(const wchar_t *path);

#endif /* WINDOCK_ICONS_H */
