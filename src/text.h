/*
 * Text for the layered windows, drawn with GDI instead of GDI+. GDI hints glyphs to the pixel grid, which
 * keeps small text crisp (the same rendering the EDIT controls use), and ClearType triples the horizontal
 * resolution, which small Chinese characters need. GDI cannot write the alpha channel, so the text is
 * rendered white on black into a scratch bitmap and its per-channel brightness is used as coverage when
 * blending the color into the premultiplied ARGB surface.
 */
#ifndef WINDOCK_TEXT_H
#define WINDOCK_TEXT_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#define TEXT_LEFT    0
#define TEXT_CENTER  1
#define TEXT_RIGHT   2

/* Font of px pixels height (whole pixels keep the hinting sharp) with a GDI weight such as FW_NORMAL. Free with DeleteObject. */
HFONT Text_CreateFont(int px, int weight);

int Text_Width(HFONT font, const wchar_t *text);
int Text_Height(HFONT font);

/*
 * Draws one line, vertically centered in the x, y, w, h box, shortened with "..." when it does not fit.
 * `bits` is the top-down 32-bit premultiplied surface of surfW by surfH pixels. Drawing is clipped to it.
 */
void Text_Draw(void *bits, int surfW, int surfH, const wchar_t *text, int x, int y, int w, int h,
               HFONT font, UINT32 argb, int align);

/* Releases the scratch bitmap. */
void Text_Shutdown(void);

#endif /* WINDOCK_TEXT_H */
