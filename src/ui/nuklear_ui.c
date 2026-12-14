#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "app.h"
#include "file_dialog.h"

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

static struct nk_context ctx;
static struct nk_font_atlas atlas;
static struct nk_font *default_font;
static struct nk_buffer commands;
static struct nk_draw_null_texture null_texture;
static SDL_Window *ui_window;
static SDL_Renderer *ui_renderer;
static SDL_Texture *font_texture;
static SDL_FRect panel_rect;
static bool initialized;

static bool ascii_text(const char *text)
{
    if (!text) return false;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (*p >= 0x80) return false;
    }
    return text[0] != 0;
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

bool ww_ui_init(SDL_Window *window, SDL_Renderer *renderer)
{
    if (initialized) return true;
    ui_window = window;
    ui_renderer = renderer;

    if (!nk_init_default(&ctx, NULL)) return false;
    nk_buffer_init_default(&commands);

    nk_font_atlas_init_default(&atlas);
    nk_font_atlas_begin(&atlas);
    default_font = nk_font_atlas_add_default(&atlas, 13.0f, NULL);
    if (!default_font) {
        nk_font_atlas_clear(&atlas);
        nk_buffer_free(&commands);
        nk_free(&ctx);
        return false;
    }

    int width = 0;
    int height = 0;
    const void *image =
        nk_font_atlas_bake(&atlas, &width, &height, NK_FONT_ATLAS_RGBA32);
    if (!image) {
        nk_font_atlas_clear(&atlas);
        nk_buffer_free(&commands);
        nk_free(&ctx);
        return false;
    }

    font_texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32,
                                     SDL_TEXTUREACCESS_STATIC, width, height);
    if (!font_texture) {
        nk_font_atlas_clear(&atlas);
        nk_buffer_free(&commands);
        nk_free(&ctx);
        return false;
    }
    SDL_UpdateTexture(font_texture, NULL, image, width * 4);
    SDL_SetTextureBlendMode(font_texture, SDL_BLENDMODE_BLEND);

    nk_font_atlas_end(&atlas, nk_handle_ptr(font_texture), &null_texture);
    nk_style_set_font(&ctx, &default_font->handle);

    int window_width = 0;
    int window_height = 0;
    SDL_GetWindowSizeInPixels(window, &window_width, &window_height);
    panel_rect = (SDL_FRect){
        (float)window_width - 300.0f - 12.0f,
        12.0f,
        300.0f,
        620.0f,
    };
    if (panel_rect.x < 8.0f) panel_rect.x = 8.0f;
    if (panel_rect.y + panel_rect.h > (float)window_height) {
        panel_rect.h = (float)window_height - panel_rect.y - 8.0f;
    }
    if (panel_rect.h < 120.0f) panel_rect.h = 120.0f;
    initialized = true;
    return true;
}

void ww_ui_shutdown(void)
{
    if (!initialized) return;
    nk_font_atlas_clear(&atlas);
    nk_buffer_free(&commands);
    nk_free(&ctx);
    SDL_DestroyTexture(font_texture);
    font_texture = NULL;
    initialized = false;
}

void ww_ui_input_begin(void)
{
    if (initialized) nk_input_begin(&ctx);
}

void ww_ui_input_end(void)
{
    if (initialized) nk_input_end(&ctx);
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
        break;
    }

    case SDL_EVENT_MOUSE_MOTION: {
        float x = 0.0f;
        float y = 0.0f;
        window_to_render(event->motion.x, event->motion.y, &x, &y);
        nk_input_motion(&ctx, x, y);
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

bool ww_ui_contains(float window_x, float window_y)
{
    if (!initialized) return false;
    float x = 0.0f;
    float y = 0.0f;
    window_to_render(window_x, window_y, &x, &y);
    return x >= panel_rect.x && y >= panel_rect.y &&
           x <= panel_rect.x + panel_rect.w &&
           y <= panel_rect.y + panel_rect.h;
}

bool ww_ui_build(ww_app_state *state)
{
    if (!initialized || !state) return false;

    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(ui_window, &width, &height);
    const float panel_width = 300.0f;
    float panel_height = 620.0f;
    float x = (float)width - panel_width - 12.0f;
    if (x < 8.0f) x = 8.0f;
    float y = 12.0f;
    if (y + panel_height > (float)height) {
        panel_height = (float)height - y - 8.0f;
    }
    if (panel_height < 120.0f) panel_height = 120.0f;
    panel_rect = (SDL_FRect){ x, y, panel_width, panel_height };

    bool changed = false;
    nk_clear(&ctx);

    if (nk_begin(&ctx, "wwview", nk_rect(x, y, panel_width, panel_height),
                 NK_WINDOW_BORDER | NK_WINDOW_TITLE)) {
        nk_layout_row_dynamic(&ctx, 20, 1);
        if (state->path) {
            char display[256];
            nk_label(&ctx, ww_app_display_name(state, display, sizeof(display)),
                     NK_TEXT_LEFT);
        } else {
            nk_label(&ctx, "no image", NK_TEXT_LEFT);
        }

        nk_layout_row_dynamic(&ctx, 24, 2);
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
            nk_layout_row_dynamic(&ctx, 20, 1);
            nk_label(&ctx, state->status, NK_TEXT_LEFT);
        }

        if (!state->image) {
            nk_layout_row_dynamic(&ctx, 20, 1);
            nk_label(&ctx, "No image loaded", NK_TEXT_LEFT);
            nk_label(&ctx, "Open an image or folder, or drop a file here.",
                     NK_TEXT_LEFT);
            if (state->directory && ascii_text(state->directory)) {
                nk_label(&ctx, state->directory, NK_TEXT_LEFT);
            }
        }

        if (state->image) {
            char line[128];
            snprintf(line, sizeof(line), "%ux%u  %u-bit", state->image->width,
                     state->image->height, state->image->bits_stored);
            nk_label(&ctx, line, NK_TEXT_LEFT);

            const ww_value_scale *scale = &state->image->scale;
            double minimum = ww_scale_to_modality(scale, state->stats.min_value);
            double maximum = ww_scale_to_modality(scale, state->stats.max_value);
            if (maximum <= minimum) maximum = minimum + 1.0;
            double maximum_width =
                ww_scale_width_to_modality(scale,
                                           ww_image_max_value(state->image->bits_stored));
            if (maximum_width < 1.0) maximum_width = 1.0;

            nk_layout_row_dynamic(&ctx, 24, 1);
            nk_label(&ctx, "Level", NK_TEXT_LEFT);
            float level = (float)ww_scale_to_modality(
                scale, state->window_setting.level);
            if (nk_slider_float(&ctx, (float)minimum, &level, (float)maximum,
                                (float)((maximum - minimum) / 200.0 + 0.01))) {
                state->window_setting.level =
                    ww_scale_to_storage(scale, (double)level);
                ww_app_rebuild_lut(state);
                changed = true;
            }

            nk_label(&ctx, "Width", NK_TEXT_LEFT);
            float window_width = (float)ww_scale_width_to_modality(
                scale, state->window_setting.width);
            if (nk_slider_float(&ctx, 1.0f, &window_width,
                                (float)maximum_width,
                                (float)(maximum_width / 200.0 + 0.01))) {
                state->window_setting.width =
                    ww_scale_width_to_storage(scale, (double)window_width);
                if (state->window_setting.width < 1.0) {
                    state->window_setting.width = 1.0;
                }
                ww_app_rebuild_lut(state);
                changed = true;
            }

            nk_layout_row_dynamic(&ctx, 24, 3);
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

            nk_layout_row_dynamic(&ctx, 24, 3);
            for (int i = 0; i < 6; ++i) {
                char preset[8];
                snprintf(preset, sizeof(preset), "%d", i + 1);
                if (nk_button_label(&ctx, preset)) {
                    ww_app_apply_preset(state, (size_t)i);
                    changed = true;
                }
            }

            nk_layout_row_dynamic(&ctx, 22, 2);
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
                changed = true;
            }

            nk_layout_row_dynamic(&ctx, 24, 2);
            if (nk_button_label(&ctx, "Record ROI")) {
                ww_app_record_roi(state);
                changed = true;
            }
            if (nk_button_label(&ctx, "Save annot.")) {
                ww_annotations_save(&state->annotations);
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
            if (state->image->frames > 1) {
                if (nk_button_label(&ctx, "Prev frame")) {
                    ww_app_switch_frame(state, -1);
                    changed = true;
                }
                if (nk_button_label(&ctx, "Next frame")) {
                    ww_app_switch_frame(state, 1);
                    changed = true;
                }
            }
            if (nk_button_label(&ctx, "Prev image")) {
                ww_app_switch_image(state, -1);
                changed = true;
            }
            if (nk_button_label(&ctx, "Next image")) {
                ww_app_switch_image(state, 1);
                changed = true;
            }

            nk_layout_row_dynamic(&ctx, 120, 1);
            if (nk_group_begin(&ctx, "ROI records", NK_WINDOW_BORDER)) {
                nk_layout_row_dynamic(&ctx, 20, 1);
                if (state->record_count == 0) {
                    nk_label(&ctx, "no records", NK_TEXT_LEFT);
                }
                for (size_t i = 0; i < state->record_count; ++i) {
                    const ww_roi_record *record = &state->records[i];
                    snprintf(line, sizeof(line), "#%u f%u %.0fx%.0f L%.0f W%.0f",
                             record->id, record->frame + 1, record->rect.width,
                             record->rect.height,
                             record->window_modality.level,
                             record->window_modality.width);
                    int active = 0;
                    if (nk_selectable_label(&ctx, line, NK_TEXT_LEFT, &active)) {
                        if (ww_app_replay_record(state, i)) changed = true;
                    }
                }
                nk_group_end(&ctx);
            }

            nk_layout_row_dynamic(&ctx, 120, 1);
            if (nk_group_begin(&ctx, "Annotations", NK_WINDOW_BORDER)) {
                nk_layout_row_dynamic(&ctx, 20, 1);
                if (state->annotations.count == 0) {
                    nk_label(&ctx, "no annotations", NK_TEXT_LEFT);
                }
                for (uint32_t i = 0; i < state->annotations.count; ++i) {
                    const ww_shape *shape = &state->annotations.shapes[i];
                    snprintf(line, sizeof(line), "%u  %s%s", i + 1,
                             ascii_text(shape->label) ? shape->label
                                                      : "shape",
                             shape->visible ? "" : "  [hidden]");
                    int active = state->annotations.selected_index == (int32_t)i
                        ? 1 : 0;
                    if (nk_selectable_label(&ctx, line, NK_TEXT_LEFT, &active)) {
                        ww_annotation_select(&state->annotations,
                                             active ? (int32_t)i : -1);
                        state->show_annotations = true;
                        changed = true;
                    }
                }
                nk_group_end(&ctx);
            }

            nk_layout_row_dynamic(&ctx, 24, 2);
            if (nk_button_label(&ctx, "Hide/Show")) {
                ww_annotation_toggle_visible(
                    &state->annotations,
                    state->annotations.selected_index);
                changed = true;
            }
            if (nk_button_label(&ctx, "Delete annot.")) {
                ww_annotation_delete(&state->annotations,
                                     state->annotations.selected_index);
                changed = true;
            }

            nk_layout_row_dynamic(&ctx, 20, 1);
            snprintf(line, sizeof(line), "ROI records: %zu", state->record_count);
            nk_label(&ctx, line, NK_TEXT_LEFT);
            snprintf(line, sizeof(line), "Annotations: %u%s",
                     state->annotations.count,
                     state->annotations.dirty ? " (dirty)" : "");
            nk_label(&ctx, line, NK_TEXT_LEFT);
        }

    }
    nk_end(&ctx);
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
