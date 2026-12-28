#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "app.h"
#include "file_dialog.h"
#include "font.h"

#define NK_INCLUDE_FIXED_TYPES
#define NK_INCLUDE_STANDARD_IO
#define NK_INCLUDE_STANDARD_VARARGS
#define NK_INCLUDE_DEFAULT_ALLOCATOR
#define NK_INCLUDE_VERTEX_BUFFER_OUTPUT
#define NK_INCLUDE_FONT_BAKING
#define NK_INCLUDE_DEFAULT_FONT
#define NK_IMPLEMENTATION
#include "nuklear.h"

#include "nuklear_ui.h"

struct nk_sdl_vertex {
    float  position[2];
    float  uv[2];
    nk_byte color[4];
};

enum {
    WW_UI_FONT_HEIGHT = 15,
    WW_UI_PANEL_CONTROL = 0,
    WW_UI_PANEL_IMAGES,
    WW_UI_PANEL_HISTOGRAM,
    WW_UI_PANEL_COUNT
};

typedef struct {
    SDL_FRect rect;
    float     saved_x;
    float     saved_y;
    bool      placed;
} ww_ui_panel;

static struct nk_context ctx;
static struct nk_font_atlas atlas;
static struct nk_font *default_font;
static struct nk_buffer commands;
static struct nk_draw_null_texture null_texture;
static SDL_Window *ui_window;
static SDL_Renderer *ui_renderer;
static SDL_Texture *font_texture;
static bool initialized;

static float ui_scale = 1.0f;
static float layout_scale = 1.0f;
static ww_ui_panel panels[WW_UI_PANEL_COUNT];
static int dragged_panel = -1;
static float drag_offset_x;
static float drag_offset_y;
static bool layout_dirty;
static bool modal_active;

/* 合并到 Nuklear 字体图集里的 CJK 码点区间（静态，供 atlas 配置引用）。 */
static nk_rune *font_cjk_ranges;
static uint32_t font_text_revision;
static bool font_rebuild_pending = true;

/* 图像列表：当前项变化时滚动到可见位置。 */
static size_t images_seen_index = (size_t)-1;
static uint32_t images_seen_revision;

static float window_display_scale(SDL_Window *window)
{
    float scale = SDL_GetWindowDisplayScale(window);
    if (!(scale > 0.0f)) scale = SDL_GetWindowPixelDensity(window);
    if (!(scale > 0.0f)) scale = 1.0f;
    if (scale < 1.0f) scale = 1.0f;
    return scale;
}

static void window_to_render(float window_x, float window_y, float *render_x,
                             float *render_y)
{
    float x = 0.0f;
    float y = 0.0f;
    if (ui_renderer &&
        SDL_RenderCoordinatesFromWindow(ui_renderer, window_x, window_y, &x,
                                        &y)) {
        *render_x = x;
        *render_y = y;
    } else {
        *render_x = window_x;
        *render_y = window_y;
    }
}

static bool point_in_rect(const SDL_FRect *rect, float x, float y)
{
    return x >= rect->x && y >= rect->y && x <= rect->x + rect->w &&
           y <= rect->y + rect->h;
}

static float label_row_height(void)
{
    return ctx.style.font->height + 4.0f * ui_scale;
}

static float button_row_height(void)
{
    return ctx.style.font->height + 12.0f * ui_scale;
}

static bool ascii_text(const char *text)
{
    if (!text) return false;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (*p >= 0x80) return false;
    }
    return text[0] != 0;
}

/* ------------------------------------------------------------------ */
/* Nuklear 字体图集（ASCII + 当前图像/标注实际用到的 CJK 码点）        */
/* ------------------------------------------------------------------ */

static uint32_t decode_utf8(const char **cursor)
{
    const unsigned char *p = (const unsigned char *)*cursor;
    if (*p == 0) return 0;
    uint32_t codepoint = 0;
    int extra = 0;
    if (*p < 0x80) {
        codepoint = *p;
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
        *cursor = (const char *)(p + 1);
        return 0xFFFD;
    }
    ++p;
    for (int i = 0; i < extra; ++i) {
        if ((*p & 0xC0) != 0x80) {
            *cursor = (const char *)p;
            return 0xFFFD;
        }
        codepoint = (codepoint << 6) | (*p & 0x3F);
        ++p;
    }
    *cursor = (const char *)p;
    return codepoint;
}

typedef struct {
    uint32_t *items;
    size_t    count;
    size_t    capacity;
} codepoint_list;

#define WW_UI_FONT_MAX_CODEPOINTS 2048

static bool codepoint_append(codepoint_list *list, uint32_t codepoint)
{
    if (codepoint < 0x80 || codepoint == 0xFFFD) return true;
    if (list->count >= WW_UI_FONT_MAX_CODEPOINTS) return true;
    for (size_t i = 0; i < list->count; ++i) {
        if (list->items[i] == codepoint) return true;
    }
    if (list->count == list->capacity) {
        size_t capacity = list->capacity ? list->capacity * 2 : 64;
        uint32_t *items = realloc(list->items, capacity * sizeof(uint32_t));
        if (!items) return false;
        list->items = items;
        list->capacity = capacity;
    }
    list->items[list->count++] = codepoint;
    return true;
}

static bool collect_text_codepoints(codepoint_list *list, const char *text)
{
    if (!text) return true;
    while (*text) {
        uint32_t codepoint = decode_utf8(&text);
        if (codepoint == 0) break;
        if (!codepoint_append(list, codepoint)) return false;
    }
    return true;
}

static int compare_codepoints(const void *left, const void *right)
{
    uint32_t a = *(const uint32_t *)left;
    uint32_t b = *(const uint32_t *)right;
    if (a < b) return -1;
    if (a > b) return 1;
    return 0;
}

static nk_rune *make_cjk_ranges(const uint32_t *codepoints, size_t count)
{
    if (count == 0) return NULL;
    nk_rune *ranges = malloc((2 * count + 2) * sizeof(nk_rune));
    if (!ranges) return NULL;
    size_t used = 0;
    for (size_t i = 0; i < count;) {
        uint32_t start = codepoints[i];
        uint32_t end = start;
        while (i + 1 < count && codepoints[i + 1] == end + 1) {
            ++i;
            end = codepoints[i];
        }
        ranges[used++] = (nk_rune)start;
        ranges[used++] = (nk_rune)end;
        ++i;
    }
    ranges[used++] = 0;
    ranges[used++] = 0;
    return ranges;
}

static void apply_style_scale(void)
{
    float scale = ui_scale;
    ctx.style.window.padding = nk_vec2(8.0f * scale, 8.0f * scale);
    ctx.style.window.spacing = nk_vec2(4.0f * scale, 4.0f * scale);
    ctx.style.window.scrollbar_size = nk_vec2(10.0f * scale, 10.0f * scale);
    ctx.style.window.header.padding = nk_vec2(8.0f * scale, 4.0f * scale);
    ctx.style.window.header.label_padding = nk_vec2(2.0f * scale, 2.0f * scale);
    ctx.style.window.header.spacing = nk_vec2(4.0f * scale, 4.0f * scale);
    ctx.style.window.group_padding = nk_vec2(4.0f * scale, 4.0f * scale);
    ctx.style.window.min_row_height_padding = 2.0f * scale;
    ctx.style.window.rounding = 3.0f * scale;

    ctx.style.button.padding = nk_vec2(6.0f * scale, 3.0f * scale);
    ctx.style.button.rounding = 2.0f * scale;
    ctx.style.checkbox.padding = nk_vec2(4.0f * scale, 4.0f * scale);
    ctx.style.checkbox.spacing = 4.0f * scale;
    ctx.style.slider.padding = nk_vec2(2.0f * scale, 2.0f * scale);
    ctx.style.slider.bar_height = 4.0f * scale;
    ctx.style.slider.cursor_size = nk_vec2(14.0f * scale, 14.0f * scale);
    ctx.style.selectable.padding = nk_vec2(4.0f * scale, 2.0f * scale);
    ctx.style.selectable.rounding = 2.0f * scale;
    ctx.style.scrollv.padding = nk_vec2(1.0f * scale, 1.0f * scale);
    ctx.style.scrollh.padding = nk_vec2(1.0f * scale, 1.0f * scale);
    ctx.style.text.padding = nk_vec2(2.0f * scale, 2.0f * scale);
}

/* 在独立图集里完成烘焙，成功后再替换旧图集；失败时保留旧字体。 */
static bool rebuild_ui_fonts(const ww_app_state *state, float scale)
{
    codepoint_list codepoints = {0};
    if (state) {
        for (uint32_t i = 0; i < state->annotations.count; ++i) {
            if (!collect_text_codepoints(
                    &codepoints, state->annotations.shapes[i].label)) {
                free(codepoints.items);
                return false;
            }
        }
        char display[512];
        ww_app_display_name(state, display, sizeof(display));
        if (!collect_text_codepoints(&codepoints, display)) {
            free(codepoints.items);
            return false;
        }
        for (size_t i = 0; i < state->file_count; ++i) {
            if (!collect_text_codepoints(&codepoints,
                                         ww_app_file_label(state, i))) {
                free(codepoints.items);
                return false;
            }
        }
    }

    if (codepoints.count > 1) {
        qsort(codepoints.items, codepoints.count, sizeof(uint32_t),
              compare_codepoints);
    }
    size_t unique = 0;
    for (size_t i = 0; i < codepoints.count; ++i) {
        if (unique == 0 || codepoints.items[i] != codepoints.items[unique - 1]) {
            codepoints.items[unique++] = codepoints.items[i];
        }
    }
    nk_rune *ranges = make_cjk_ranges(codepoints.items, unique);

    float size = (float)WW_UI_FONT_HEIGHT * scale;
    struct nk_font_atlas next = {0};
    nk_font_atlas_init_default(&next);
    nk_font_atlas_begin(&next);
    struct nk_font *next_font = nk_font_atlas_add_default(&next, size, NULL);
    if (!next_font) {
        nk_font_atlas_clear(&next);
        free(ranges);
        free(codepoints.items);
        return false;
    }

    if (unique > 0 && ranges) {
        const char *path = ww_font_default_path();
        if (path) {
            struct nk_font_config config = nk_font_config(size);
            config.merge_mode = 1;
            config.range = ranges;
            config.oversample_h = 1;
            config.oversample_v = 1;
            config.pixel_snap = 1;
            int font_count = next.font_num;
            /* merge_mode 时 nk_font_atlas_add_from_file 成功也返回 NULL，
             * 用 font_num 是否增加判断是否真正加载了系统字体。 */
            (void)nk_font_atlas_add_from_file(&next, path, size, &config);
            if (next.font_num == font_count) {
                fprintf(stderr,
                        "wwview: could not load CJK font for the UI: %s\n",
                        path);
            }
        }
    }

    int width = 0;
    int height = 0;
    const void *image =
        nk_font_atlas_bake(&next, &width, &height, NK_FONT_ATLAS_RGBA32);
    if (!image || width <= 0 || height <= 0 ||
        width > 4096 || height > 4096) {
        nk_font_atlas_clear(&next);
        free(ranges);
        free(codepoints.items);
        return false;
    }

    SDL_Texture *next_texture = SDL_CreateTexture(
        ui_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, width,
        height);
    if (!next_texture) {
        nk_font_atlas_clear(&next);
        free(ranges);
        free(codepoints.items);
        return false;
    }
    SDL_UpdateTexture(next_texture, NULL, image, width * 4);
    SDL_SetTextureBlendMode(next_texture, SDL_BLENDMODE_BLEND);

    struct nk_draw_null_texture next_null;
    nk_font_atlas_end(&next, nk_handle_ptr(next_texture), &next_null);

    if (atlas.permanent.alloc) nk_font_atlas_clear(&atlas);
    if (font_texture) SDL_DestroyTexture(font_texture);
    atlas = next;
    default_font = next_font;
    null_texture = next_null;
    font_texture = next_texture;
    free(font_cjk_ranges);
    font_cjk_ranges = ranges;

    nk_style_set_font(&ctx, &default_font->handle);
    apply_style_scale();
    free(codepoints.items);
    return true;
}

/* ------------------------------------------------------------------ */
/* 三个可拖动面板的几何                                                */
/* ------------------------------------------------------------------ */

static void place_panel(ww_ui_panel *panel, float width, float height,
                        float default_x, float default_y, float window_width,
                        float window_height)
{
    if (width > window_width) width = window_width;
    if (height > window_height) height = window_height;
    if (width < 80.0f * ui_scale) width = fminf(80.0f * ui_scale, window_width);
    if (height < 60.0f * ui_scale) height = fminf(60.0f * ui_scale, window_height);

    float x = panel->placed ? panel->saved_x : default_x;
    float y = panel->placed ? panel->saved_y : default_y;
    if (x + width > window_width) x = window_width - width;
    if (y + height > window_height) y = window_height - height;
    if (x < 0.0f) x = 0.0f;
    if (y < 0.0f) y = 0.0f;

    panel->rect = (SDL_FRect){ x, y, width, height };
    if (panel->placed) {
        panel->saved_x = x;
        panel->saved_y = y;
    }
}

static void layout_panels(float window_width, float window_height)
{
    float scale = ui_scale;
    float margin = 12.0f * scale;

    float control_width = fminf(336.0f * scale, window_width - 2 * margin);
    if (control_width < 160.0f * scale) control_width = window_width;
    float control_height = fminf(580.0f * scale, window_height - 2 * margin);
    if (control_height < 80.0f * scale) control_height = window_height;
    place_panel(&panels[WW_UI_PANEL_CONTROL], control_width, control_height,
                window_width - control_width - margin, margin, window_width,
                window_height);

    float images_width = fminf(268.0f * scale, window_width - 2 * margin);
    if (images_width < 140.0f * scale) images_width = window_width;
    float images_height = fminf(390.0f * scale, window_height - 2 * margin);
    if (images_height < 80.0f * scale) images_height = window_height;
    place_panel(&panels[WW_UI_PANEL_IMAGES], images_width, images_height,
                margin, margin, window_width, window_height);

    float histogram_width = fminf(300.0f * scale, window_width - 2 * margin);
    if (histogram_width < 120.0f * scale) histogram_width = window_width;
    float histogram_height = fminf(108.0f * scale, window_height - 2 * margin);
    if (histogram_height < 50.0f * scale) histogram_height = window_height;
    place_panel(&panels[WW_UI_PANEL_HISTOGRAM], histogram_width,
                histogram_height, margin,
                window_height - histogram_height - margin, window_width,
                window_height);
}

static float window_header_height(void)
{
    if (!ctx.style.font) return 24.0f * ui_scale;
    return ctx.style.font->height +
           2.0f * ctx.style.window.header.padding.y +
           2.0f * ctx.style.window.header.label_padding.y +
           2.0f * ctx.style.window.border + 4.0f * ui_scale;
}

/* 直方图面板顶部标题条高度；overlay 画直方图时共用。 */
float ww_ui_histogram_header_height(void)
{
    return 22.0f * ui_scale;
}

bool ww_ui_histogram_bounds(SDL_FRect *out)
{
    if (!initialized || !out) return false;
    *out = panels[WW_UI_PANEL_HISTOGRAM].rect;
    return out->w > 0.0f && out->h > 0.0f;
}

bool ww_ui_histogram_plot_bounds(SDL_FRect *out)
{
    if (!initialized || !out) return false;
    const SDL_FRect *panel = &panels[WW_UI_PANEL_HISTOGRAM].rect;
    if (panel->w <= 0.0f || panel->h <= 0.0f) return false;
    float header = ww_ui_histogram_header_height();
    if (header > panel->h * 0.5f) header = panel->h * 0.5f;
    float inset = 2.0f * ui_scale;
    SDL_FRect plot = {
        panel->x + inset,
        panel->y + header + inset,
        panel->w - 2.0f * inset,
        panel->h - header - 2.0f * inset,
    };
    if (plot.w <= 1.0f || plot.h <= 1.0f) return false;
    *out = plot;
    return true;
}

bool ww_ui_contains(float window_x, float window_y)
{
    if (!initialized) return false;
    float x = 0.0f;
    float y = 0.0f;
    window_to_render(window_x, window_y, &x, &y);
    for (int i = 0; i < WW_UI_PANEL_COUNT; ++i) {
        if (point_in_rect(&panels[i].rect, x, y)) return true;
    }
    return false;
}

/* 返回鼠标所在的“可拖动区域”面板编号；-1 表示没有命中。
 * 三个面板都只允许通过标题栏拖动，直方图主体留作调窗交互。 */
static int panel_drag_target(float x, float y)
{
    float header = window_header_height();
    for (int i = 0; i < WW_UI_PANEL_HISTOGRAM; ++i) {
        if (point_in_rect(&panels[i].rect, x, y) &&
            y <= panels[i].rect.y + header) {
            return i;
        }
    }
    if (point_in_rect(&panels[WW_UI_PANEL_HISTOGRAM].rect, x, y) &&
        y <= panels[WW_UI_PANEL_HISTOGRAM].rect.y +
                 ww_ui_histogram_header_height()) {
        return WW_UI_PANEL_HISTOGRAM;
    }
    return -1;
}

static void reset_panel_position(int index)
{
    if (index < 0 || index >= WW_UI_PANEL_COUNT) return;
    panels[index].placed = false;
    dragged_panel = -1;
    layout_dirty = true;
}

static void begin_panel_drag(float x, float y, Uint8 clicks)
{
    if (modal_active) {
        dragged_panel = -1;
        return;
    }
    int target = panel_drag_target(x, y);
    if (target < 0) {
        dragged_panel = -1;
        return;
    }
    if (clicks >= 2) {
        reset_panel_position(target);
        return;
    }
    dragged_panel = target;
    drag_offset_x = x - panels[target].rect.x;
    drag_offset_y = y - panels[target].rect.y;
}

static void update_panel_drag(float x, float y)
{
    if (dragged_panel < 0) return;
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(ui_window, &width, &height);
    SDL_FRect *rect = &panels[dragged_panel].rect;
    float nx = x - drag_offset_x;
    float ny = y - drag_offset_y;
    if (nx + rect->w > (float)width) nx = (float)width - rect->w;
    if (ny + rect->h > (float)height) ny = (float)height - rect->h;
    if (nx < 0.0f) nx = 0.0f;
    if (ny < 0.0f) ny = 0.0f;
    rect->x = nx;
    rect->y = ny;
    panels[dragged_panel].saved_x = nx;
    panels[dragged_panel].saved_y = ny;
    panels[dragged_panel].placed = true;
    layout_dirty = true;
}

/* ------------------------------------------------------------------ */
/* 公共生命周期                                                        */
/* ------------------------------------------------------------------ */

bool ww_ui_init(SDL_Window *window, SDL_Renderer *renderer)
{
    if (initialized) return true;
    ui_window = window;
    ui_renderer = renderer;
    ui_scale = window_display_scale(window);
    layout_scale = ui_scale;

    if (!nk_init_default(&ctx, NULL)) return false;
    nk_buffer_init_default(&commands);

    if (!rebuild_ui_fonts(NULL, ui_scale)) {
        nk_buffer_free(&commands);
        nk_free(&ctx);
        return false;
    }

    initialized = true;
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    layout_panels((float)width, (float)height);
    font_text_revision = 0;
    font_rebuild_pending = false;
    return true;
}

void ww_ui_shutdown(void)
{
    if (!initialized) return;
    if (atlas.permanent.alloc) nk_font_atlas_clear(&atlas);
    free(font_cjk_ranges);
    font_cjk_ranges = NULL;
    nk_buffer_free(&commands);
    nk_free(&ctx);
    SDL_DestroyTexture(font_texture);
    font_texture = NULL;
    initialized = false;
}

void ww_ui_set_scale(float scale)
{
    if (!(scale > 0.0f)) scale = 1.0f;
    if (scale < 1.0f) scale = 1.0f;
    if (fabsf(scale - ui_scale) < 0.001f) return;
    ui_scale = scale;
    font_rebuild_pending = true;
}

void ww_ui_input_begin(void)
{
    if (initialized) nk_input_begin(&ctx);
}

void ww_ui_input_end(void)
{
    if (initialized) nk_input_end(&ctx);
}

void ww_ui_discard_frame(void)
{
    if (!initialized) return;
    /* 与 ww_ui_render 的收尾一致：清空命令与窗口状态表。 */
    nk_clear(&ctx);
    nk_buffer_clear(&commands);
}

void ww_ui_handle_event(const SDL_Event *event)
{
    if (!initialized || !event) return;

    switch (event->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        int down = event->type == SDL_EVENT_KEY_DOWN;
        switch (event->key.key) {
        case SDLK_LSHIFT:
        case SDLK_RSHIFT: nk_input_key(&ctx, NK_KEY_SHIFT, down); break;
        case SDLK_LCTRL:
        case SDLK_RCTRL: nk_input_key(&ctx, NK_KEY_CTRL, down); break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER: nk_input_key(&ctx, NK_KEY_ENTER, down); break;
        case SDLK_TAB: nk_input_key(&ctx, NK_KEY_TAB, down); break;
        case SDLK_BACKSPACE: nk_input_key(&ctx, NK_KEY_BACKSPACE, down); break;
        case SDLK_DELETE: nk_input_key(&ctx, NK_KEY_DEL, down); break;
        case SDLK_LEFT: nk_input_key(&ctx, NK_KEY_LEFT, down); break;
        case SDLK_RIGHT: nk_input_key(&ctx, NK_KEY_RIGHT, down); break;
        case SDLK_UP: nk_input_key(&ctx, NK_KEY_UP, down); break;
        case SDLK_DOWN: nk_input_key(&ctx, NK_KEY_DOWN, down); break;
        case SDLK_HOME: nk_input_key(&ctx, NK_KEY_TEXT_START, down); break;
        case SDLK_END: nk_input_key(&ctx, NK_KEY_TEXT_END, down); break;
        case SDLK_PAGEUP: nk_input_key(&ctx, NK_KEY_SCROLL_UP, down); break;
        case SDLK_PAGEDOWN: nk_input_key(&ctx, NK_KEY_SCROLL_DOWN, down); break;
        default: break;
        }
        break;
    }

    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        int down = event->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
        float x = 0.0f;
        float y = 0.0f;
        window_to_render(event->button.x, event->button.y, &x, &y);
        switch (event->button.button) {
        case SDL_BUTTON_LEFT:
            nk_input_button(&ctx, NK_BUTTON_LEFT, x, y, down);
            break;
        case SDL_BUTTON_MIDDLE:
            nk_input_button(&ctx, NK_BUTTON_MIDDLE, x, y, down);
            break;
        case SDL_BUTTON_RIGHT:
            nk_input_button(&ctx, NK_BUTTON_RIGHT, x, y, down);
            break;
        default: break;
        }
        if (event->button.button == SDL_BUTTON_LEFT) {
            if (down) {
                begin_panel_drag(x, y, event->button.clicks);
            } else {
                dragged_panel = -1;
            }
        }
        break;
    }

    case SDL_EVENT_MOUSE_MOTION: {
        float x = 0.0f;
        float y = 0.0f;
        window_to_render(event->motion.x, event->motion.y, &x, &y);
        nk_input_motion(&ctx, x, y);
        update_panel_drag(x, y);
        break;
    }

    case SDL_EVENT_MOUSE_WHEEL:
        nk_input_scroll(&ctx, nk_vec2(event->wheel.x, event->wheel.y));
        break;

    case SDL_EVENT_TEXT_INPUT: {
        nk_glyph glyph;
        memset(glyph, 0, sizeof(glyph));
        size_t length = strlen(event->text.text);
        if (length > sizeof(glyph) - 1) length = sizeof(glyph) - 1;
        memcpy(glyph, event->text.text, length);
        nk_input_glyph(&ctx, glyph);
        break;
    }

    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* 面板内容                                                            */
/* ------------------------------------------------------------------ */

static bool build_control_panel(ww_app_state *state)
{
    bool changed = false;
    const SDL_FRect rect = panels[WW_UI_PANEL_CONTROL].rect;
    nk_flags flags = NK_WINDOW_BORDER | NK_WINDOW_TITLE;
    if (modal_active) flags |= NK_WINDOW_ROM;
    if (!nk_begin(&ctx, "wwview", nk_rect(rect.x, rect.y, rect.w, rect.h),
                  flags)) {
        return changed;
    }

    char line[256];
    if (state->path) {
        nk_layout_row_dynamic(&ctx, label_row_height(), 1);
        nk_label(&ctx, ww_app_display_name(state, line, sizeof(line)),
                 NK_TEXT_LEFT);
    }

    nk_layout_row_dynamic(&ctx, button_row_height(), 2);
    if (ww_dialog_busy()) {
        nk_label(&ctx, "file dialog open...", NK_TEXT_LEFT);
    } else {
        if (nk_button_label(&ctx, "Open image...")) {
            if (ww_app_open_file_dialog(state)) changed = true;
        }
        if (nk_button_label(&ctx, "Open folder...")) {
            if (ww_app_open_folder_dialog(state)) changed = true;
        }
    }

    if (state->status[0]) {
        nk_layout_row_dynamic(&ctx, label_row_height(), 1);
        nk_label(&ctx, state->status, NK_TEXT_LEFT);
    }

    if (!state->image) {
        nk_layout_row_dynamic(&ctx, label_row_height(), 1);
        nk_label(&ctx, "No image loaded", NK_TEXT_LEFT);
        nk_label(&ctx, "Open an image or folder, or drop a file here.",
                 NK_TEXT_LEFT);
        if (state->directory && ascii_text(state->directory)) {
            nk_label(&ctx, state->directory, NK_TEXT_LEFT);
        }
        nk_label(&ctx, "Drag title bar to move.", NK_TEXT_LEFT);
        nk_end(&ctx);
        return changed;
    }

    snprintf(line, sizeof(line), "%ux%u  %u-bit", state->image->width,
             state->image->height, state->image->bits_stored);
    nk_layout_row_dynamic(&ctx, label_row_height(), 1);
    nk_label(&ctx, line, NK_TEXT_LEFT);

    const ww_value_scale *scale = &state->image->scale;
    double modality_a = ww_scale_to_modality(scale, state->stats.min_value);
    double modality_b = ww_scale_to_modality(scale, state->stats.max_value);
    double minimum = fmin(modality_a, modality_b);
    double maximum = fmax(modality_a, modality_b);
    double current_level =
        ww_scale_to_modality(scale, state->window_setting.level);
    if (!isfinite(current_level)) current_level = minimum;
    if (current_level < minimum) minimum = current_level;
    if (current_level > maximum) maximum = current_level;
    for (int i = 0;
         i < state->image->window_count && i < WW_MAX_WINDOW_PRESETS; ++i) {
        double center = state->image->window_centers[i];
        if (!isfinite(center)) continue;
        if (center < minimum) minimum = center;
        if (center > maximum) maximum = center;
    }
    if (maximum <= minimum) maximum = minimum + 1.0;

    double maximum_width = ww_scale_width_to_modality(
        scale, ww_image_max_value(state->image->bits_stored));
    double current_width = ww_scale_width_to_modality(
        scale, state->window_setting.width);
    if (isfinite(current_width) && current_width > maximum_width) {
        maximum_width = current_width;
    }
    for (int i = 0;
         i < state->image->window_count && i < WW_MAX_WINDOW_PRESETS; ++i) {
        double width = state->image->window_widths[i];
        if (isfinite(width) && width > maximum_width) {
            maximum_width = width;
        }
    }
    if (maximum_width < 1.0) maximum_width = 1.0;

    nk_layout_row_begin(&ctx, NK_DYNAMIC, button_row_height(), 2);
    nk_layout_row_push(&ctx, 0.28f);
    nk_label(&ctx, "Level", NK_TEXT_LEFT);
    nk_layout_row_push(&ctx, 0.72f);
    float level_minimum = (float)minimum;
    float level_maximum = (float)maximum;
    float level = (float)current_level;
    if (!isfinite(level)) level = level_minimum;
    if (level_minimum > level) level_minimum = level;
    if (level_maximum < level) level_maximum = level;
    if (level_maximum <= level_minimum) level_maximum = level_minimum + 1.0f;
    if (nk_slider_float(&ctx, level_minimum, &level, level_maximum,
                        (level_maximum - level_minimum) / 200.0f + 0.01f)) {
        state->window_setting.level =
            ww_scale_to_storage(scale, (double)level);
        state->interaction.roi_windowed = false;
        state->dicom_window_index = -1;
        ww_app_rebuild_lut(state);
        changed = true;
    }
    nk_layout_row_end(&ctx);

    nk_layout_row_begin(&ctx, NK_DYNAMIC, button_row_height(), 2);
    nk_layout_row_push(&ctx, 0.28f);
    nk_label(&ctx, "Width", NK_TEXT_LEFT);
    nk_layout_row_push(&ctx, 0.72f);
    float window_width = (float)current_width;
    if (!isfinite(window_width) || window_width < 1.0f) {
        window_width = 1.0f;
    }
    float width_maximum = (float)maximum_width;
    if (width_maximum < window_width) width_maximum = window_width;
    if (width_maximum <= 1.0f) width_maximum = 2.0f;
    if (nk_slider_float(&ctx, 1.0f, &window_width, width_maximum,
                        (width_maximum - 1.0f) / 200.0f + 0.01f)) {
        state->window_setting.width =
            ww_scale_width_to_storage(scale, (double)window_width);
        if (state->window_setting.width < 1.0) {
            state->window_setting.width = 1.0;
        }
        state->interaction.roi_windowed = false;
        state->dicom_window_index = -1;
        ww_app_rebuild_lut(state);
        changed = true;
    }
    nk_layout_row_end(&ctx);

    nk_layout_row_dynamic(&ctx, button_row_height(), 3);
    if (nk_button_label(&ctx, "Auto")) {
        ww_app_apply_auto_window(state);
        changed = true;
    }
    if (nk_button_label(&ctx, "Reset")) {
        ww_app_reset_window(state);
        changed = true;
    }
    if (nk_button_label(&ctx, "Fit")) {
        state->fit_to_window = true;
        changed = true;
    }

    nk_layout_row_dynamic(&ctx, button_row_height(), 3);
    for (int i = 0; i < 6; ++i) {
        char preset[8];
        snprintf(preset, sizeof(preset), "%d", i + 1);
        if (nk_button_label(&ctx, preset)) {
            ww_app_apply_preset(state, (size_t)i);
            changed = true;
        }
    }

    if (state->image->window_count > 0) {
        nk_layout_row_dynamic(&ctx, button_row_height(), 1);
        int shown = state->dicom_window_index >= 0
            ? state->dicom_window_index + 1 : 0;
        if (shown > 0) {
            snprintf(line, sizeof(line), "DICOM W/L %d/%d", shown,
                     state->image->window_count);
        } else {
            snprintf(line, sizeof(line), "DICOM W/L (1/%d)",
                     state->image->window_count);
        }
        if (nk_button_label(&ctx, line)) {
            if (ww_app_cycle_dicom_window(state)) changed = true;
        }
    }

    nk_layout_row_dynamic(&ctx, label_row_height(), 2);
    int invert = state->invert ? 1 : 0;
    if (nk_checkbox_label(&ctx, "Invert", &invert)) {
        state->invert = invert != 0;
        ww_app_rebuild_lut(state);
        changed = true;
    }
    int labels = state->show_labels ? 1 : 0;
    if (nk_checkbox_label(&ctx, "Labels", &labels)) {
        state->show_labels = labels != 0;
        changed = true;
    }
    int annotations = state->show_annotations ? 1 : 0;
    if (nk_checkbox_label(&ctx, "Annotations", &annotations)) {
        state->show_annotations = annotations != 0;
        changed = true;
    }
    int edit = state->annotations.edit_mode ? 1 : 0;
    if (nk_checkbox_label(&ctx, "Edit mode", &edit)) {
        state->annotations.edit_mode = edit != 0;
        state->show_annotations = true;
        state->annotation_dragging = false;
        state->annotation_drag_pushed = false;
        state->label_editing = false;
        SDL_StopTextInput(state->window);
        changed = true;
    }

    nk_layout_row_dynamic(&ctx, label_row_height(), 1);
    int linear = state->linear_filter ? 1 : 0;
    if (nk_checkbox_label(&ctx, "Linear filter (L)", &linear)) {
        state->linear_filter = linear != 0;
        changed = true;
    }

    nk_layout_row_dynamic(&ctx, button_row_height(), 2);
    if (nk_button_label(&ctx, "Record ROI")) {
        ww_app_record_roi(state);
        changed = true;
    }
    if (nk_button_label(&ctx, "Export ROI")) {
        ww_app_export_records(state);
        changed = true;
    }
    if (nk_button_label(&ctx, "Import ROI")) {
        ww_app_import_records(state);
        changed = true;
    }
    if (nk_button_label(&ctx, "Clear records")) {
        ww_app_clear_records(state);
        changed = true;
    }

    if (state->image->frames > 1) {
        nk_layout_row_dynamic(&ctx, button_row_height(), 2);
        snprintf(line, sizeof(line), "Prev frame  (%u/%u)",
                 state->frame_index + 1, state->image->frames);
        if (nk_button_label(&ctx, line)) {
            ww_app_switch_frame(state, -1);
            changed = true;
        }
        snprintf(line, sizeof(line), "Next frame  (%u/%u)",
                 state->frame_index + 1, state->image->frames);
        if (nk_button_label(&ctx, line)) {
            ww_app_switch_frame(state, 1);
            changed = true;
        }
    }

    if (state->record_count > 0) {
        float group_height = (label_row_height() + 4.0f * ui_scale) *
                                 (float)state->record_count +
                             8.0f * ui_scale;
        if (group_height > 100.0f * ui_scale) group_height = 100.0f * ui_scale;
        if (group_height < 36.0f * ui_scale) group_height = 36.0f * ui_scale;
        nk_layout_row_dynamic(&ctx, group_height, 1);
        if (nk_group_begin(&ctx, "ROI records", NK_WINDOW_BORDER)) {
            nk_layout_row_dynamic(&ctx, label_row_height(), 1);
            for (size_t i = 0; i < state->record_count; ++i) {
                const ww_roi_record *record = &state->records[i];
                snprintf(line, sizeof(line), "#%u f%u %.0fx%.0f L%.0f W%.0f",
                         record->id, record->frame + 1, record->rect.width,
                         record->rect.height, record->window_modality.level,
                         record->window_modality.width);
                int active = 0;
                if (nk_selectable_label(&ctx, line, NK_TEXT_LEFT, &active)) {
                    if (ww_app_replay_record(state, i)) changed = true;
                }
            }
            nk_group_end(&ctx);
        }
    }

    if (state->annotations.count > 0) {
        float group_height = (label_row_height() + 4.0f * ui_scale) *
                                 (float)state->annotations.count +
                             8.0f * ui_scale;
        if (group_height > 100.0f * ui_scale) group_height = 100.0f * ui_scale;
        if (group_height < 36.0f * ui_scale) group_height = 36.0f * ui_scale;
        nk_layout_row_dynamic(&ctx, group_height, 1);
        if (nk_group_begin(&ctx, "Annotations", NK_WINDOW_BORDER)) {
            nk_layout_row_dynamic(&ctx, label_row_height(), 1);
            for (uint32_t i = 0; i < state->annotations.count; ++i) {
                const ww_shape *shape = &state->annotations.shapes[i];
                snprintf(line, sizeof(line), "%u  %s%s", i + 1,
                         shape->label ? shape->label : "(no label)",
                         shape->visible ? "" : "  [hidden]");
                int active =
                    state->annotations.selected_index == (int32_t)i ? 1 : 0;
                if (nk_selectable_label(&ctx, line, NK_TEXT_LEFT, &active)) {
                    ww_annotation_select(&state->annotations,
                                         active ? (int32_t)i : -1);
                    state->show_annotations = true;
                    changed = true;
                }
            }
            nk_group_end(&ctx);
        }

        nk_layout_row_dynamic(&ctx, button_row_height(), 2);
        if (nk_button_label(&ctx, "Hide/Show")) {
            ww_annotation_toggle_visible(&state->annotations,
                                         state->annotations.selected_index);
            changed = true;
        }
        if (nk_button_label(&ctx, "Delete annot.")) {
            ww_annotation_delete(&state->annotations,
                                 state->annotations.selected_index);
            changed = true;
        }
    }

    if (state->annotations.count > 0 || state->annotations.source_path ||
        state->annotations.dirty) {
        nk_layout_row_dynamic(&ctx, button_row_height(), 2);
        if (nk_button_label(&ctx, "Save annotations")) {
            ww_error error = ww_annotations_save(&state->annotations);
            if (error != WW_OK) {
                snprintf(state->status, sizeof(state->status),
                         "Save failed: %s", ww_error_string(error));
                fprintf(stderr, "annotation save failed: %s\n",
                        ww_error_string(error));
            }
            changed = true;
        }
        if (nk_button_label(&ctx, "Save as...")) {
            if (ww_app_open_save_dialog(state)) changed = true;
        }
    }

    nk_layout_row_dynamic(&ctx, label_row_height(), 1);
    snprintf(line, sizeof(line), "ROI records: %zu   Annotations: %u%s",
             state->record_count, state->annotations.count,
             state->annotations.dirty ? " (dirty)" : "");
    nk_label(&ctx, line, NK_TEXT_LEFT);

    nk_layout_row_dynamic(&ctx, label_row_height(), 1);
    nk_label(&ctx, "Drag title bar to move.", NK_TEXT_LEFT);

    nk_end(&ctx);
    return changed;
}

static bool build_images_panel(ww_app_state *state)
{
    bool changed = false;
    const SDL_FRect rect = panels[WW_UI_PANEL_IMAGES].rect;
    nk_flags flags = NK_WINDOW_BORDER | NK_WINDOW_TITLE;
    if (modal_active) flags |= NK_WINDOW_ROM;
    if (!nk_begin(&ctx, "Images", nk_rect(rect.x, rect.y, rect.w, rect.h),
                  flags)) {
        return changed;
    }

    char line[512];
    if (state->file_count == 0) {
        nk_layout_row_dynamic(&ctx, label_row_height(), 1);
        nk_label(&ctx, "No image list", NK_TEXT_LEFT);
        nk_label(&ctx, "Open a file or folder.", NK_TEXT_LEFT);
        nk_end(&ctx);
        return changed;
    }

    nk_layout_row_dynamic(&ctx, label_row_height(), 1);
    snprintf(line, sizeof(line), "Image %zu / %zu%s", state->file_index + 1,
             state->file_count, state->loading ? "  (loading...)" : "");
    nk_label(&ctx, line, NK_TEXT_LEFT);

    float list_stride =
        button_row_height() + fmaxf(0.0f, ctx.style.window.spacing.y);
    float list_height = list_stride * 6.0f + 12.0f * ui_scale;
    nk_layout_row_dynamic(&ctx, list_height, 1);
    struct nk_list_view view;
    int row_height = (int)button_row_height();
    if (nk_list_view_begin(&ctx, &view, "image_list", NK_WINDOW_BORDER,
                           row_height, (int)state->file_count)) {
        bool scroll_to_current = state->file_index != images_seen_index ||
                                 state->text_revision != images_seen_revision;
        images_seen_index = state->file_index;
        images_seen_revision = state->text_revision;

        int first = view.begin;
        int last = view.end;
        if (last > (int)state->file_count) last = (int)state->file_count;
        if (scroll_to_current) {
            int span = last - first;
            /* list_view 的 count 向上取整，最后一行可能只露出一点，
             * 自动滚动时少算一行，保证选中项完整可见。 */
            if (span > 1) --span;
            if (span < 1) span = 1;
            int target = (int)state->file_index - span / 2;
            if (target < 0) target = 0;
            if (target > (int)state->file_count - span) {
                target = (int)state->file_count - span;
            }
            if (target < 0) target = 0;
            first = target;
            last = target + span;
            if (last > (int)state->file_count) {
                last = (int)state->file_count;
            }
        }

        for (int i = first; i < last; ++i) {
            nk_layout_row_dynamic(&ctx, (float)row_height, 1);
            snprintf(line, sizeof(line), "%d  %s", i + 1,
                     ww_app_file_label(state, (size_t)i));
            int active = (size_t)i == state->file_index ? 1 : 0;
            if (nk_selectable_label(&ctx, line, NK_TEXT_LEFT, &active)) {
                if (ww_app_switch_to_image(state, (size_t)i)) changed = true;
            }
        }
        nk_list_view_end(&view);

        if (scroll_to_current) {
            int stride =
                row_height + (int)fmaxf(0.0f, ctx.style.window.spacing.y);
            *view.scroll_pointer = (nk_uint)(first * stride);
            changed = true;
        }
    }

    nk_layout_row_dynamic(&ctx, button_row_height(), 4);
    if (nk_button_label(&ctx, "First")) {
        if (ww_app_switch_to_image(state, 0)) changed = true;
    }
    if (nk_button_label(&ctx, "Prev")) {
        if (ww_app_switch_image(state, -1)) changed = true;
    }
    if (nk_button_label(&ctx, "Next")) {
        if (ww_app_switch_image(state, 1)) changed = true;
    }
    if (nk_button_label(&ctx, "Last")) {
        if (ww_app_switch_to_image(state, state->file_count - 1)) {
            changed = true;
        }
    }

    nk_layout_row_dynamic(&ctx, button_row_height(), 2);
    if (nk_button_label(&ctx, "Refresh")) {
        if (ww_app_refresh_image_list(state)) changed = true;
    }
    snprintf(line, sizeof(line), "Sort: %s",
             state->files_descending ? "Z-A" : "A-Z");
    if (nk_button_label(&ctx, line)) {
        ww_app_toggle_image_sort(state);
        changed = true;
    }

    nk_layout_row_dynamic(&ctx, label_row_height(), 1);
    nk_label(&ctx, "Click a row to open it.", NK_TEXT_LEFT);

    nk_end(&ctx);
    return changed;
}

static bool build_pending_dialog(ww_app_state *state)
{
    if (!state || state->pending_action == WW_PENDING_NONE) return false;

    bool changed = false;
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(ui_window, &width, &height);
    float modal_width = fminf(420.0f * ui_scale,
                              (float)width - 24.0f * ui_scale);
    if (modal_width < 160.0f * ui_scale) modal_width = (float)width;
    float modal_height = 176.0f * ui_scale;
    float modal_x = ((float)width - modal_width) * 0.5f;
    float modal_y = ((float)height - modal_height) * 0.5f;
    if (modal_x < 0.0f) modal_x = 0.0f;
    if (modal_y < 0.0f) modal_y = 0.0f;

    if (!nk_begin(&ctx, "Unsaved annotations",
                  nk_rect(modal_x, modal_y, modal_width, modal_height),
                  NK_WINDOW_BORDER | NK_WINDOW_TITLE)) {
        return changed;
    }
    nk_layout_row_dynamic(&ctx, label_row_height(), 1);
    nk_label(&ctx,
             "Save annotation changes before continuing?",
             NK_TEXT_LEFT);
    if (state->status[0]) {
        nk_label(&ctx, state->status, NK_TEXT_LEFT);
    }
    nk_layout_row_dynamic(&ctx, button_row_height(), 3);
    if (nk_button_label(&ctx, "Save")) {
        ww_app_pending_save(state);
        changed = true;
    }
    if (nk_button_label(&ctx, "Discard")) {
        ww_app_pending_discard(state);
        changed = true;
    }
    if (nk_button_label(&ctx, "Cancel")) {
        ww_app_pending_cancel(state);
        changed = true;
    }
    nk_end(&ctx);
    return changed;
}

bool ww_ui_build(ww_app_state *state)
{
    if (!initialized || !state) return false;
    modal_active = state->pending_action != WW_PENDING_NONE;

    if (font_rebuild_pending || state->text_revision != font_text_revision) {
        if (!rebuild_ui_fonts(state, ui_scale)) {
            fprintf(stderr, "wwview: UI font rebuild failed\n");
        }
        font_rebuild_pending = false;
        font_text_revision = state->text_revision;
    }

    if (fabsf(ui_scale - layout_scale) > 0.001f) {
        float ratio = ui_scale / layout_scale;
        for (int i = 0; i < WW_UI_PANEL_COUNT; ++i) {
            if (panels[i].placed) {
                panels[i].saved_x *= ratio;
                panels[i].saved_y *= ratio;
            }
        }
        layout_scale = ui_scale;
    }

    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(ui_window, &width, &height);
    layout_panels((float)width, (float)height);

    /* 让鼠标悬停的面板成为 Nuklear 的 active window，滚轮才能滚动其
     * 内容（包括图像列表和过长的 wwview 面板）。 */
    float mouse_x = ctx.input.mouse.pos.x;
    float mouse_y = ctx.input.mouse.pos.y;
    for (int i = 0; i < WW_UI_PANEL_HISTOGRAM; ++i) {
        if (!point_in_rect(&panels[i].rect, mouse_x, mouse_y)) continue;
        nk_window_set_focus(&ctx, i == WW_UI_PANEL_CONTROL ? "wwview"
                                                           : "Images");
        break;
    }

    bool changed = layout_dirty;
    layout_dirty = false;

    if (build_control_panel(state)) changed = true;
    if (build_images_panel(state)) changed = true;
    if (build_pending_dialog(state)) changed = true;
    return changed;
}

void ww_ui_render(SDL_Renderer *renderer)
{
    if (!initialized || !renderer) return;

    static const struct nk_draw_vertex_layout_element layout[] = {
        { NK_VERTEX_POSITION, NK_FORMAT_FLOAT,
          NK_OFFSETOF(struct nk_sdl_vertex, position) },
        { NK_VERTEX_TEXCOORD, NK_FORMAT_FLOAT,
          NK_OFFSETOF(struct nk_sdl_vertex, uv) },
        { NK_VERTEX_COLOR, NK_FORMAT_R8G8B8A8,
          NK_OFFSETOF(struct nk_sdl_vertex, color) },
        { NK_VERTEX_LAYOUT_END }
    };

    struct nk_convert_config config;
    memset(&config, 0, sizeof(config));
    config.vertex_layout = layout;
    config.vertex_size = sizeof(struct nk_sdl_vertex);
    config.vertex_alignment = NK_ALIGNOF(struct nk_sdl_vertex);
    config.null = null_texture;
    config.circle_segment_count = 22;
    config.curve_segment_count = 22;
    config.arc_segment_count = 22;
    config.global_alpha = 1.0f;
    config.shape_AA = NK_ANTI_ALIASING_ON;
    config.line_AA = NK_ANTI_ALIASING_ON;

    struct nk_buffer vertices;
    struct nk_buffer indices;
    nk_buffer_init_default(&vertices);
    nk_buffer_init_default(&indices);
    nk_convert(&ctx, &commands, &vertices, &indices, &config);

    const struct nk_sdl_vertex *vertex_data = nk_buffer_memory_const(&vertices);
    const nk_draw_index *index_data = nk_buffer_memory_const(&indices);
    int vertex_count = (int)(vertices.needed / sizeof(struct nk_sdl_vertex));
    int index_count = (int)(indices.needed / sizeof(nk_draw_index));

    SDL_Vertex *sdl_vertices = NULL;
    int *sdl_indices = NULL;
    if (vertex_count > 0 && index_count > 0) {
        sdl_vertices = malloc((size_t)vertex_count * sizeof(SDL_Vertex));
        sdl_indices = malloc((size_t)index_count * sizeof(int));
    }

    if (sdl_vertices && sdl_indices) {
        for (int i = 0; i < vertex_count; ++i) {
            sdl_vertices[i].position.x = vertex_data[i].position[0];
            sdl_vertices[i].position.y = vertex_data[i].position[1];
            /* Nuklear 顶点颜色是 0..255，SDL3 的 SDL_FColor 是 0..1。 */
            sdl_vertices[i].color.r = vertex_data[i].color[0] / 255.0f;
            sdl_vertices[i].color.g = vertex_data[i].color[1] / 255.0f;
            sdl_vertices[i].color.b = vertex_data[i].color[2] / 255.0f;
            sdl_vertices[i].color.a = vertex_data[i].color[3] / 255.0f;
            sdl_vertices[i].tex_coord.x = vertex_data[i].uv[0];
            sdl_vertices[i].tex_coord.y = vertex_data[i].uv[1];
        }
        for (int i = 0; i < index_count; ++i) {
            sdl_indices[i] = (int)index_data[i];
        }

        const struct nk_draw_command *command;
        int offset = 0;
        nk_draw_foreach(command, &ctx, &commands) {
            if (!command->elem_count) continue;
            SDL_Rect clip = {
                (int)command->clip_rect.x,
                (int)command->clip_rect.y,
                (int)command->clip_rect.w,
                (int)command->clip_rect.h,
            };
            SDL_SetRenderClipRect(renderer, &clip);
            SDL_Texture *texture = (SDL_Texture *)command->texture.ptr;
            if (!texture) texture = font_texture;
            SDL_RenderGeometry(renderer, texture, sdl_vertices, vertex_count,
                               sdl_indices + offset,
                               (int)command->elem_count);
            offset += (int)command->elem_count;
        }
        SDL_SetRenderClipRect(renderer, NULL);
    }

    free(sdl_vertices);
    free(sdl_indices);
    nk_buffer_free(&vertices);
    nk_buffer_free(&indices);
    nk_clear(&ctx);
    nk_buffer_clear(&commands);
}
