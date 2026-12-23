/*
 * Minimal GDI+ flat API declarations for C. MinGW's gdiplus headers only work in C++,
 * so the few functions WinDock needs are declared here. Link with -lgdiplus.
 * Status codes: 0 means Ok.
 */
#ifndef WINDOCK_GDIP_H
#define WINDOCK_GDIP_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

typedef struct GpGraphics GpGraphics;
typedef struct GpImage GpImage;       /* also used for bitmaps */
typedef struct GpBrush GpBrush;       /* solid and gradient brushes */
typedef struct GpPen GpPen;
typedef struct GpPath GpPath;
typedef struct GpFont GpFont;
typedef struct GpFontFamily GpFontFamily;
typedef struct GpStringFormat GpStringFormat;

typedef struct GdipStartupInput {
    UINT32 GdiplusVersion;
    void *DebugEventCallback;
    BOOL SuppressBackgroundThread;
    BOOL SuppressExternalCodecs;
} GdipStartupInput;

typedef struct GdipRect { INT X, Y, Width, Height; } GdipRect;
typedef struct GdipRectF { float X, Y, Width, Height; } GdipRectF;

typedef struct GdipBitmapData {
    UINT Width, Height;
    INT Stride;
    INT PixelFormat;
    void *Scan0;
    UINT_PTR Reserved;
} GdipBitmapData;

#define GDIP_PIXELFORMAT_32PARGB  0x000E200B
#define GDIP_SMOOTHING_ANTIALIAS  4
#define GDIP_INTERP_BILINEAR_HQ   6
#define GDIP_INTERP_NEAREST       5
#define GDIP_INTERP_BICUBIC_HQ    7
#define GDIP_LOCK_WRITE           2
#define GDIP_PIXELOFFSET_HQ       2
#define GDIP_TEXT_ANTIALIAS       4
#define GDIP_WRAP_TILE_FLIP_XY    3       /* edge pixels blend with their mirror image, not with transparent black */
#define GDIP_GRADIENT_VERTICAL    1
#define GDIP_WRAP_TILE            0
#define GDIP_FONT_BOLD            1
#define GDIP_UNIT_WORLD           0
#define GDIP_UNIT_PIXEL           2
#define GDIP_ALIGN_NEAR           0
#define GDIP_ALIGN_CENTER         1
#define GDIP_ALIGN_FAR            2
#define GDIP_COMBINE_REPLACE      0
#define GDIP_FORMAT_NOWRAP        0x1000
#define GDIP_TRIM_ELLIPSIS_CHAR   3

#define ARGB(a, r, g, b) ((UINT32)(((UINT32)(a) << 24) | ((UINT32)(r) << 16) | ((UINT32)(g) << 8) | (UINT32)(b)))

int  WINAPI GdiplusStartup(ULONG_PTR *token, const GdipStartupInput *input, void *output);
void WINAPI GdiplusShutdown(ULONG_PTR token);

int WINAPI GdipCreateBitmapFromScan0(INT w, INT h, INT stride, INT format, BYTE *scan0, GpImage **bmp);
int WINAPI GdipCreateBitmapFromHICON(HICON icon, GpImage **bmp);
int WINAPI GdipCreateBitmapFromHBITMAP(HBITMAP bitmap, HPALETTE palette, GpImage **bmp);
int WINAPI GdipGetImageGraphicsContext(GpImage *image, GpGraphics **g);
int WINAPI GdipDisposeImage(GpImage *image);
int WINAPI GdipGetImageWidth(GpImage *image, UINT *width);
int WINAPI GdipLoadImageFromFile(const WCHAR *file, GpImage **image);
int WINAPI GdipGetImageHeight(GpImage *image, UINT *height);
int WINAPI GdipBitmapLockBits(GpImage *bitmap, const GdipRect *rect, UINT flags, INT format, GdipBitmapData *data);
int WINAPI GdipBitmapUnlockBits(GpImage *bitmap, GdipBitmapData *data);
int WINAPI GdipDeleteGraphics(GpGraphics *g);

int WINAPI GdipGraphicsClear(GpGraphics *g, UINT32 argb);
int WINAPI GdipSetSmoothingMode(GpGraphics *g, int mode);
int WINAPI GdipSetInterpolationMode(GpGraphics *g, int mode);
int WINAPI GdipSetPixelOffsetMode(GpGraphics *g, int mode);
int WINAPI GdipSetTextRenderingHint(GpGraphics *g, int hint);
int WINAPI GdipSetClipRectI(GpGraphics *g, INT x, INT y, INT w, INT h, int combine);
int WINAPI GdipResetClip(GpGraphics *g);

int WINAPI GdipCreateSolidFill(UINT32 argb, GpBrush **brush);
int WINAPI GdipSetSolidFillColor(GpBrush *brush, UINT32 argb);
int WINAPI GdipCreateLineBrushFromRectI(const GdipRect *rect, UINT32 c1, UINT32 c2, int mode, int wrap, GpBrush **brush);
int WINAPI GdipDeleteBrush(GpBrush *brush);
int WINAPI GdipCreatePen1(UINT32 argb, float width, int unit, GpPen **pen);
int WINAPI GdipDeletePen(GpPen *pen);

int WINAPI GdipCreatePath(int fillMode, GpPath **path);
int WINAPI GdipDeletePath(GpPath *path);
int WINAPI GdipAddPathArc(GpPath *path, float x, float y, float w, float h, float startAngle, float sweepAngle);
int WINAPI GdipClosePathFigure(GpPath *path);
int WINAPI GdipFillPath(GpGraphics *g, GpBrush *brush, GpPath *path);
int WINAPI GdipDrawPath(GpGraphics *g, GpPen *pen, GpPath *path);
int WINAPI GdipFillRectangle(GpGraphics *g, GpBrush *brush, float x, float y, float w, float h);
int WINAPI GdipDrawEllipse(GpGraphics *g, GpPen *pen, float x, float y, float w, float h);
int WINAPI GdipSetClipPath(GpGraphics *g, GpPath *path, int combine);
int WINAPI GdipFillEllipse(GpGraphics *g, GpBrush *brush, float x, float y, float w, float h);
int WINAPI GdipDrawLine(GpGraphics *g, GpPen *pen, float x1, float y1, float x2, float y2);
int WINAPI GdipDrawImageRect(GpGraphics *g, GpImage *image, float x, float y, float w, float h);

typedef struct GpImageAttributes GpImageAttributes;
typedef void *GpImageAbort;
int WINAPI GdipCreateImageAttributes(GpImageAttributes **attrs);
int WINAPI GdipDisposeImageAttributes(GpImageAttributes *attrs);
int WINAPI GdipSetImageAttributesWrapMode(GpImageAttributes *attrs, int wrap, UINT32 argb, BOOL clamp);
int WINAPI GdipDrawImageRectRect(GpGraphics *g, GpImage *image, float dx, float dy, float dw, float dh,
                                 float sx, float sy, float sw, float sh, int srcUnit,
                                 const GpImageAttributes *attrs, GpImageAbort callback, void *callbackData);

int WINAPI GdipCreateFontFamilyFromName(const WCHAR *name, void *collection, GpFontFamily **family);
int WINAPI GdipDeleteFontFamily(GpFontFamily *family);
int WINAPI GdipCreateFont(const GpFontFamily *family, float emSize, int style, int unit, GpFont **font);
int WINAPI GdipDeleteFont(GpFont *font);
int WINAPI GdipCreateStringFormat(int flags, WORD language, GpStringFormat **format);
int WINAPI GdipDeleteStringFormat(GpStringFormat *format);
int WINAPI GdipSetStringFormatAlign(GpStringFormat *format, int align);
int WINAPI GdipSetStringFormatLineAlign(GpStringFormat *format, int align);
int WINAPI GdipSetStringFormatTrimming(GpStringFormat *format, int trimming);
int WINAPI GdipMeasureString(GpGraphics *g, const WCHAR *str, INT len, const GpFont *font, const GdipRectF *layout,
                             const GpStringFormat *format, GdipRectF *bounds, INT *codepointsFitted, INT *linesFilled);
int WINAPI GdipDrawString(GpGraphics *g, const WCHAR *str, INT len, const GpFont *font, const GdipRectF *layout,
                          const GpStringFormat *format, const GpBrush *brush);

#endif /* WINDOCK_GDIP_H */
