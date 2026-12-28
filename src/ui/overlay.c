#include <math.h>
#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "app.h"
#include "nuklear_ui.h"

#define WW_OVERLAY_MAX_LINES 24

typedef struct {
    char  lines[WW_OVERLAY_MAX_LINES][512];
    int   count;
    float max_width;
    float step;
    float x;
    float y;
} overlay_text;

static float overlay_scale(const ww_app_state *state)
{
    return state->ui_scale > 0.0f ? state->ui_scale : 1.0f;
}

static float overlay_font_height(const ww_app_state *state)
{
    return state->font ? ww_font_height(state->font) : 8.0f;
}

static float overlay_text_width(const ww_app_state *state, const char *text)
{
    if (state->font) return ww_font_text_width(state->font, text);
    return (float)strlen(text) * SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE;
}

static void overlay_text_add(overlay_text *block, const ww_app_state *state,
                             const char *text)
{
    if (!block || block->count >= WW_OVERLAY_MAX_LINES) return;
    snprintf(block->lines[block->count], sizeof(block->lines[0]), "%s", text);
    ++block->count;

    float width = overlay_text_width(state, block->lines[block->count - 1]);
    if (width > block->max_width) block->max_width = width;
}

/* 使用 stb_truetype 的 CJK 字体绘制 HUD；缺字体时退回 SDL 调试字体。 */
static void overlay_draw_text(const ww_app_state *state, float x, float y,
                              const char *text)
{
    SDL_Renderer *renderer = state->renderer;
    if (state->font && ww_font_can_render(state->font, text)) {
        float scale = overlay_scale(state);
        SDL_Color shadow = { 0, 0, 0, 255 };
        SDL_Color color = { 255, 255, 255, 255 };
        ww_font_draw(state->font, text, x + 1.5f * scale, y + 1.5f * scale,
                     shadow);
        ww_font_draw(state->font, text, x, y, color);
        return;
    }
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderDebugText(renderer, x + 1.0f, y + 1.0f, text);
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
    SDL_RenderDebugText(renderer, x, y, text);
}

static void overlay_draw_text_block(const ww_app_state *state,
                                    const overlay_text *block)
{
    if (block->count == 0) return;

    SDL_Renderer *renderer = state->renderer;
    float scale = overlay_scale(state);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 150);
    SDL_FRect background = {
        block->x - 4.0f * scale,
        block->y - 4.0f * scale,
        block->max_width + 8.0f * scale,
        (float)block->count * block->step + 5.0f * scale,
    };
    SDL_RenderFillRect(renderer, &background);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);

    float y = block->y;
    for (int i = 0; i < block->count; ++i) {
        overlay_draw_text(state, block->x, y, block->lines[i]);
        y += block->step;
    }
}

static void draw_dashed_line(SDL_Renderer *renderer, double x1, double y1,
                             double x2, double y2)
{
    const double dash = 6.0;
    const double gap = 4.0;
    double dx = x2 - x1;
    double dy = y2 - y1;
    double length = sqrt(dx * dx + dy * dy);
    if (length <= 0.0) return;
    dx /= length;
    dy /= length;

    for (double position = 0.0; position < length; position += dash + gap) {
        double end = position + dash;
        if (end > length) end = length;
        SDL_RenderLine(renderer, (float)(x1 + dx * position),
                       (float)(y1 + dy * position),
                       (float)(x1 + dx * end), (float)(y1 + dy * end));
    }
}

static int32_t annotation_vertex_count(const ww_shape *shape)
{
    if (shape->type == WW_SHAPE_RECTANGLE) {
        return shape->point_count >= 2 ? 4 : 0;
    }
    if (shape->type == WW_SHAPE_CIRCLE) {
        return shape->point_count >= 2 ? 2 : 0;
    }
    return (int32_t)shape->point_count;
}

static void annotation_vertex(const ww_shape *shape, int32_t index, double *x,
                              double *y)
{
    if (shape->type == WW_SHAPE_RECTANGLE && shape->point_count >= 2) {
        double x0 = shape->points[0];
        double y0 = shape->points[1];
        double x1 = shape->points[2];
        double y1 = shape->points[3];
        switch (index & 3) {
        case 0: *x = x0; *y = y0; break;
        case 1: *x = x1; *y = y0; break;
        case 2: *x = x1; *y = y1; break;
        default: *x = x0; *y = y1; break;
        }
        return;
    }
    if (shape->point_count == 0) {
        *x = 0.0;
        *y = 0.0;
        return;
    }
    uint32_t vertex = (uint32_t)index < shape->point_count
        ? (uint32_t)index
        : shape->point_count - 1;
    *x = shape->points[vertex * 2];
    *y = shape->points[vertex * 2 + 1];
}

static void project_point(const ww_app_state *state, double x, double y,
                          float *screen_x, float *screen_y)
{
    double sx = 0.0;
    double sy = 0.0;
    ww_view_image_to_screen(&state->view, state->image->width,
                            state->image->height, x, y, &sx, &sy);
    *screen_x = (float)sx;
    *screen_y = (float)sy;
}

static bool ascii_label(const char *label)
{
    if (!label) return false;
    for (const unsigned char *p = (const unsigned char *)label; *p; ++p) {
        if (*p >= 0x80) return false;
    }
    return label[0] != 0;
}

static void draw_annotations(SDL_Renderer *renderer, const ww_app_state *state)
{
    if (!state->show_annotations || state->annotations.count == 0) return;

    const ww_annotations *annotations = &state->annotations;
    for (uint32_t i = 0; i < annotations->count; ++i) {
        const ww_shape *shape = &annotations->shapes[i];
        if (!shape->visible) continue;

        bool selected = annotations->selected_index == (int32_t)i;
        int red = (int)(shape->color[0] * 255.0f);
        int green = (int)(shape->color[1] * 255.0f);
        int blue = (int)(shape->color[2] * 255.0f);
        if (selected) {
            red = 255;
            green = 255;
            blue = 255;
        }
        SDL_SetRenderDrawColor(renderer, (Uint8)red, (Uint8)green,
                               (Uint8)blue, 255);

        int32_t vertex_count = annotation_vertex_count(shape);
        if (shape->type == WW_SHAPE_CIRCLE && shape->point_count >= 2) {
            float cx = 0.0f;
            float cy = 0.0f;
            float ex = 0.0f;
            float ey = 0.0f;
            project_point(state, shape->points[0], shape->points[1], &cx,
                          &cy);
            project_point(state, shape->points[2], shape->points[3], &ex,
                          &ey);
            double radius = hypot(ex - cx, ey - cy);
            const double pi = 3.14159265358979323846;
            float previous_x = cx + (float)radius;
            float previous_y = cy;
            for (int step = 1; step <= 48; ++step) {
                double angle = (double)step / 48.0 * 2.0 * pi;
                float x = cx + (float)(cos(angle) * radius);
                float y = cy + (float)(sin(angle) * radius);
                SDL_RenderLine(renderer, previous_x, previous_y, x, y);
                previous_x = x;
                previous_y = y;
            }
        } else if (shape->type == WW_SHAPE_POINT && vertex_count > 0) {
            float x = 0.0f;
            float y = 0.0f;
            double ix = 0.0;
            double iy = 0.0;
            annotation_vertex(shape, 0, &ix, &iy);
            project_point(state, ix, iy, &x, &y);
            float half = 3.0f * overlay_scale(state);
            SDL_FRect marker = { x - half, y - half, 2.0f * half, 2.0f * half };
            SDL_RenderFillRect(renderer, &marker);
        } else {
            for (int32_t v = 0; v < vertex_count; ++v) {
                if (shape->type == WW_SHAPE_LINE && v > 0) break;
                int32_t next = (v + 1) % vertex_count;
                if (shape->type == WW_SHAPE_LINE && v == 0) next = 1;
                double x1i = 0.0;
                double y1i = 0.0;
                double x2i = 0.0;
                double y2i = 0.0;
                float x1 = 0.0f;
                float y1 = 0.0f;
                float x2 = 0.0f;
                float y2 = 0.0f;
                annotation_vertex(shape, v, &x1i, &y1i);
                annotation_vertex(shape, next, &x2i, &y2i);
                project_point(state, x1i, y1i, &x1, &y1);
                project_point(state, x2i, y2i, &x2, &y2);
                SDL_RenderLine(renderer, x1, y1, x2, y2);
            }
        }

        if (selected) {
            SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
            float half = 3.0f * overlay_scale(state);
            for (int32_t v = 0; v < vertex_count; ++v) {
                double ix = 0.0;
                double iy = 0.0;
                float x = 0.0f;
                float y = 0.0f;
                annotation_vertex(shape, v, &ix, &iy);
                project_point(state, ix, iy, &x, &y);
                SDL_FRect handle = { x - half, y - half, 2.0f * half,
                                     2.0f * half };
                SDL_RenderFillRect(renderer, &handle);
            }
        }

        if (state->show_labels && shape->point_count > 0) {
            double ix = 0.0;
            double iy = 0.0;
            float x = 0.0f;
            float y = 0.0f;
            annotation_vertex(shape, 0, &ix, &iy);
            project_point(state, ix, iy, &x, &y);
            if (state->font && shape->label &&
                ww_font_can_render(state->font, shape->label)) {
                SDL_Color shadow = { 0, 0, 0, 255 };
                SDL_Color color = { (Uint8)red, (Uint8)green, (Uint8)blue,
                                    255 };
                float offset = 4.0f * overlay_scale(state);
                ww_font_draw(state->font, shape->label, x + offset + 1.0f,
                             y + offset + 1.0f, shadow);
                ww_font_draw(state->font, shape->label, x + offset,
                             y + offset, color);
            } else {
                char text[128];
                if (ascii_label(shape->label)) {
                    snprintf(text, sizeof(text), "%s", shape->label);
                } else {
                    snprintf(text, sizeof(text), "shape %u", i + 1);
                }
                SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
                SDL_RenderDebugText(renderer, x + 5.0f, y + 5.0f, text);
                SDL_SetRenderDrawColor(renderer, (Uint8)red, (Uint8)green,
                                       (Uint8)blue, 255);
                SDL_RenderDebugText(renderer, x + 4.0f, y + 4.0f, text);
            }
        }
    }
}

static void draw_roi(SDL_Renderer *renderer, const ww_app_state *state)
{
    const ww_interaction *interaction = &state->interaction;
    if (!interaction->roi_active && !interaction->roi_done) return;

    ww_rect clipped = ww_roi_clip(interaction->roi, state->image->width,
                                  state->image->height);
    if (clipped.width <= 0.0 || clipped.height <= 0.0) return;
    const ww_rect *roi = &clipped;
    double xs[4];
    double ys[4];
    ww_view_image_to_screen(&state->view, state->image->width,
                            state->image->height, roi->x, roi->y,
                            &xs[0], &ys[0]);
    ww_view_image_to_screen(&state->view, state->image->width,
                            state->image->height, roi->x + roi->width, roi->y,
                            &xs[1], &ys[1]);
    ww_view_image_to_screen(&state->view, state->image->width,
                            state->image->height, roi->x + roi->width,
                            roi->y + roi->height, &xs[2], &ys[2]);
    ww_view_image_to_screen(&state->view, state->image->width,
                            state->image->height, roi->x, roi->y + roi->height,
                            &xs[3], &ys[3]);

    SDL_SetRenderDrawColor(renderer, 120, 200, 255, 255);
    for (int i = 0; i < 4; ++i) {
        int next = (i + 1) % 4;
        if (interaction->roi_active) {
            draw_dashed_line(renderer, xs[i], ys[i], xs[next], ys[next]);
        } else {
            SDL_RenderLine(renderer, (float)xs[i], (float)ys[i],
                           (float)xs[next], (float)ys[next]);
        }
    }
}

static double histogram_x(const ww_histogram *histogram, double value,
                          double x0, double panel_width)
{
    double range = histogram->high - histogram->low;
    if (range <= 0.0) return x0;
    double ratio = (value - histogram->low) / range;
    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    return x0 + ratio * panel_width;
}

static void draw_histogram(SDL_Renderer *renderer, const ww_app_state *state)
{
    const ww_histogram *histogram = &state->histogram_view;
    if (histogram->peak == 0) return;

    SDL_FRect panel;
    if (!ww_ui_histogram_bounds(&panel)) return;

    float scale = overlay_scale(state);
    float header = ww_ui_histogram_header_height();
    if (header > panel.h * 0.5f) header = panel.h * 0.5f;
    float inset = 2.0f * scale;
    float x0 = panel.x + inset;
    float plot_width = panel.w - 2.0f * inset;
    float y0 = panel.y + header + inset;
    float plot_height = panel.h - header - 2.0f * inset;
    if (plot_width <= 1.0f || plot_height <= 1.0f) return;

    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 16, 20, 24, 235);
    SDL_RenderFillRect(renderer, &panel);
    SDL_SetRenderDrawColor(renderer, 110, 120, 130, 255);
    SDL_RenderRect(renderer, &panel);

    SDL_FRect head = { panel.x, panel.y, panel.w, header };
    SDL_SetRenderDrawColor(renderer, 42, 48, 56, 245);
    SDL_RenderFillRect(renderer, &head);

    float font_height = overlay_font_height(state);
    float title_y = panel.y + fmaxf(0.0f, (header - font_height) * 0.5f);
    overlay_draw_text(state, panel.x + 6.0f * scale, title_y, "Histogram");
    const char *hint = "drag / edge resize";
    float hint_width = overlay_text_width(state, hint);
    overlay_draw_text(state, panel.x + panel.w - hint_width - 6.0f * scale,
                      title_y, hint);

    float bar_width = plot_width / 256.0f;
    SDL_SetRenderDrawColor(renderer, 180, 180, 180, 255);
    for (int i = 0; i < 256; ++i) {
        double ratio = sqrt((double)histogram->bins[i] /
                            (double)histogram->peak);
        float height = (float)(ratio * plot_height);
        if (height <= 0.0f) continue;
        SDL_FRect bar = {
            x0 + (float)i * bar_width,
            y0 + plot_height - height,
            fmaxf(bar_width, 1.0f),
            height,
        };
        SDL_RenderFillRect(renderer, &bar);
    }

    double lower = state->window_setting.level -
                   state->window_setting.width * 0.5;
    double upper = state->window_setting.level +
                   state->window_setting.width * 0.5;

    SDL_SetRenderDrawColor(renderer, 120, 200, 255, 255);
    SDL_RenderLine(renderer,
                   (float)histogram_x(histogram, lower, x0, plot_width), y0,
                   (float)histogram_x(histogram, lower, x0, plot_width),
                   y0 + plot_height);
    SDL_RenderLine(renderer,
                   (float)histogram_x(histogram, upper, x0, plot_width), y0,
                   (float)histogram_x(histogram, upper, x0, plot_width),
                   y0 + plot_height);

    SDL_SetRenderDrawColor(renderer, 230, 210, 90, 255);
    SDL_RenderLine(renderer,
                   (float)histogram_x(histogram, state->stats.p1, x0,
                                      plot_width),
                   y0,
                   (float)histogram_x(histogram, state->stats.p1, x0,
                                      plot_width),
                   y0 + plot_height);
    SDL_RenderLine(renderer,
                   (float)histogram_x(histogram, state->stats.p99, x0,
                                      plot_width),
                   y0,
                   (float)histogram_x(histogram, state->stats.p99, x0,
                                      plot_width),
                   y0 + plot_height);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
}

void ww_overlay_draw(const ww_app_state *state)
{
    if (!state || !state->renderer || !state->image) return;

    SDL_Renderer *renderer = state->renderer;
    const ww_image *image = state->image;
    float scale = overlay_scale(state);
    char line[512];

    draw_annotations(renderer, state);
    draw_roi(renderer, state);
    draw_histogram(renderer, state);

    overlay_text block;
    memset(&block, 0, sizeof(block));
    block.step = overlay_font_height(state) + 3.0f * scale;
    /* 默认避开左上角的图像列表面板。 */
    block.x = 300.0f * scale;
    block.y = 8.0f * scale;

    char display[512];
    snprintf(line, sizeof(line), "%s",
             ww_app_display_name(state, display, sizeof(display)));
    overlay_text_add(&block, state, line);

    char frame[32] = "";
    if (image->frames > 1) {
        snprintf(frame, sizeof(frame), "  frame %u/%u",
                 state->frame_index + 1, image->frames);
    }
    snprintf(line, sizeof(line), "%ux%u  %u-bit%s  zoom %.1f%%", image->width,
             image->height, image->bits_stored, frame,
             state->view.scale * 100.0);
    overlay_text_add(&block, state, line);

    double level = ww_scale_to_modality(&image->scale,
                                        state->window_setting.level);
    double width = ww_scale_width_to_modality(&image->scale,
                                              state->window_setting.width);
    const char *unit = image->modality_unit[0] ? image->modality_unit : "";
    snprintf(line, sizeof(line), "L %.1f  W %.1f%s%s%s", level, width,
             unit[0] ? "  " : "", unit,
             state->interaction.roi_windowed ? "  [ROI]" : "");
    overlay_text_add(&block, state, line);

    if (state->interaction.roi_done || state->interaction.roi_active) {
        snprintf(line, sizeof(line), "ROI %.0f,%.0f %.0fx%.0f%s",
                 state->interaction.roi.x, state->interaction.roi.y,
                 state->interaction.roi.width, state->interaction.roi.height,
                 state->interaction.roi_active ? "  (dragging)" : "");
        overlay_text_add(&block, state, line);
    }

    if (state->record_count > 0) {
        snprintf(line, sizeof(line), "ROI records %zu  Ctrl+1..9 replay",
                 state->record_count);
        overlay_text_add(&block, state, line);
    }

    if (state->annotations.count > 0) {
        snprintf(line, sizeof(line), "annotations %u  %s  selected %d%s",
                 state->annotations.count,
                 state->annotations.edit_mode ? "EDIT" : "view",
                 state->annotations.selected_index,
                 state->annotations.dirty ? "  dirty" : "");
        overlay_text_add(&block, state, line);
    }

    if (state->label_editing) {
        snprintf(line, sizeof(line), "label: %s_", state->label_edit_buffer);
        overlay_text_add(&block, state, line);
    }

    if (state->loading) overlay_text_add(&block, state, "loading image...");

    if (state->cursor_valid) {
        double modality = ww_scale_to_modality(&image->scale,
                                               (double)state->cursor_value);
        uint8_t gray = state->lut[state->cursor_value];
        snprintf(line, sizeof(line),
                 "pixel %d,%d  storage %u  value %.1f  gray %u",
                 (int)state->cursor_image_x, (int)state->cursor_image_y,
                 (unsigned)state->cursor_value, modality, (unsigned)gray);
        overlay_text_add(&block, state, line);
    }

    overlay_text_add(&block, state,
                     "Drag: ROI   Shift+drag: window   Right-drag: pan   "
                     "Wheel: zoom");
    overlay_text_add(&block, state,
                     "A auto  0 reset  W DICOM W/L  I invert  L linear  F fit  "
                     "R rotate  H/V flip  1-6 presets");
    overlay_text_add(&block, state,
                     "Enter record  [ ] image  , . frame  Home/End first/last  "
                     "E annotate  F2 label  Del delete");
    overlay_text_add(&block, state,
                     "Ctrl+Z undo  Ctrl+S save  Ctrl+Shift+S save as  "
                     "Ctrl+D discard  Ctrl+O open  Ctrl+Shift+O folder  Q quit");
    overlay_text_add(&block, state,
                     "Drag panel title bars to move; double-click to snap back.");

    overlay_draw_text_block(state, &block);
}
