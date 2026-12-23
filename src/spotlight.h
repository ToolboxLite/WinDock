/*
 * Spotlight style search, the launcher merged from CNLaunch: a rounded frosted panel with a big search
 * field and a short result list. Type to search apps, Windows Settings and system tools (pinyin
 * works), Enter to open, double Enter or Ctrl+Shift+Enter to run as administrator, Esc to close.
 */
#ifndef WINDOCK_SPOTLIGHT_H
#define WINDOCK_SPOTLIGHT_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "launchpad.h"   /* LaunchpadHost: how the search adds items to the dock */

void Spotlight_Show(HINSTANCE hInst, const LaunchpadHost *host);
void Spotlight_Hide(void);
/* Shows the search, or hides it when it is already open and in front. */
void Spotlight_Toggle(HINSTANCE hInst, const LaunchpadHost *host);
BOOL Spotlight_IsVisible(void);

/* The index changed: refresh the results. */
void Spotlight_OnIndexChanged(void);

void Spotlight_Shutdown(void);

#endif /* WINDOCK_SPOTLIGHT_H */
