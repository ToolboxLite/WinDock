#include "appmenu.h"

int AppMenu_Track(HWND owner, const AppMenuState *st, POINT pt, UINT tpm)
{
    HMENU menu = CreatePopupMenu();
    int cmd;

    if (!menu) return APPMENU_NONE;
    AppendMenuW(menu, MF_STRING, APPMENU_OPEN, L"打开");
    SetMenuDefaultItem(menu, APPMENU_OPEN, FALSE);
    AppendMenuW(menu, MF_STRING | (st->canAdmin ? 0 : MF_GRAYED), APPMENU_ADMIN, L"以管理员身份运行");
    if (st->running) AppendMenuW(menu, MF_STRING, APPMENU_QUIT, L"关闭所有窗口");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (st->canReveal ? 0 : MF_GRAYED), APPMENU_REVEAL, L"在文件夹中显示");
    if (st->canPin) {
        AppendMenuW(menu, MF_STRING, st->pinned ? APPMENU_UNPIN : APPMENU_PIN, st->pinned ? L"从 Dock 中移除" : L"添加到 Dock");
    }

    if (st->activate) SetForegroundWindow(owner);
    cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | tpm, pt.x, pt.y, 0, owner, NULL);
    PostMessageW(owner, WM_NULL, 0, 0);
    DestroyMenu(menu);
    return cmd;
}
