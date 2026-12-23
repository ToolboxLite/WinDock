/*
 * Colors shared by the dock and the search panel, in a dark and a light variant that follow the
 * Windows "app mode" setting.
 */
#ifndef WINDOCK_THEME_H
#define WINDOCK_THEME_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

typedef struct Theme {
    UINT32 tint;        /* panel fill (translucent) */
    UINT32 border;      /* 1 px outline */
    UINT32 text;        /* primary text */
    UINT32 sub;         /* secondary text */
    UINT32 sep;         /* separators and placeholders */
    UINT32 glyph;       /* icons drawn in the theme color */
    COLORREF editText;  /* text color of the search field */
} Theme;

/* TRUE when Windows apps use the dark mode (the default when the setting cannot be read). */
BOOL Theme_SystemIsDark(void);

/* The user's choice: 0 follows Windows, 1 dark, 2 light. */
void Theme_SetMode(int mode);

/* Whether to draw dark: the chosen mode, or Windows' when it follows the system. */
BOOL Theme_IsDark(void);

const Theme *Theme_Get(BOOL dark);

/* The same color with another alpha (0..255). */
UINT32 Theme_WithAlpha(UINT32 argb, int alpha);

#endif /* WINDOCK_THEME_H */
