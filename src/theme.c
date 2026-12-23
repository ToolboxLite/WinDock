#include "theme.h"
#include "gdip.h"

static const Theme kDark = {
    ARGB(205, 36, 37, 44), ARGB(75, 255, 255, 255), ARGB(255, 242, 242, 247), ARGB(255, 152, 152, 164),
    ARGB(40, 255, 255, 255), ARGB(190, 235, 235, 242), RGB(246, 246, 250)
};

static const Theme kLight = {
    ARGB(212, 246, 246, 249), ARGB(60, 0, 0, 0), ARGB(255, 30, 30, 34), ARGB(255, 112, 112, 122),
    ARGB(36, 0, 0, 0), ARGB(175, 60, 60, 68), RGB(28, 28, 32)
};

BOOL Theme_SystemIsDark(void)
{
    DWORD v = 1, n = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &v, &n) == ERROR_SUCCESS) {
        return v == 0;
    }
    return TRUE;
}

static int g_mode;

void Theme_SetMode(int mode)
{
    g_mode = (mode == 1 || mode == 2) ? mode : 0;
}

BOOL Theme_IsDark(void)
{
    if (g_mode == 1) return TRUE;
    if (g_mode == 2) return FALSE;
    return Theme_SystemIsDark();
}

const Theme *Theme_Get(BOOL dark)
{
    return dark ? &kDark : &kLight;
}

UINT32 Theme_WithAlpha(UINT32 argb, int alpha)
{
    if (alpha < 0) alpha = 0;
    if (alpha > 255) alpha = 255;
    return (argb & 0x00FFFFFFu) | ((UINT32)alpha << 24);
}
