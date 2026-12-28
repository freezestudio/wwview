#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "font.h"
#include "../core/utf8_path.h"

typedef struct {
    uint32_t codepoint;
    bool     has_bitmap;
    float    u0, v0, u1, v1;
    int      xoff, yoff;
    float    advance;
} ww_glyph;

static const char *const k_system_font_paths[] = {
    "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
    "/System/Library/Fonts/Hiragino Sans GB.ttc",
    "/System/Library/Fonts/STHeiti Light.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
    "C:/Windows/Fonts/msyh.ttc",
    "C:/Windows/Fonts/simhei.ttf",
    NULL,
};

struct ww_font {
    SDL_Renderer  *renderer;
    unsigned char *data;
    stbtt_fontinfo info;
    float          scale;
    float          ascent;
    float          descent;
    float          line_gap;
    float          pixel_size;

    SDL_Texture   *atlas;
    int            atlas_width;
    int            atlas_height;
    ww_glyph      *glyphs;
    size_t         glyph_count;
    size_t         glyph_capacity;
};

static unsigned char *read_file(const char *path, size_t *out_size)
{
    FILE *file = ww_fopen_utf8(path, "rb");
    if (!file) return NULL;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    long size = ftell(file);
    if (size <= 0) {
        fclose(file);
        return NULL;
    }
    rewind(file);
    unsigned char *data = malloc((size_t)size);
    if (!data) {
        fclose(file);
        return NULL;
    }
    if (fread(data, 1, (size_t)size, file) != (size_t)size) {
        free(data);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *out_size = (size_t)size;
    return data;
}

static uint32_t utf8_next(const char **text)
{
    const unsigned char *p = (const unsigned char *)*text;
    if (*p == 0) return 0;

    uint32_t codepoint = 0;
    int extra = 0;
    if (*p < 0x80) {
        codepoint = *p;
        extra = 0;
    } else if ((*p & 0xE0) == 0xC0) {
        codepoint = *p & 0x1F;
        extra = 1;
    } else if ((*p & 0xF0) == 0xE0) {
        codepoint = *p & 0x0F;
        extra = 2;
    } else if ((*p & 0xF8) == 0xF0) {
        codepoint = *p & 0x07;
        extra = 3;
    } else {
        *text = (const char *)(p + 1);
        return 0xFFFD;
    }
    ++p;
    for (int i = 0; i < extra; ++i) {
        if ((*p & 0xC0) != 0x80) {
            *text = (const char *)p;
            return 0xFFFD;
        }
        codepoint = (codepoint << 6) | (*p & 0x3F);
        ++p;
    }
    *text = (const char *)p;
    return codepoint;
}

#define WW_FONT_MAX_GLYPHS 4096
#define WW_FONT_MAX_ATLAS_DIMENSION 4096

static bool add_codepoint(uint32_t **codepoints, size_t *count,
                          size_t *capacity, uint32_t codepoint)
{
    if (codepoint == 0) return true;
    if (*count >= WW_FONT_MAX_GLYPHS) return true;
    for (size_t i = 0; i < *count; ++i) {
        if ((*codepoints)[i] == codepoint) return true;
    }
    if (*count == *capacity) {
        size_t next = *capacity ? *capacity * 2 : 256;
        uint32_t *resized = realloc(*codepoints, next * sizeof(uint32_t));
        if (!resized) return false;
        *codepoints = resized;
        *capacity = next;
    }
    (*codepoints)[(*count)++] = codepoint;
    return true;
}

static ww_font *font_create_path(SDL_Renderer *renderer, const char *path,
                                 float pixel_size)
{
    size_t data_size = 0;
    unsigned char *data = read_file(path, &data_size);
    if (!data) return NULL;

    ww_font *font = calloc(1, sizeof(*font));
    if (!font) {
        free(data);
        return NULL;
    }
    font->renderer = renderer;
    font->data = data;
    font->pixel_size = pixel_size;

    int offset = stbtt_GetFontOffsetForIndex(data, 0);
    if (offset < 0 || !stbtt_InitFont(&font->info, data, offset)) {
        free(data);
        free(font);
        return NULL;
    }

    font->scale = stbtt_ScaleForPixelHeight(&font->info, pixel_size);
    int ascent = 0;
    int descent = 0;
    int line_gap = 0;
    stbtt_GetFontVMetrics(&font->info, &ascent, &descent, &line_gap);
    font->ascent = ascent * font->scale;
    font->descent = descent * font->scale;
    font->line_gap = line_gap * font->scale;

    if (!ww_font_rebuild(font, NULL, 0)) {
        ww_font_destroy(font);
        return NULL;
    }
    return font;
}

ww_font *ww_font_create_default(SDL_Renderer *renderer, float pixel_size)
{
    for (size_t i = 0; k_system_font_paths[i]; ++i) {
        ww_font *font =
            font_create_path(renderer, k_system_font_paths[i], pixel_size);
        if (font) return font;
    }
    return NULL;
}

const char *ww_font_default_path(void)
{
    for (size_t i = 0; k_system_font_paths[i]; ++i) {
        FILE *file = ww_fopen_utf8(k_system_font_paths[i], "rb");
        if (!file) continue;
        fclose(file);
        return k_system_font_paths[i];
    }
    return NULL;
}

void ww_font_destroy(ww_font *font)
{
    if (!font) return;
    SDL_DestroyTexture(font->atlas);
    free(font->glyphs);
    free(font->data);
    free(font);
}

static ww_glyph *find_glyph(const ww_font *font, uint32_t codepoint)
{
    for (size_t i = 0; i < font->glyph_count; ++i) {
        if (font->glyphs[i].codepoint == codepoint) return &font->glyphs[i];
    }
    return NULL;
}

bool ww_font_rebuild(ww_font *font, const char *const *labels,
                     size_t label_count)
{
    if (!font) return false;

    uint32_t *codepoints = NULL;
    size_t count = 0;
    size_t capacity = 0;

    for (uint32_t codepoint = 32; codepoint <= 126; ++codepoint) {
        if (!add_codepoint(&codepoints, &count, &capacity, codepoint)) {
            free(codepoints);
            return false;
        }
    }
    if (!add_codepoint(&codepoints, &count, &capacity, 0xFFFD)) {
        free(codepoints);
        return false;
    }

    for (size_t i = 0; i < label_count; ++i) {
        const char *text = labels[i];
        if (!text) continue;
        while (*text) {
            uint32_t codepoint = utf8_next(&text);
            if (codepoint == 0) break;
            if (!add_codepoint(&codepoints, &count, &capacity, codepoint)) {
                free(codepoints);
                return false;
            }
        }
    }

    int pixel = (int)ceilf(font->pixel_size);
    if (pixel <= 0) pixel = 1;
    int cell = pixel + 8;
    int columns = 32;
    if (cell > WW_FONT_MAX_ATLAS_DIMENSION / columns) {
        free(codepoints);
        return false;
    }
    int max_rows = WW_FONT_MAX_ATLAS_DIMENSION / cell;
    int rows = (int)((count + (size_t)columns - 1) / (size_t)columns);
    if (rows > max_rows) rows = max_rows;
    size_t max_glyphs = (size_t)columns * (size_t)rows;
    if (count > max_glyphs) count = max_glyphs;
    int atlas_width = columns * cell;
    int atlas_height = rows * cell;
    uint32_t *pixels =
        calloc((size_t)atlas_width * (size_t)atlas_height, sizeof(uint32_t));
    if (!pixels) {
        free(codepoints);
        return false;
    }

    ww_glyph *glyphs = calloc(count, sizeof(ww_glyph));
    if (!glyphs) {
        free(pixels);
        free(codepoints);
        return false;
    }

    for (size_t i = 0; i < count; ++i) {
        uint32_t codepoint = codepoints[i];
        ww_glyph *glyph = &glyphs[i];
        glyph->codepoint = codepoint;

        int advance = 0;
        int bearing = 0;
        stbtt_GetCodepointHMetrics(&font->info, (int)codepoint, &advance,
                                   &bearing);
        glyph->advance = advance * font->scale;

        int bitmap_width = 0;
        int bitmap_height = 0;
        int xoff = 0;
        int yoff = 0;
        unsigned char *bitmap = stbtt_GetCodepointBitmap(
            &font->info, 0, font->scale, (int)codepoint, &bitmap_width,
            &bitmap_height, &xoff, &yoff);
        if (!bitmap || bitmap_width <= 0 || bitmap_height <= 0 ||
            bitmap_width > cell - 4 || bitmap_height > cell - 4) {
            stbtt_FreeBitmap(bitmap, NULL);
            continue;
        }

        int cell_x = (int)(i % (size_t)columns) * cell + 2;
        int cell_y = (int)(i / (size_t)columns) * cell + 2;
        for (int row = 0; row < bitmap_height; ++row) {
            for (int column = 0; column < bitmap_width; ++column) {
                uint8_t alpha = bitmap[row * bitmap_width + column];
                if (alpha == 0) continue;
                pixels[(size_t)(cell_y + row) * atlas_width + cell_x + column] =
                    ((uint32_t)alpha << 24) | 0x00FFFFFFu;
            }
        }

        glyph->has_bitmap = true;
        glyph->u0 = (float)cell_x / (float)atlas_width;
        glyph->v0 = (float)cell_y / (float)atlas_height;
        glyph->u1 = (float)(cell_x + bitmap_width) / (float)atlas_width;
        glyph->v1 = (float)(cell_y + bitmap_height) / (float)atlas_height;
        glyph->xoff = xoff;
        glyph->yoff = yoff;
        stbtt_FreeBitmap(bitmap, NULL);
    }

    SDL_Texture *atlas = SDL_CreateTexture(
        font->renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC,
        atlas_width, atlas_height);
    if (!atlas) {
        free(glyphs);
        free(pixels);
        free(codepoints);
        return false;
    }
    SDL_UpdateTexture(atlas, NULL, pixels, atlas_width * (int)sizeof(uint32_t));
    SDL_SetTextureBlendMode(atlas, SDL_BLENDMODE_BLEND);

    SDL_DestroyTexture(font->atlas);
    font->atlas = atlas;
    font->atlas_width = atlas_width;
    font->atlas_height = atlas_height;
    free(font->glyphs);
    font->glyphs = glyphs;
    font->glyph_count = count;
    font->glyph_capacity = count;

    free(pixels);
    free(codepoints);
    return true;
}

bool ww_font_can_render(const ww_font *font, const char *text)
{
    if (!font || !text) return false;
    while (*text) {
        uint32_t codepoint = utf8_next(&text);
        if (codepoint == 0) break;
        if (codepoint == ' ') continue;
        ww_glyph *glyph = find_glyph(font, codepoint);
        if (!glyph || !glyph->has_bitmap) return false;
    }
    return true;
}

void ww_font_draw(const ww_font *font, const char *text, float x, float y,
                  SDL_Color color)
{
    if (!font || !font->atlas || !text) return;

    SDL_Renderer *renderer = font->renderer;
    if (!renderer) return;

    float pen_x = x;
    float pen_y = y + font->ascent;
    SDL_SetTextureColorMod(font->atlas, color.r, color.g, color.b);
    SDL_SetTextureAlphaMod(font->atlas, color.a);

    while (*text) {
        uint32_t codepoint = utf8_next(&text);
        if (codepoint == 0) break;
        ww_glyph *glyph = find_glyph(font, codepoint);
        if (!glyph) glyph = find_glyph(font, 0xFFFD);
        if (!glyph) continue;

        if (glyph->has_bitmap) {
            SDL_FRect source = {
                glyph->u0 * (float)font->atlas_width,
                glyph->v0 * (float)font->atlas_height,
                (glyph->u1 - glyph->u0) * (float)font->atlas_width,
                (glyph->v1 - glyph->v0) * (float)font->atlas_height,
            };
            SDL_FRect destination = {
                pen_x + glyph->xoff,
                pen_y + glyph->yoff,
                source.w,
                source.h,
            };
            SDL_RenderTexture(renderer, font->atlas, &source, &destination);
        }
        pen_x += glyph->advance;
    }
}

float ww_font_height(const ww_font *font)
{
    if (!font) return 0.0f;
    return (font->ascent - font->descent + font->line_gap);
}

float ww_font_text_width(const ww_font *font, const char *text)
{
    if (!font || !text) return 0.0f;
    float width = 0.0f;
    while (*text) {
        uint32_t codepoint = utf8_next(&text);
        if (codepoint == 0) break;
        ww_glyph *glyph = find_glyph(font, codepoint);
        if (!glyph) glyph = find_glyph(font, 0xFFFD);
        if (glyph) width += glyph->advance;
    }
    return width;
}
