/* Small window for choosing the hotkey that opens the search. */
#ifndef WINDOCK_HOTKEY_H
#define WINDOCK_HOTKEY_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

/* Registers the new hotkey and returns TRUE, or leaves the old one in place and returns FALSE. */
typedef BOOL (*HotkeyApply)(UINT mod, UINT vk);

/* Text such as "Alt+Space". */
void Hotkey_Text(UINT mod, UINT vk, wchar_t *out, int cap);

/* Opens the window (one instance) showing the current hotkey. */
void Hotkey_ShowDialog(HINSTANCE hInst, UINT mod, UINT vk, HotkeyApply apply);

void Hotkey_CloseDialog(void);

#endif /* WINDOCK_HOTKEY_H */
