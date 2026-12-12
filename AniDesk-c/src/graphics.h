#ifndef ANIDESK_C_GRAPHICS_H
#define ANIDESK_C_GRAPHICS_H

#include <stdbool.h>
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

typedef D2D1_RECT_F Rect;
typedef enum { CHEVRON_LEFT, CHEVRON_RIGHT, CHEVRON_DOWN, CHEVRON_UP } Chevron;

typedef struct {
    ID2D1Bitmap *bitmap;
    UINT width;
    UINT height;
    unsigned resource;
    wchar_t *file;
    bool embedded;
} CoverImage;

typedef struct {
    ID2D1Factory *factory;
    IDWriteFactory *write;
    IWICImagingFactory *wic;
    ID2D1RenderTarget *target;
    ID2D1HwndRenderTarget *window_target;
    UINT render_width;
    UINT render_height;
    ID2D1SolidColorBrush *brush;
    IDWriteTextFormat *fonts[7][2];
    CoverImage images[48];
    size_t replace_image;
    const wchar_t *data_directory;
} Graphics;

enum {
    TEXT_BOLD = 1,
    TEXT_CENTER = 2,
    TEXT_WRAP = 4,
    TEXT_TOP = 8
};

bool graphics_init(Graphics *graphics, const wchar_t *data_directory);
bool graphics_window(Graphics *graphics, HWND window, UINT width, UINT height, UINT dpi);
bool graphics_bitmap(Graphics *graphics, unsigned width, unsigned height, IWICBitmap **bitmap);
bool graphics_save_png(Graphics *graphics, IWICBitmap *bitmap, const wchar_t *path);
void graphics_drop_images(Graphics *graphics);
void graphics_release(Graphics *graphics);
void graphics_begin(Graphics *graphics);
bool graphics_end(Graphics *graphics);

Rect box(float x, float y, float width, float height);
void paint_fill(Graphics *graphics, Rect rect, unsigned rgb);
void paint_line(Graphics *graphics, float x1, float y1, float x2, float y2, float stroke, unsigned rgb);
void paint_chevron(Graphics *graphics, Rect rect, Chevron direction, float span, unsigned rgb);
void paint_triangle(Graphics *graphics, const D2D1_POINT_2F points[3], unsigned rgb);
void paint_rounded(Graphics *graphics, Rect rect, float radius, unsigned fill, unsigned border, float stroke);
void paint_ellipse(Graphics *graphics, Rect rect, unsigned rgb, float opacity);
void paint_gradient(Graphics *graphics, Rect rect, unsigned first, unsigned last, bool vertical, float end_alpha);
void paint_text(Graphics *graphics, Rect rect, const wchar_t *text, unsigned rgb, unsigned size, unsigned style);
bool paint_picture(Graphics *graphics, Rect rect, const wchar_t *cache_key, unsigned resource, float radius, float position);
bool paint_embedded_picture(Graphics *graphics, Rect rect, const wchar_t *anime_id, float radius);
void paint_clip(Graphics *graphics, Rect rect);
void paint_unclip(Graphics *graphics);

#endif
