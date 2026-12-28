#include <math.h>
#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "app.h"
#include "nuklear_ui.h"

static void fit_to_window(ww_app_state *state)
{
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(state->window, &width, &height);
    if (state->image) {
        ww_view_fit(&state->view, (double)state->image->width,
                    (double)state->image->height, (double)width,
                    (double)height);
    }
    state->fit_to_window = true;
    state->dirty = true;
}

static void adjust_level(ww_app_state *state, double delta)
{
    if (!state->image) return;
    state->window_setting.level += delta;
    state->interaction.roi_windowed = false;
    ww_app_rebuild_lut(state);
    state->dirty = true;
}

static void adjust_width(ww_app_state *state, double factor)
{
    if (!state->image) return;
    double maximum = ww_image_max_value(state->image->bits_stored);
    state->window_setting.width *= factor;
    if (state->window_setting.width < 1.0) state->window_setting.width = 1.0;
    if (state->window_setting.width > maximum) {
        state->window_setting.width = maximum;
    }
    state->interaction.roi_windowed = false;
    ww_app_rebuild_lut(state);
    state->dirty = true;
}

/* SDL 鼠标事件是窗口逻辑坐标；视图/纹理使用渲染像素。Retina 下必须转换，
 * 否则 ROI 框与鼠标位置会相差 dpi_scale 倍。 */
static void window_to_render(const ww_app_state *state, float window_x,
                             float window_y, float *render_x,
                             float *render_y)
{
    float x = 0.0f;
    float y = 0.0f;
    if (state->renderer &&
        SDL_RenderCoordinatesFromWindow(state->renderer, window_x, window_y,
                                        &x, &y)) {
        *render_x = x;
        *render_y = y;
        return;
    }
    *render_x = window_x;
    *render_y = window_y;
}

static bool screen_to_image_point(const ww_app_state *state, double screen_x,
                                  double screen_y, double *image_x,
                                  double *image_y)
{
    if (!state->image) return false;
    ww_view_screen_to_image(&state->view, state->image->width,
                            state->image->height, screen_x, screen_y,
                            image_x, image_y);
    return true;
}

static bool histogram_body_hit(const ww_app_state *state, float window_x,
                               float window_y, float *render_x,
                               float *render_y)
{
    if (!state || !state->image || state->histogram_view.peak == 0) {
        return false;
    }
    SDL_FRect panel;
    if (!ww_ui_histogram_bounds(&panel)) return false;
    float x = 0.0f;
    float y = 0.0f;
    window_to_render(state, window_x, window_y, &x, &y);
    float header = ww_ui_histogram_header_height();
    if (x < panel.x || x > panel.x + panel.w ||
        y < panel.y + header || y > panel.y + panel.h) {
        return false;
    }
    *render_x = x;
    *render_y = y;
    return true;
}

static bool histogram_value_bounds(const ww_app_state *state, double *low,
                                   double *high, SDL_FRect *plot)
{
    if (!state || !state->image || state->histogram_view.peak == 0) {
        return false;
    }
    double minimum = state->histogram_view.low;
    double maximum = state->histogram_view.high;
    if (!(maximum > minimum)) return false;
    if (!ww_ui_histogram_plot_bounds(plot)) return false;
    if (low) *low = minimum;
    if (high) *high = maximum;
    return true;
}

static double histogram_value_to_x(double value, double low, double high,
                                   const SDL_FRect *plot)
{
    double ratio = (value - low) / (high - low);
    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    return (double)plot->x + ratio * (double)plot->w;
}

static double histogram_x_to_value(double x, double low, double high,
                                   const SDL_FRect *plot)
{
    double ratio = (x - (double)plot->x) / (double)plot->w;
    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    return low + ratio * (high - low);
}

static void begin_histogram_drag(ww_app_state *state, double screen_x,
                                 double screen_y)
{
    (void)screen_y;
    double low = 0.0;
    double high = 0.0;
    SDL_FRect plot;
    if (!histogram_value_bounds(state, &low, &high, &plot)) return;

    double level = state->window_setting.level;
    double width = state->window_setting.width;
    if (width < 1.0) width = 1.0;
    double x_lower =
        histogram_value_to_x(level - width * 0.5, low, high, &plot);
    double x_upper =
        histogram_value_to_x(level + width * 0.5, low, high, &plot);
    double scale = state->ui_scale > 0.0f ? (double)state->ui_scale : 1.0;
    double tolerance = 8.0 * scale;
    double distance_lower = fabs(screen_x - x_lower);
    double distance_upper = fabs(screen_x - x_upper);

    ww_histogram_drag_mode mode = WW_HISTOGRAM_DRAG_MOVE;
    if (distance_lower <= tolerance && distance_lower <= distance_upper) {
        mode = WW_HISTOGRAM_DRAG_LEFT_EDGE;
    } else if (distance_upper <= tolerance) {
        mode = WW_HISTOGRAM_DRAG_RIGHT_EDGE;
    }

    state->histogram_drag_mode = mode;
    state->histogram_drag_start_x = screen_x;
    state->histogram_drag_start_level = level;
    state->histogram_drag_start_width = width;
    if (mode == WW_HISTOGRAM_DRAG_MOVE) {
        state->window_setting.level =
            histogram_x_to_value(screen_x, low, high, &plot);
        state->interaction.roi_windowed = false;
        state->dicom_window_index = -1;
        ww_app_rebuild_lut(state);
    }
    state->dirty = true;
}

static void update_histogram_drag(ww_app_state *state, double screen_x,
                                  double screen_y)
{
    (void)screen_y;
    if (!state || !state->image ||
        state->histogram_drag_mode == WW_HISTOGRAM_DRAG_NONE) {
        return;
    }
    double low = 0.0;
    double high = 0.0;
    SDL_FRect plot;
    if (!histogram_value_bounds(state, &low, &high, &plot)) return;

    double base_level = state->histogram_drag_start_level;
    double base_width = state->histogram_drag_start_width;
    if (state->histogram_drag_mode == WW_HISTOGRAM_DRAG_MOVE) {
        state->window_setting.level =
            histogram_x_to_value(screen_x, low, high, &plot);
        state->window_setting.width = base_width;
    } else {
        double value_per_pixel = (high - low) / (double)plot.w;
        double delta = (screen_x - state->histogram_drag_start_x) *
                       value_per_pixel;
        double minimum_width = 1.0;
        double maximum_width = ww_image_max_value(state->image->bits_stored);
        if (state->histogram_drag_mode == WW_HISTOGRAM_DRAG_LEFT_EDGE) {
            double upper = base_level + base_width * 0.5;
            double lower = base_level - base_width * 0.5 + delta;
            if (lower > upper - minimum_width) lower = upper - minimum_width;
            if (lower < upper - maximum_width) lower = upper - maximum_width;
            state->window_setting.level = (upper + lower) * 0.5;
            state->window_setting.width = upper - lower;
        } else {
            double lower = base_level - base_width * 0.5;
            double upper = base_level + base_width * 0.5 + delta;
            if (upper < lower + minimum_width) upper = lower + minimum_width;
            if (upper > lower + maximum_width) upper = lower + maximum_width;
            state->window_setting.level = (upper + lower) * 0.5;
            state->window_setting.width = upper - lower;
        }
    }
    state->interaction.roi_windowed = false;
    state->dicom_window_index = -1;
    ww_app_rebuild_lut(state);
    state->dirty = true;
}

static void begin_roi_drag(ww_app_state *state, double screen_x,
                           double screen_y)
{
    if (!state->image) return;

    double image_x = 0.0;
    double image_y = 0.0;
    if (!screen_to_image_point(state, screen_x, screen_y, &image_x,
                               &image_y)) {
        return;
    }

    state->interaction.roi_active = true;
    state->interaction.roi_done = false;
    state->interaction.roi_windowed = false;
    state->interaction.roi_dirty = false;
    state->interaction.roi_start_x = image_x;
    state->interaction.roi_start_y = image_y;
    state->interaction.roi = (ww_rect){ image_x, image_y, 0.0, 0.0 };
    state->dirty = true;
}

static void update_roi_drag(ww_app_state *state, double screen_x,
                            double screen_y)
{
    if (!state->image || !state->interaction.roi_active) return;

    double image_x = 0.0;
    double image_y = 0.0;
    if (!screen_to_image_point(state, screen_x, screen_y, &image_x,
                               &image_y)) {
        return;
    }

    ww_rect raw = {
        .x = state->interaction.roi_start_x,
        .y = state->interaction.roi_start_y,
        .width = image_x - state->interaction.roi_start_x,
        .height = image_y - state->interaction.roi_start_y,
    };
    state->interaction.roi =
        ww_roi_clip(raw, state->image->width, state->image->height);
    state->interaction.roi_dirty = true;

    if (ww_roi_is_valid(state->interaction.roi, state->image->width,
                        state->image->height)) {
        ww_app_apply_roi_window(state);
        state->interaction.roi_dirty = false;
    }
    state->dirty = true;
}

static void finish_roi_drag(ww_app_state *state)
{
    if (!state->image || !state->interaction.roi_active) return;

    if (ww_app_apply_roi_window(state)) {
        state->interaction.roi_active = false;
        state->interaction.roi_done = true;
        state->interaction.roi_dirty = false;
    } else {
        ww_app_clear_roi(state);
    }
    state->dirty = true;
}

static void begin_window_drag(ww_app_state *state, double screen_x,
                              double screen_y)
{
    if (!state->image) return;
    state->interaction.window_dragging = true;
    state->interaction.window_start_x = screen_x;
    state->interaction.window_start_y = screen_y;
    state->interaction.window_base = state->window_setting;
    state->dirty = true;
}

static double ui_scale(const ww_app_state *state)
{
    int pixel_width = 0;
    int pixel_height = 0;
    int window_width = 0;
    int window_height = 0;
    SDL_GetWindowSizeInPixels(state->window, &pixel_width, &pixel_height);
    SDL_GetWindowSize(state->window, &window_width, &window_height);
    if (window_width <= 0 || window_height <= 0) return 1.0;
    return (double)pixel_width / (double)window_width;
}

static void begin_annotation_drag(ww_app_state *state, double screen_x,
                                  double screen_y)
{
    double image_x = 0.0;
    double image_y = 0.0;
    if (!screen_to_image_point(state, screen_x, screen_y, &image_x,
                               &image_y)) {
        return;
    }

    ww_annotation_hit hit = ww_annotation_hit_test(
        &state->annotations, &state->view, screen_x, screen_y,
        8.0 * ui_scale(state));
    if (hit.shape_index < 0) {
        ww_annotation_select(&state->annotations, -1);
        state->dirty = true;
        return;
    }

    ww_annotation_select(&state->annotations, hit.shape_index);
    state->annotation_dragging = true;
    state->annotation_drag_pushed = false;
    state->annotation_drag_shape = hit.shape_index;
    state->annotation_drag_vertex = hit.on_vertex ? hit.vertex_index : -1;
    state->annotation_last_image_x = image_x;
    state->annotation_last_image_y = image_y;
    state->dirty = true;
}

static void update_annotation_drag(ww_app_state *state, double screen_x,
                                   double screen_y)
{
    double image_x = 0.0;
    double image_y = 0.0;
    if (!screen_to_image_point(state, screen_x, screen_y, &image_x,
                               &image_y)) {
        return;
    }

    if (!state->annotation_drag_pushed) {
        ww_annotation_push_undo(&state->annotations);
        state->annotation_drag_pushed = true;
    }

    if (state->annotation_drag_vertex >= 0) {
        ww_annotation_move_vertex(&state->annotations,
                                  state->annotation_drag_shape,
                                  state->annotation_drag_vertex, image_x,
                                  image_y);
    } else {
        ww_annotation_move(&state->annotations, state->annotation_drag_shape,
                           image_x - state->annotation_last_image_x,
                           image_y - state->annotation_last_image_y);
    }
    state->annotation_last_image_x = image_x;
    state->annotation_last_image_y = image_y;
    state->dirty = true;
}

static void update_window_drag(ww_app_state *state, double screen_x,
                               double screen_y)
{
    if (!state->image || !state->interaction.window_dragging) return;

    double dx = screen_x - state->interaction.window_start_x;
    double dy = screen_y - state->interaction.window_start_y;
    double maximum = ww_image_max_value(state->image->bits_stored);
    state->window_setting = ww_window_drag(state->interaction.window_base,
                                           dx, dy, 1.0, maximum);
    state->interaction.roi_windowed = false;
    ww_app_rebuild_lut(state);
    state->dirty = true;
}

static void cancel_interaction(ww_app_state *state)
{
    if (state->interaction.window_dragging) {
        state->window_setting = state->interaction.window_base;
        state->interaction.window_dragging = false;
        ww_app_rebuild_lut(state);
    } else if (state->interaction.roi_active ||
               state->interaction.roi_done) {
        ww_app_clear_roi(state);
    }
    state->panning = false;
    state->histogram_drag_mode = WW_HISTOGRAM_DRAG_NONE;
    state->dirty = true;
}

static void remove_last_utf8(char *text)
{
    size_t length = strlen(text);
    if (length == 0) return;
    while (length > 0 && ((unsigned char)text[length - 1] & 0xC0) == 0x80) {
        --length;
    }
    if (length > 0) --length;
    text[length] = 0;
}

bool ww_input_handle_event(ww_app_state *state, const SDL_Event *event)
{
    if (!state || !event) return true;

    if (state->pending_action != WW_PENDING_NONE) {
        if (event->type == SDL_EVENT_WINDOW_RESIZED) {
            if (state->fit_to_window) fit_to_window(state);
            state->dirty = true;
        } else if (event->type == SDL_EVENT_KEY_DOWN &&
                   !event->key.repeat && event->key.key == SDLK_ESCAPE) {
            ww_app_pending_cancel(state);
        }
        return true;
    }

    switch (event->type) {
    case SDL_EVENT_QUIT:
        ww_app_request_quit(state);
        return true;

    case SDL_EVENT_TEXT_INPUT:
        if (state->label_editing) {
            size_t current = strlen(state->label_edit_buffer);
            size_t added = strlen(event->text.text);
            if (current + added < sizeof(state->label_edit_buffer)) {
                memcpy(state->label_edit_buffer + current, event->text.text,
                       added + 1);
            }
            state->dirty = true;
        }
        return true;

    case SDL_EVENT_WINDOW_RESIZED:
        if (state->fit_to_window) fit_to_window(state);
        state->dirty = true;
        return true;

    case SDL_EVENT_KEY_DOWN: {
        if (event->key.repeat) return true;
        SDL_Keycode key = event->key.key;
        bool control = (event->key.mod & SDL_KMOD_CTRL) != 0;
        bool shift = (event->key.mod & SDL_KMOD_SHIFT) != 0;

        if (state->label_editing) {
            if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                if (state->label_edit_buffer[0] != 0) {
                    ww_annotation_set_label(
                        &state->annotations,
                        state->annotations.selected_index,
                        state->label_edit_buffer);
                    ww_app_rebuild_font(state);
                }
                state->label_editing = false;
                SDL_StopTextInput(state->window);
                state->dirty = true;
            } else if (key == SDLK_ESCAPE) {
                state->label_editing = false;
                SDL_StopTextInput(state->window);
                state->dirty = true;
            } else if (key == SDLK_BACKSPACE) {
                remove_last_utf8(state->label_edit_buffer);
                state->dirty = true;
            }
            return true;
        }

        if (key == SDLK_Q) {
            ww_app_request_quit(state);
            return true;
        }

        switch (key) {
        case SDLK_ESCAPE:
            if (state->annotation_dragging) {
                state->annotation_dragging = false;
                if (state->annotation_drag_pushed) {
                    ww_annotation_undo(&state->annotations);
                }
                state->annotation_drag_pushed = false;
            } else if (state->annotations.edit_mode) {
                if (state->annotations.selected_index >= 0) {
                    ww_annotation_select(&state->annotations, -1);
                } else {
                    state->annotations.edit_mode = false;
                }
            } else {
                cancel_interaction(state);
            }
            state->dirty = true;
            break;
        case SDLK_A:
            if (shift && (state->interaction.roi_done ||
                          state->interaction.roi_active)) {
                if (!ww_app_apply_roi_window(state)) {
                    ww_app_apply_auto_window(state);
                }
            } else {
                ww_app_apply_auto_window(state);
            }
            break;
        case SDLK_0:
            ww_app_reset_window(state);
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            ww_app_record_roi(state);
            break;
        case SDLK_LEFTBRACKET:
            ww_app_switch_image(state, -1);
            break;
        case SDLK_RIGHTBRACKET:
            ww_app_switch_image(state, 1);
            break;
        case SDLK_HOME:
            if (state->file_count > 0) ww_app_switch_to_image(state, 0);
            break;
        case SDLK_END:
            if (state->file_count > 0) {
                ww_app_switch_to_image(state, state->file_count - 1);
            }
            break;
        case SDLK_PAGEUP:
            ww_app_switch_image(state, -1);
            break;
        case SDLK_PAGEDOWN:
            ww_app_switch_image(state, 1);
            break;
        case SDLK_COMMA:
            ww_app_switch_frame(state, -1);
            break;
        case SDLK_PERIOD:
            ww_app_switch_frame(state, 1);
            break;
        case SDLK_1:
            if (control) ww_app_replay_record(state, 0);
            else ww_app_apply_preset(state, 0);
            break;
        case SDLK_2:
            if (control) ww_app_replay_record(state, 1);
            else ww_app_apply_preset(state, 1);
            break;
        case SDLK_3:
            if (control) ww_app_replay_record(state, 2);
            else ww_app_apply_preset(state, 2);
            break;
        case SDLK_4:
            if (control) ww_app_replay_record(state, 3);
            else ww_app_apply_preset(state, 3);
            break;
        case SDLK_5:
            if (control) ww_app_replay_record(state, 4);
            else ww_app_apply_preset(state, 4);
            break;
        case SDLK_6:
            if (control) ww_app_replay_record(state, 5);
            else ww_app_apply_preset(state, 5);
            break;
        case SDLK_7:
            if (control) ww_app_replay_record(state, 6);
            break;
        case SDLK_8:
            if (control) ww_app_replay_record(state, 7);
            break;
        case SDLK_9:
            if (control) ww_app_replay_record(state, 8);
            break;
        case SDLK_E:
            if (control) {
                ww_app_export_records(state);
            } else {
                state->annotations.edit_mode = !state->annotations.edit_mode;
                state->show_annotations = true;
                state->annotation_dragging = false;
                state->annotation_drag_pushed = false;
                state->label_editing = false;
                SDL_StopTextInput(state->window);
                state->interaction.roi_active = false;
                state->interaction.window_dragging = false;
                if (!state->annotations.edit_mode) {
                    ww_annotation_select(&state->annotations, -1);
                }
                state->dirty = true;
            }
            break;
        case SDLK_F2:
            if (state->annotations.edit_mode &&
                state->annotations.selected_index >= 0) {
                const ww_shape *shape =
                    &state->annotations.shapes[
                        state->annotations.selected_index];
                const char *label = shape->label ? shape->label : "";
                if (strlen(label) >= sizeof(state->label_edit_buffer)) {
                    snprintf(state->status, sizeof(state->status),
                             "Label too long to edit");
                    state->dirty = true;
                    break;
                }
                snprintf(state->label_edit_buffer,
                         sizeof(state->label_edit_buffer), "%s", label);
                state->label_editing = true;
                SDL_StartTextInput(state->window);
                state->dirty = true;
            }
            break;
        case SDLK_O:
            if (control) {
                bool opened = shift ? ww_app_open_folder_dialog(state)
                                    : ww_app_open_file_dialog(state);
                if (opened) state->dirty = true;
            } else {
                state->show_annotations = !state->show_annotations;
                state->dirty = true;
            }
            break;
        case SDLK_T:
            state->show_labels = !state->show_labels;
            state->dirty = true;
            break;
        case SDLK_X:
            if (state->annotations.edit_mode) {
                if (shift) {
                    for (uint32_t i = 0; i < state->annotations.count; ++i) {
                        state->annotations.shapes[i].visible = true;
                    }
                } else {
                    ww_annotation_toggle_visible(
                        &state->annotations,
                        state->annotations.selected_index);
                }
                state->dirty = true;
            }
            break;
        case SDLK_I:
            if (control) {
                ww_app_import_records(state);
            } else {
                state->invert = !state->invert;
                ww_app_rebuild_lut(state);
                state->dirty = true;
            }
            break;
        case SDLK_Z:
            if (control) {
                bool changed = shift
                    ? ww_annotation_redo(&state->annotations)
                    : ww_annotation_undo(&state->annotations);
                if (changed) state->dirty = true;
            }
            break;
        case SDLK_S:
            if (control && shift) {
                if (state->image) ww_app_open_save_dialog(state);
            } else if (control &&
                       (state->annotations.dirty ||
                        state->annotations.source_path)) {
                ww_error error = ww_annotations_save(&state->annotations);
                if (error != WW_OK) {
                    snprintf(state->status, sizeof(state->status),
                             "Save failed: %s", ww_error_string(error));
                    fprintf(stderr, "annotation save failed: %s\n",
                            ww_error_string(error));
                }
                state->dirty = true;
            }
            break;
        case SDLK_D:
            if (control && state->path && state->image) {
                ww_app_reload_annotations(state);
            }
            break;
        case SDLK_DELETE:
            if (state->annotations.edit_mode) {
                ww_annotation_delete(&state->annotations,
                                     state->annotations.selected_index);
                state->dirty = true;
            }
            break;
        case SDLK_BACKSPACE:
            if (control) {
                ww_app_clear_records(state);
            } else if (state->annotations.edit_mode) {
                ww_annotation_delete(&state->annotations,
                                     state->annotations.selected_index);
                state->dirty = true;
            }
            break;
        case SDLK_L:
            state->linear_filter = !state->linear_filter;
            state->dirty = true;
            break;
        case SDLK_F:
            fit_to_window(state);
            break;
        case SDLK_R:
            if (control) {
                ww_app_reset(state);
            } else {
                state->view.rotation = (state->view.rotation + 1) % 4;
                fit_to_window(state);
            }
            break;
        case SDLK_H:
            state->view.flip_horizontal = !state->view.flip_horizontal;
            state->dirty = true;
            break;
        case SDLK_V:
            state->view.flip_vertical = !state->view.flip_vertical;
            state->dirty = true;
            break;
        case SDLK_W:
            if (!control) ww_app_cycle_dicom_window(state);
            break;
        case SDLK_LEFT:
        case SDLK_RIGHT: {
            if (!state->image) break;
            double ratio = control ? 0.005 : 0.02;
            double minimum = control ? 0.25 : 1.0;
            double step = fmax(state->window_setting.width * ratio, minimum);
            adjust_level(state, key == SDLK_LEFT ? -step : step);
            break;
        }
        case SDLK_UP:
        case SDLK_DOWN: {
            double factor = pow(1.05, control ? 0.25 : 1.0);
            if (key == SDLK_DOWN) factor = 1.0 / factor;
            adjust_width(state, factor);
            break;
        }
        default:
            break;
        }
        return true;
    }

    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        if (state->label_editing) {
            state->label_editing = false;
            SDL_StopTextInput(state->window);
        }
        float histogram_x = 0.0f;
        float histogram_y = 0.0f;
        bool histogram_hit = event->button.button == SDL_BUTTON_LEFT &&
            histogram_body_hit(state, event->button.x, event->button.y,
                               &histogram_x, &histogram_y);
        if (ww_ui_contains(event->button.x, event->button.y)) {
            if (histogram_hit) {
                begin_histogram_drag(state, histogram_x, histogram_y);
            }
            state->dirty = true;
            return true;
        }
        float render_x = 0.0f;
        float render_y = 0.0f;
        window_to_render(state, event->button.x, event->button.y, &render_x,
                         &render_y);

        if (event->button.button == SDL_BUTTON_RIGHT) {
            state->panning = true;
            state->pan_x = render_x;
            state->pan_y = render_y;
        } else if (event->button.button == SDL_BUTTON_LEFT) {
            SDL_Keymod mod = SDL_GetModState();
            if (mod & SDL_KMOD_SHIFT) {
                begin_window_drag(state, render_x, render_y);
            } else if (state->annotations.edit_mode &&
                       state->show_annotations) {
                begin_annotation_drag(state, render_x, render_y);
            } else {
                begin_roi_drag(state, render_x, render_y);
            }
        }
        ww_app_update_cursor(state, render_x, render_y);
        return true;
    }

    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (event->button.button == SDL_BUTTON_RIGHT) {
            state->panning = false;
        } else if (event->button.button == SDL_BUTTON_LEFT) {
            if (state->histogram_drag_mode != WW_HISTOGRAM_DRAG_NONE) {
                state->histogram_drag_mode = WW_HISTOGRAM_DRAG_NONE;
                state->dirty = true;
            } else if (state->annotation_dragging) {
                state->annotation_dragging = false;
                state->annotation_drag_pushed = false;
            } else if (state->interaction.window_dragging) {
                state->interaction.window_dragging = false;
            } else if (state->interaction.roi_active) {
                finish_roi_drag(state);
            }
        }
        return true;

    case SDL_EVENT_MOUSE_MOTION: {
        if (!state->panning && !state->interaction.roi_active &&
            !state->annotation_dragging &&
            state->histogram_drag_mode == WW_HISTOGRAM_DRAG_NONE &&
            ww_ui_contains(event->motion.x, event->motion.y)) {
            state->dirty = true;
            return true;
        }
        float render_x = 0.0f;
        float render_y = 0.0f;
        window_to_render(state, event->motion.x, event->motion.y, &render_x,
                         &render_y);

        if (state->histogram_drag_mode != WW_HISTOGRAM_DRAG_NONE) {
            update_histogram_drag(state, render_x, render_y);
        } else if (state->annotation_dragging) {
            update_annotation_drag(state, render_x, render_y);
        } else if (state->interaction.window_dragging) {
            update_window_drag(state, render_x, render_y);
        } else if (state->interaction.roi_active) {
            update_roi_drag(state, render_x, render_y);
        } else if (state->panning) {
            ww_view_pan(&state->view, render_x - state->pan_x,
                        render_y - state->pan_y);
            state->pan_x = render_x;
            state->pan_y = render_y;
            state->fit_to_window = false;
            state->dirty = true;
        }
        if (state->histogram_drag_mode == WW_HISTOGRAM_DRAG_NONE) {
            ww_app_update_cursor(state, render_x, render_y);
        }
        return true;
    }

    case SDL_EVENT_DROP_FILE: {
        if (!event->drop.data || !event->drop.data[0]) return true;
        SDL_PathInfo info;
        if (SDL_GetPathInfo(event->drop.data, &info) &&
            info.type == SDL_PATHTYPE_DIRECTORY) {
            ww_app_open_directory(state, event->drop.data);
        } else {
            ww_app_open_image(state, event->drop.data);
        }
        state->dirty = true;
        return true;
    }

    case SDL_EVENT_MOUSE_WHEEL: {
        if (!state->image) return true;
        if (ww_ui_contains(event->wheel.mouse_x, event->wheel.mouse_y)) {
            state->dirty = true;
            return true;
        }
        SDL_Keymod mod = SDL_GetModState();
        if (mod & SDL_KMOD_CTRL) {
            double factor = pow(1.1, event->wheel.y);
            adjust_width(state, factor);
        } else if (mod & SDL_KMOD_SHIFT) {
            double step = fmax(state->window_setting.width * 0.05, 1.0);
            adjust_level(state, (double)event->wheel.y * step);
        } else {
            float render_x = 0.0f;
            float render_y = 0.0f;
            window_to_render(state, event->wheel.mouse_x,
                             event->wheel.mouse_y, &render_x, &render_y);
            double factor = pow(1.1, event->wheel.y);
            ww_view_zoom_at(&state->view, render_x, render_y, factor);
            state->fit_to_window = false;
            state->dirty = true;
        }
        return true;
    }

    default:
        return false;
    }
}
