#include <windows.h>
#include <initguid.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <wincrypt.h>

#include "graphics.h"
#include "storage.h"

static D2D1_COLOR_F color(unsigned rgb, float alpha)
{
    return (D2D1_COLOR_F){(float)((rgb >> 16) & 255) / 255, (float)((rgb >> 8) & 255) / 255,
                         (float)(rgb & 255) / 255, alpha};
}

static ID2D1Brush *brush(Graphics *graphics, unsigned rgb, float opacity)
{
    D2D1_COLOR_F value = color(rgb, opacity);
    ID2D1SolidColorBrush_SetColor(graphics->brush, &value);
    return (ID2D1Brush *)graphics->brush;
}

static void release_image(CoverImage *image)
{
    if (image->bitmap) ID2D1Bitmap_Release(image->bitmap);
    free(image->file);
    *image = (CoverImage){0};
}

void graphics_drop_images(Graphics *graphics)
{
    for (size_t index = 0; index < ARRAYSIZE(graphics->images); ++index) release_image(&graphics->images[index]);
    graphics->replace_image = 0;
}

static void release_target(Graphics *graphics)
{
    graphics_drop_images(graphics);
    if (graphics->brush) ID2D1SolidColorBrush_Release(graphics->brush);
    if (graphics->target) ID2D1RenderTarget_Release(graphics->target);
    graphics->brush = NULL;
    graphics->target = NULL;
    graphics->window_target = NULL;
    graphics->render_width = 0;
    graphics->render_height = 0;
}

bool graphics_init(Graphics *graphics, const wchar_t *data_directory)
{
    *graphics = (Graphics){ .data_directory = data_directory };
    HRESULT status = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&graphics->factory);
    if (SUCCEEDED(status)) {
        status = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory, (IUnknown **)&graphics->write);
    }
    if (SUCCEEDED(status)) {
        status = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
                                  (void **)&graphics->wic);
    }
    if (SUCCEEDED(status)) return true;
    graphics_release(graphics);
    return false;
}

void graphics_release(Graphics *graphics)
{
    release_target(graphics);
    for (size_t size = 0; size < ARRAYSIZE(graphics->fonts); ++size) {
        for (size_t weight = 0; weight < 2; ++weight) {
            if (graphics->fonts[size][weight]) IDWriteTextFormat_Release(graphics->fonts[size][weight]);
        }
    }
    if (graphics->wic) IWICImagingFactory_Release(graphics->wic);
    if (graphics->write) IDWriteFactory_Release(graphics->write);
    if (graphics->factory) ID2D1Factory_Release(graphics->factory);
    *graphics = (Graphics){0};
}

static bool create_brush(Graphics *graphics)
{
    D2D1_COLOR_F black = color(0, 1);
    if (SUCCEEDED(ID2D1RenderTarget_CreateSolidColorBrush(graphics->target, &black, NULL, &graphics->brush))) return true;
    release_target(graphics);
    return false;
}

bool graphics_window(Graphics *graphics, HWND window, UINT width, UINT height, UINT dpi)
{
    if (!width || !height) return false;
    D2D1_SIZE_U size = {width, height};
    if (graphics->window_target) {
        if ((graphics->render_width != width || graphics->render_height != height) &&
            FAILED(ID2D1HwndRenderTarget_Resize(graphics->window_target, &size))) {
            release_target(graphics);
            return false;
        }
        graphics->render_width = width;
        graphics->render_height = height;
        ID2D1RenderTarget_SetDpi(graphics->target, (FLOAT)dpi, (FLOAT)dpi);
        return true;
    }
    D2D1_RENDER_TARGET_PROPERTIES properties = { .dpiX = (FLOAT)dpi, .dpiY = (FLOAT)dpi };
    D2D1_HWND_RENDER_TARGET_PROPERTIES window_properties = { .hwnd = window, .pixelSize = size };
    if (FAILED(ID2D1Factory_CreateHwndRenderTarget(graphics->factory, &properties, &window_properties,
                                                 &graphics->window_target))) return false;
    graphics->target = (ID2D1RenderTarget *)graphics->window_target;
    graphics->render_width = width;
    graphics->render_height = height;
    return create_brush(graphics);
}

bool graphics_bitmap(Graphics *graphics, unsigned width, unsigned height, IWICBitmap **bitmap)
{
    HRESULT status = IWICImagingFactory_CreateBitmap(graphics->wic, width, height, &GUID_WICPixelFormat32bppPBGRA,
                                                      WICBitmapCacheOnLoad, bitmap);
    if (FAILED(status)) return false;
    D2D1_RENDER_TARGET_PROPERTIES properties = { .type = D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        .pixelFormat = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, .dpiX = 96, .dpiY = 96 };
    if (SUCCEEDED(ID2D1Factory_CreateWicBitmapRenderTarget(graphics->factory, *bitmap, &properties, &graphics->target)) &&
        create_brush(graphics)) return true;
    IWICBitmap_Release(*bitmap);
    *bitmap = NULL;
    return false;
}

bool graphics_save_png(Graphics *graphics, IWICBitmap *bitmap, const wchar_t *path)
{
    IWICStream *stream = NULL;
    IWICBitmapEncoder *encoder = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    HRESULT status = IWICImagingFactory_CreateStream(graphics->wic, &stream);
    if (SUCCEEDED(status)) status = IWICStream_InitializeFromFilename(stream, path, GENERIC_WRITE);
    if (SUCCEEDED(status)) status = IWICImagingFactory_CreateEncoder(graphics->wic, &GUID_ContainerFormatPng, NULL, &encoder);
    if (SUCCEEDED(status)) status = IWICBitmapEncoder_Initialize(encoder, (IStream *)stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(status)) status = IWICBitmapEncoder_CreateNewFrame(encoder, &frame, NULL);
    if (SUCCEEDED(status)) status = IWICBitmapFrameEncode_Initialize(frame, NULL);
    if (SUCCEEDED(status)) status = IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource *)bitmap, NULL);
    if (SUCCEEDED(status)) status = IWICBitmapFrameEncode_Commit(frame);
    if (SUCCEEDED(status)) status = IWICBitmapEncoder_Commit(encoder);
    if (frame) IWICBitmapFrameEncode_Release(frame);
    if (encoder) IWICBitmapEncoder_Release(encoder);
    if (stream) IWICStream_Release(stream);
    return SUCCEEDED(status);
}

void graphics_begin(Graphics *graphics)
{
    ID2D1RenderTarget_BeginDraw(graphics->target);
}

bool graphics_end(Graphics *graphics)
{
    HRESULT status = ID2D1RenderTarget_EndDraw(graphics->target, NULL, NULL);
    if (status == (HRESULT)D2DERR_RECREATE_TARGET) release_target(graphics);
    return SUCCEEDED(status);
}

Rect box(float x, float y, float width, float height)
{
    return (Rect){x, y, x + width, y + height};
}

void paint_fill(Graphics *graphics, Rect rect, unsigned rgb)
{
    ID2D1RenderTarget_FillRectangle(graphics->target, &rect, brush(graphics, rgb, 1));
}

void paint_line(Graphics *graphics, float x1, float y1, float x2, float y2, float stroke, unsigned rgb)
{
    D2D1_POINT_2F start = {x1, y1}, end = {x2, y2};
    ID2D1RenderTarget_DrawLine(graphics->target, start, end, brush(graphics, rgb, 1), stroke, NULL);
}

void paint_chevron(Graphics *g, Rect rect, Chevron direction, float span, unsigned rgb)
{
    float x = (rect.left + rect.right) * .5f, y = (rect.top + rect.bottom) * .5f;
    float h = span * .5f;
    float dx = direction == CHEVRON_LEFT ? -1 : direction == CHEVRON_RIGHT ? 1 : 0;
    float dy = direction == CHEVRON_UP ? -1 : direction == CHEVRON_DOWN ? 1 : 0;
    float tip_x = x + dx * h * .5f, tip_y = y + dy * h * .5f;
    float radius = span >= 11 ? 1 : .9f;
    for (int side = -1; side <= 1; side += 2) {
        float end_x = tip_x - dx * h + side * dy * h;
        float end_y = tip_y - dy * h + side * dx * h;
        paint_line(g, tip_x, tip_y, end_x, end_y, radius * 2, rgb);
        paint_ellipse(g, box(end_x - radius, end_y - radius, radius * 2, radius * 2), rgb, 1);
    }
    paint_ellipse(g, box(tip_x - radius, tip_y - radius, radius * 2, radius * 2), rgb, 1);
}

void paint_triangle(Graphics *graphics, const D2D1_POINT_2F points[3], unsigned rgb)
{
    ID2D1PathGeometry *shape = NULL;
    ID2D1GeometrySink *sink = NULL;
    if (SUCCEEDED(ID2D1Factory_CreatePathGeometry(graphics->factory, &shape)) &&
        SUCCEEDED(ID2D1PathGeometry_Open(shape, &sink))) {
        ID2D1GeometrySink_BeginFigure(sink, points[0], D2D1_FIGURE_BEGIN_FILLED);
        ID2D1GeometrySink_AddLines(sink, points + 1, 2);
        ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_CLOSED);
        if (SUCCEEDED(ID2D1GeometrySink_Close(sink)))
            ID2D1RenderTarget_FillGeometry(graphics->target, (ID2D1Geometry *)shape, brush(graphics, rgb, 1), NULL);
        ID2D1GeometrySink_Release(sink);
    }
    if (shape) ID2D1PathGeometry_Release(shape);
}

void paint_rounded(Graphics *graphics, Rect rect, float radius, unsigned fill, unsigned border, float stroke)
{
    D2D1_ROUNDED_RECT shape = { rect, radius, radius };
    ID2D1RenderTarget_FillRoundedRectangle(graphics->target, &shape, brush(graphics, fill, 1));
    if (stroke > 0) ID2D1RenderTarget_DrawRoundedRectangle(graphics->target, &shape, brush(graphics, border, 1), stroke, NULL);
}

void paint_ellipse(Graphics *graphics, Rect rect, unsigned rgb, float opacity)
{
    float x = (rect.right - rect.left) / 2;
    float y = (rect.bottom - rect.top) / 2;
    D2D1_ELLIPSE ellipse = { { rect.left + x, rect.top + y }, x, y };
    ID2D1RenderTarget_FillEllipse(graphics->target, &ellipse, brush(graphics, rgb, opacity));
}

void paint_gradient(Graphics *graphics, Rect rect, unsigned first, unsigned last, bool vertical, float end_alpha)
{
    const D2D1_GRADIENT_STOP stops[] = {{0, color(first, 1)}, {1, color(last, end_alpha)}};
    ID2D1GradientStopCollection *collection = NULL;
    /* MinGW's helper omits the gamma and extend-mode arguments in its C macro. */
    if (FAILED(graphics->target->lpVtbl->CreateGradientStopCollection(graphics->target, stops, ARRAYSIZE(stops),
                    D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &collection))) return;
    D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES points = {{rect.left, rect.top}, {vertical ? rect.left : rect.right, rect.bottom}};
    ID2D1LinearGradientBrush *gradient = NULL;
    if (SUCCEEDED(ID2D1RenderTarget_CreateLinearGradientBrush(graphics->target, &points, NULL, collection, &gradient))) {
        ID2D1RenderTarget_FillRectangle(graphics->target, &rect, (ID2D1Brush *)gradient);
        ID2D1LinearGradientBrush_Release(gradient);
    }
    ID2D1GradientStopCollection_Release(collection);
}

static IDWriteTextFormat *font_for(Graphics *graphics, unsigned size, bool bold)
{
    static const unsigned sizes[] = {12, 13, 14, 16, 18, 22, 28};
    size_t index = 0;
    while (index + 1 < ARRAYSIZE(sizes) && sizes[index] != size) ++index;
    IDWriteTextFormat **font = &graphics->fonts[index][bold];
    if (!*font && SUCCEEDED(IDWriteFactory_CreateTextFormat(graphics->write, L"Microsoft YaHei UI", NULL,
                            bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                            DWRITE_FONT_STRETCH_NORMAL, (FLOAT)sizes[index], L"zh-CN", font))) {
        IDWriteInlineObject *ellipsis = NULL;
        if (SUCCEEDED(IDWriteFactory_CreateEllipsisTrimmingSign(graphics->write, *font, &ellipsis))) {
            DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            IDWriteTextFormat_SetTrimming(*font, &trimming, ellipsis);
            IDWriteInlineObject_Release(ellipsis);
        }
    }
    return *font;
}

void paint_text(Graphics *graphics, Rect rect, const wchar_t *text, unsigned rgb, unsigned size, unsigned style)
{
    if (!text || !*text || rect.right <= rect.left || rect.bottom <= rect.top) return;
    IDWriteTextFormat *font = font_for(graphics, size, (style & TEXT_BOLD) != 0);
    if (!font) return;
    IDWriteTextFormat_SetTextAlignment(font, style & TEXT_CENTER ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
    IDWriteTextFormat_SetParagraphAlignment(font, style & TEXT_TOP ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    IDWriteTextFormat_SetWordWrapping(font, style & TEXT_WRAP ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    ID2D1RenderTarget_DrawText(graphics->target, text, (UINT32)wcslen(text), font, &rect, brush(graphics, rgb, 1),
                              D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
}

static BYTE *embedded_cover(const wchar_t *directory, const wchar_t *anime_id, DWORD *size)
{
    wchar_t path[PORTABLE_PATH_LENGTH];
    int length = swprintf(path, ARRAYSIZE(path), L"%ls\\anidesk.db", directory);
    if (length <= 0 || length >= (int)ARRAYSIZE(path)) return NULL;
    sqlite3 *db = storage_read(path);
    sqlite3_stmt *row = NULL;
    BYTE *bytes = NULL;
    if (db && sqlite3_prepare_v2(db, "SELECT cover_data FROM anime WHERE id=?1", -1, &row, NULL) == SQLITE_OK &&
        sqlite3_bind_text16(row, 1, anime_id, -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(row) == SQLITE_ROW &&
        sqlite3_column_bytes(row, 0) <= 40 * 1024 * 1024) {
        const char *encoded = (const char *)sqlite3_column_text(row, 0);
        const char *comma = encoded && strncmp(encoded, "data:image/", 11) == 0 ? strchr(encoded, ',') : NULL;
        if (comma && CryptStringToBinaryA(comma + 1, 0, CRYPT_STRING_BASE64, NULL, size, NULL, NULL) && *size) {
            bytes = malloc(*size);
            if (bytes && !CryptStringToBinaryA(comma + 1, 0, CRYPT_STRING_BASE64, bytes, size, NULL, NULL)) {
                free(bytes);
                bytes = NULL;
            }
        }
    }
    sqlite3_finalize(row);
    sqlite3_close(db);
    return bytes;
}

static void decode_cover(Graphics *graphics, CoverImage *image)
{
    IWICStream *stream = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapScaler *scaler = NULL;
    IWICFormatConverter *converter = NULL;
    HRESULT status;
    BYTE *decoded = NULL;
    if (image->resource) {
        HMODULE module = GetModuleHandleW(NULL);
        HRSRC found = FindResourceW(module, MAKEINTRESOURCEW(image->resource), RT_RCDATA);
        HGLOBAL loaded = found ? LoadResource(module, found) : NULL;
        BYTE *data = loaded ? LockResource(loaded) : NULL;
        if (!data) return;
        status = IWICImagingFactory_CreateStream(graphics->wic, &stream);
        if (SUCCEEDED(status)) status = IWICStream_InitializeFromMemory(stream, data, SizeofResource(module, found));
        if (SUCCEEDED(status)) status = IWICImagingFactory_CreateDecoderFromStream(graphics->wic, (IStream *)stream,
                                                            NULL, WICDecodeMetadataCacheOnDemand, &decoder);
    } else if (image->embedded) {
        DWORD size = 0;
        decoded = embedded_cover(graphics->data_directory, image->file, &size);
        if (!decoded) return;
        status = IWICImagingFactory_CreateStream(graphics->wic, &stream);
        if (SUCCEEDED(status)) status = IWICStream_InitializeFromMemory(stream, decoded, size);
        if (SUCCEEDED(status)) status = IWICImagingFactory_CreateDecoderFromStream(graphics->wic, (IStream *)stream,
                                                            NULL, WICDecodeMetadataCacheOnDemand, &decoder);
    } else {
        size_t length = wcslen(graphics->data_directory) + wcslen(image->file) + 10;
        wchar_t *file = malloc(length * sizeof *file);
        if (!file) return;
        swprintf(file, length, L"%ls\\covers\\%ls", graphics->data_directory, image->file);
        status = IWICImagingFactory_CreateDecoderFromFilename(graphics->wic, file, NULL, GENERIC_READ,
                                                              WICDecodeMetadataCacheOnDemand, &decoder);
        free(file);
    }
    if (SUCCEEDED(status)) status = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    if (SUCCEEDED(status)) status = IWICBitmapFrameDecode_GetSize(frame, &image->width, &image->height);
    if (SUCCEEDED(status) && image->width && image->height) {
        IWICBitmapSource *source = (IWICBitmapSource *)frame;
        unsigned limit = image->resource ? 1536 : 896;
        unsigned longest = image->width > image->height ? image->width : image->height;
        if (longest > limit && SUCCEEDED(IWICImagingFactory_CreateBitmapScaler(graphics->wic, &scaler))) {
            unsigned width = (unsigned)((uint64_t)image->width * limit / longest);
            unsigned height = (unsigned)((uint64_t)image->height * limit / longest);
            if (SUCCEEDED(IWICBitmapScaler_Initialize(scaler, source, width ? width : 1, height ? height : 1,
                                                     WICBitmapInterpolationModeFant))) {
                source = (IWICBitmapSource *)scaler;
                image->width = width ? width : 1;
                image->height = height ? height : 1;
            }
        }
        status = IWICImagingFactory_CreateFormatConverter(graphics->wic, &converter);
        if (SUCCEEDED(status)) status = IWICFormatConverter_Initialize(converter, source,
            &GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom);
        if (SUCCEEDED(status)) {
            D2D1_BITMAP_PROPERTIES properties = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96};
            ID2D1RenderTarget_CreateBitmapFromWicBitmap(graphics->target, (IWICBitmapSource *)converter, &properties, &image->bitmap);
        }
    }
    if (converter) IWICFormatConverter_Release(converter);
    if (scaler) IWICBitmapScaler_Release(scaler);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (stream) IWICStream_Release(stream);
    free(decoded);
}

static CoverImage *image_for(Graphics *graphics, const wchar_t *cache_key, unsigned resource, bool embedded)
{
    if (!resource && (!cache_key || !*cache_key || !graphics->data_directory)) return NULL;
    for (size_t index = 0; index < ARRAYSIZE(graphics->images); ++index) {
        CoverImage *image = &graphics->images[index];
        if (resource && image->resource == resource) return image;
        if (!resource && image->file && image->embedded == embedded && wcscmp(cache_key, image->file) == 0) return image;
    }
    CoverImage *image = &graphics->images[graphics->replace_image++ % ARRAYSIZE(graphics->images)];
    release_image(image);
    image->resource = resource;
    image->embedded = embedded;
    image->file = !resource ? _wcsdup(cache_key) : NULL;
    if (resource || image->file) decode_cover(graphics, image);
    return image;
}

static bool paint_cover_image(Graphics *graphics, Rect rect, const wchar_t *cache_key, unsigned resource, float radius,
                              float position, bool embedded)
{
    CoverImage *image = image_for(graphics, cache_key, resource, embedded);
    if (!image || !image->bitmap) return false;
    float scale_x = (rect.right - rect.left) / (float)image->width;
    float scale_y = (rect.bottom - rect.top) / (float)image->height;
    float scale = scale_x > scale_y ? scale_x : scale_y;
    float width = (rect.right - rect.left) / scale;
    float height = (rect.bottom - rect.top) / scale;
    Rect source = box(((float)image->width - width) / 2, ((float)image->height - height) * position, width, height);

    ID2D1RoundedRectangleGeometry *mask = NULL;
    D2D1_ROUNDED_RECT shape = {rect, radius, radius};
    if (radius > 0 && SUCCEEDED(ID2D1Factory_CreateRoundedRectangleGeometry(graphics->factory, &shape, &mask))) {
        D2D1_LAYER_PARAMETERS layer = { .contentBounds = rect, .geometricMask = (ID2D1Geometry *)mask,
            .maskTransform = { ._11 = 1, ._22 = 1 }, .opacity = 1 };
        ID2D1RenderTarget_PushLayer(graphics->target, &layer, NULL);
    }
    ID2D1RenderTarget_DrawBitmap(graphics->target, image->bitmap, &rect, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
    if (mask) {
        ID2D1RenderTarget_PopLayer(graphics->target);
        ID2D1RoundedRectangleGeometry_Release(mask);
    }
    return true;
}

bool paint_picture(Graphics *graphics, Rect rect, const wchar_t *cache_key, unsigned resource, float radius, float position)
{
    return paint_cover_image(graphics, rect, cache_key, resource, radius, position, false);
}

bool paint_embedded_picture(Graphics *graphics, Rect rect, const wchar_t *anime_id, float radius)
{
    return paint_cover_image(graphics, rect, anime_id, 0, radius, .5f, true);
}

void paint_clip(Graphics *graphics, Rect rect)
{
    ID2D1RenderTarget_PushAxisAlignedClip(graphics->target, &rect, D2D1_ANTIALIAS_MODE_ALIASED);
}

void paint_unclip(Graphics *graphics)
{
    ID2D1RenderTarget_PopAxisAlignedClip(graphics->target);
}
