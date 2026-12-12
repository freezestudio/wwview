#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "app.h"
#include "nuklear_ui.h"

typedef struct {
    char        **items;
    size_t        count;
    size_t        capacity;
} file_list;

static char *duplicate_string(const char *text)
{
    if (!text) return NULL;
    size_t length = strlen(text);
    char *copy = malloc(length + 1);
    if (!copy) return NULL;
    memcpy(copy, text, length + 1);
    return copy;
}

static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static char *directory_of(const char *path)
{
    const char *slash = strrchr(path, '/');
    if (!slash) return duplicate_string(".");
    if (slash == path) return duplicate_string("/");
    size_t length = (size_t)(slash - path);
    char *directory = malloc(length + 1);
    if (!directory) return NULL;
    memcpy(directory, path, length);
    directory[length] = 0;
    return directory;
}

static bool is_image_name(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    return !SDL_strcasecmp(dot, ".dcm") || !SDL_strcasecmp(dot, ".dicom") ||
           !SDL_strcasecmp(dot, ".tif") || !SDL_strcasecmp(dot, ".tiff");
}

static bool file_list_append(file_list *list, const char *path)
{
    if (list->count == list->capacity) {
        size_t capacity = list->capacity ? list->capacity * 2 : 16;
        char **items = realloc(list->items, capacity * sizeof(char *));
        if (!items) return false;
        list->items = items;
        list->capacity = capacity;
    }
    list->items[list->count] = duplicate_string(path);
    if (!list->items[list->count]) return false;
    ++list->count;
    return true;
}

static void file_list_free(file_list *list)
{
    if (!list) return;
    for (size_t i = 0; i < list->count; ++i) free(list->items[i]);
    free(list->items);
    *list = (file_list){0};
}

static SDL_EnumerationResult SDLCALL collect_image_callback(void *userdata,
                                                            const char *dirname,
                                                            const char *fname)
{
    file_list *list = userdata;
    if (!is_image_name(fname)) return SDL_ENUM_CONTINUE;

    char path[4096];
    size_t length = strlen(dirname);
    if (length > 0 && dirname[length - 1] == '/') {
        snprintf(path, sizeof(path), "%s%s", dirname, fname);
    } else {
        snprintf(path, sizeof(path), "%s/%s", dirname, fname);
    }

    if (!file_list_append(list, path)) return SDL_ENUM_FAILURE;
    return SDL_ENUM_CONTINUE;
}

static int compare_paths(const void *left, const void *right)
{
    return strcmp(*(const char *const *)left, *(const char *const *)right);
}

static bool collect_images(const char *directory, file_list *list)
{
    *list = (file_list){0};
    if (!SDL_EnumerateDirectory(directory, collect_image_callback, list)) {
        file_list_free(list);
        return false;
    }
    if (list->count > 1) {
        qsort(list->items, list->count, sizeof(char *), compare_paths);
    }
    return list->count > 0;
}

void ww_app_rebuild_lut(ww_app_state *state)
{
    if (!state || !state->image) return;
    ww_lut_build(state->image, state->window_setting, state->voi_mode,
                 state->invert, state->lut);
}

void ww_app_rebuild_font(ww_app_state *state)
{
    if (!state || !state->font) return;

    size_t count = state->annotations.count;
    const char **labels = count > 0
        ? malloc(count * sizeof(const char *))
        : NULL;
    if (count > 0 && !labels) return;

    for (size_t i = 0; i < count; ++i) {
        labels[i] = state->annotations.shapes[i].label;
    }
    ww_font_rebuild(state->font, labels, count);
    free(labels);
}

void ww_app_apply_auto_window(ww_app_state *state)
{
    if (!state || !state->image) return;
    state->window_setting =
        ww_window_auto(state->stats, state->image->bits_stored);
    state->interaction.roi_windowed = false;
    ww_app_rebuild_lut(state);
    state->dirty = true;
}

void ww_app_reset_window(ww_app_state *state)
{
    if (!state || !state->image) return;
    state->window_setting =
        ww_window_auto(state->stats, state->image->bits_stored);
    state->interaction.roi_windowed = false;
    ww_app_rebuild_lut(state);
    state->dirty = true;
}

void ww_app_apply_preset(ww_app_state *state, size_t index)
{
    if (!state || !state->image) return;
    const ww_preset *preset = ww_window_preset(index);
    if (!preset) return;
    state->window_setting = ww_window_from_preset(state->stats, preset);
    state->interaction.roi_windowed = false;
    ww_app_rebuild_lut(state);
    state->dirty = true;
}

bool ww_app_apply_roi_window(ww_app_state *state)
{
    if (!state || !state->image || !state->roi_histogram) return false;

    ww_window window;
    if (!ww_roi_compute_window(state->image->pixels, state->image->width,
                               state->image->height, state->interaction.roi,
                               state->image->exclusion,
                               state->image->bits_stored,
                               state->roi_histogram, &window)) {
        return false;
    }

    state->window_setting = window;
    state->interaction.roi_windowed = true;
    ww_app_rebuild_lut(state);
    state->dirty = true;
    return true;
}

void ww_app_clear_roi(ww_app_state *state)
{
    if (!state) return;
    state->interaction.roi_active = false;
    state->interaction.roi_done = false;
    state->interaction.roi_windowed = false;
    state->interaction.roi_dirty = false;
    state->interaction.roi = (ww_rect){0};
    state->dirty = true;
}

void ww_app_reset(ww_app_state *state)
{
    if (!state || !state->image) return;
    state->window_setting =
        ww_window_auto(state->stats, state->image->bits_stored);
    state->invert = false;
    state->voi_mode = WW_VOI_DICOM;
    state->view.rotation = 0;
    state->view.flip_horizontal = false;
    state->view.flip_vertical = false;
    state->fit_to_window = true;
    state->interaction.roi_active = false;
    state->interaction.roi_done = false;
    state->interaction.roi_windowed = false;
    state->interaction.roi_dirty = false;
    state->interaction.roi = (ww_rect){0};
    state->interaction.window_dragging = false;
    state->panning = false;
    ww_app_rebuild_lut(state);
    state->dirty = true;
}

void ww_app_update_cursor(ww_app_state *state, float screen_x, float screen_y)
{
    if (!state || !state->image) return;

    double image_x = 0.0;
    double image_y = 0.0;
    ww_view_screen_to_image(&state->view, state->image->width,
                            state->image->height, screen_x, screen_y,
                            &image_x, &image_y);

    if (image_x < 0.0 || image_y < 0.0 ||
        image_x >= (double)state->image->width ||
        image_y >= (double)state->image->height) {
        state->cursor_valid = false;
        state->dirty = true;
        return;
    }

    uint32_t px = (uint32_t)image_x;
    uint32_t py = (uint32_t)image_y;
    state->cursor_image_x = image_x;
    state->cursor_image_y = image_y;
    state->cursor_value =
        state->image->pixels[(size_t)py * state->image->width + px];
    state->cursor_valid = true;
    state->dirty = true;
}

void ww_app_update_title(ww_app_state *state)
{
    if (!state || !state->window) return;

    char title[1024];
    if (!state->image) {
        SDL_SetWindowTitle(state->window, "wwview");
        return;
    }

    double level = ww_scale_to_modality(&state->image->scale,
                                        state->window_setting.level);
    double width = ww_scale_width_to_modality(&state->image->scale,
                                              state->window_setting.width);
    snprintf(title, sizeof(title), "%s — %ux%u %u-bit — L %.1f W %.1f — %.0f%%",
             base_name(state->path ? state->path : "wwview"),
             state->image->width, state->image->height,
             state->image->bits_stored, level, width,
             state->view.scale * 100.0);
    SDL_SetWindowTitle(state->window, title);
}

void ww_app_render(ww_app_state *state)
{
    if (!state || !state->window || !state->renderer || !state->image) return;

    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(state->window, &width, &height);

    if (state->fit_to_window) {
        ww_view_fit(&state->view, (double)state->image->width,
                    (double)state->image->height, (double)width,
                    (double)height);
    }

    ww_error error = ww_cpu_renderer_draw(state->cpu_renderer, state->image,
                                          state->lut, &state->view, width,
                                          height);
    if (error != WW_OK) {
        fprintf(stderr, "render failed: %s\n", ww_error_string(error));
    }

    ww_overlay_draw(state);
    ww_ui_render(state->renderer);
    SDL_RenderPresent(state->renderer);
    ww_app_update_title(state);
    state->dirty = false;
}

static void update_file_index(ww_app_state *state, const char *path)
{
    for (size_t i = 0; i < state->file_count; ++i) {
        if (!strcmp(state->files[i], path)) {
            state->file_index = i;
            return;
        }
    }
}

bool ww_app_open_path(ww_app_state *state, const char *path, bool keep_state)
{
    if (!state || !path) return false;
    if (keep_state && state->annotations.dirty) {
        fprintf(stderr, "annotations have unsaved changes; Ctrl+S or discard before switching\n");
        return false;
    }

    ww_image *image = NULL;
    ww_error error = ww_image_load(path, &image);
    if (error != WW_OK) {
        fprintf(stderr, "failed to load %s: %s\n", path, ww_error_string(error));
        return false;
    }

    uint32_t *histogram = malloc(65536 * sizeof(uint32_t));
    uint32_t *roi_histogram = malloc(65536 * sizeof(uint32_t));
    char *new_path = duplicate_string(path);
    if (!histogram || !roi_histogram || !new_path) {
        free(histogram);
        free(roi_histogram);
        free(new_path);
        ww_image_free(image);
        fprintf(stderr, "out of memory\n");
        return false;
    }

    ww_window previous_window = state->window_setting;
    ww_view previous_view = state->view;
    ww_interaction previous_interaction = state->interaction;
    bool previous_invert = state->invert;
    ww_voi_mode previous_mode = state->voi_mode;
    bool previous_fit = state->fit_to_window;

    free(state->histogram);
    free(state->roi_histogram);
    ww_image_free(state->image);
    free(state->path);

    state->histogram = histogram;
    state->roi_histogram = roi_histogram;
    state->image = image;
    state->path = new_path;
    state->stats = ww_stats_compute(image->pixels,
                                    (size_t)image->width * image->height,
                                    image->exclusion, state->histogram);
    ww_histogram_from_stats(state->histogram, state->stats,
                            &state->histogram_view);
    state->cursor_valid = false;

    ww_error annotation_error =
        ww_annotations_load(&state->annotations, path);
    if (annotation_error != WW_OK && annotation_error != WW_ERR_IO) {
        fprintf(stderr, "failed to load annotations for %s: %s\n", path,
                ww_error_string(annotation_error));
    }
    if (state->annotations.count > 0 &&
        ((state->annotations.image_width != 0 &&
          state->annotations.image_width != image->width) ||
         (state->annotations.image_height != 0 &&
          state->annotations.image_height != image->height))) {
        fprintf(stderr,
                "annotation size %ux%u differs from image %ux%u; coordinates used as-is\n",
                state->annotations.image_width, state->annotations.image_height,
                image->width, image->height);
    }
    state->annotations.image_width = image->width;
    state->annotations.image_height = image->height;
    if (state->annotations.count > 0) {
        printf("loaded %u annotation shape(s) from %s\n",
               state->annotations.count,
               state->annotations.source_path ? state->annotations.source_path
                                              : "?");
    }
    state->annotations.selected_index = -1;
    state->annotations.edit_mode = false;
    ww_app_rebuild_font(state);
    state->show_annotations = true;
    state->show_labels = true;
    state->annotation_dragging = false;
    state->annotation_drag_pushed = false;

    if (keep_state) {
        state->window_setting = previous_window;
        state->view = previous_view;
        state->invert = previous_invert;
        state->voi_mode = previous_mode;
        state->fit_to_window = previous_fit;
        state->interaction = previous_interaction;
        state->interaction.roi_active = false;
        state->interaction.roi_windowed = false;
        state->interaction.roi_dirty = false;
        state->interaction.window_dragging = false;

        double maximum = ww_image_max_value(image->bits_stored);
        if (state->window_setting.width < 1.0) {
            state->window_setting.width = 1.0;
        }
        if (state->window_setting.width > maximum) {
            state->window_setting.width = maximum;
        }
    } else {
        state->window_setting =
            ww_window_auto(state->stats, image->bits_stored);
        state->view = (ww_view){ .scale = 1.0 };
        state->interaction = (ww_interaction){0};
        state->fit_to_window = true;
        state->invert = false;
        state->voi_mode = WW_VOI_DICOM;
    }
    state->panning = false;

    update_file_index(state, path);
    ww_app_rebuild_lut(state);
    state->dirty = true;

    printf("loaded %s: %ux%u, %u-bit, range %.0f..%.0f, p1=%.0f p99=%.0f, "
           "L=%.1f W=%.1f\n",
           path, image->width, image->height, image->bits_stored,
           state->stats.min_value, state->stats.max_value, state->stats.p1,
           state->stats.p99, state->window_setting.level,
           state->window_setting.width);
    return true;
}

static bool ensure_record_capacity(ww_app_state *state, size_t needed)
{
    if (needed <= state->record_capacity) return true;
    size_t capacity = state->record_capacity ? state->record_capacity * 2 : 8;
    while (capacity < needed) capacity *= 2;
    ww_roi_record *records =
        realloc(state->records, capacity * sizeof(ww_roi_record));
    if (!records) return false;
    state->records = records;
    state->record_capacity = capacity;
    return true;
}

static bool append_record(ww_app_state *state, const ww_roi_record *source)
{
    if (!ensure_record_capacity(state, state->record_count + 1)) return false;
    ww_roi_record *destination = &state->records[state->record_count];
    if (!ww_roi_record_copy(destination, source)) return false;
    destination->id = state->next_record_id++;
    ++state->record_count;
    return true;
}

bool ww_app_record_roi(ww_app_state *state)
{
    if (!state || !state->image || !state->interaction.roi_done) return false;

    ww_rect rect = ww_roi_clip(state->interaction.roi, state->image->width,
                               state->image->height);
    if (rect.width < 4.0 || rect.height < 4.0) return false;

    ww_roi_record record = {0};
    record.rect = rect;
    record.window = state->window_setting;
    record.scale = state->image->scale;
    record.window_modality.level =
        ww_scale_to_modality(&state->image->scale, record.window.level);
    record.window_modality.width =
        ww_scale_width_to_modality(&state->image->scale, record.window.width);
    record.image_name = duplicate_string(base_name(state->path));
    record.image_path = duplicate_string(state->path);

    if (!record.image_name || !record.image_path) {
        ww_roi_record_release(&record);
        return false;
    }

    if (!append_record(state, &record)) {
        ww_roi_record_release(&record);
        return false;
    }
    ww_roi_record_release(&record);
    printf("recorded ROI #%u: %.0fx%.0f at %.0f,%.0f, L=%.1f W=%.1f\n",
           state->records[state->record_count - 1].id, rect.width, rect.height,
           rect.x, rect.y, record.window.level, record.window.width);
    return true;
}

void ww_app_clear_records(ww_app_state *state)
{
    if (!state) return;
    ww_roi_records_release(state->records, state->record_count);
    state->records = NULL;
    state->record_count = 0;
    state->record_capacity = 0;
    state->next_record_id = 1;
}

static char *record_file_path(const ww_app_state *state)
{
    const char *directory = state->directory;
    char *temporary = NULL;
    if (!directory && state->path) {
        temporary = directory_of(state->path);
        directory = temporary;
    }
    if (!directory) directory = ".";

    size_t length = strlen(directory) + strlen("/roi_records.json") + 1;
    char *path = malloc(length);
    if (path) snprintf(path, length, "%s/roi_records.json", directory);
    free(temporary);
    return path;
}

bool ww_app_export_records(ww_app_state *state)
{
    if (!state) return false;
    char *path = record_file_path(state);
    if (!path) return false;
    ww_error error = ww_roi_records_save(path, state->records,
                                         state->record_count);
    if (error == WW_OK) {
        printf("exported %zu ROI record(s) to %s\n", state->record_count, path);
    } else {
        fprintf(stderr, "export failed: %s\n", ww_error_string(error));
    }
    free(path);
    return error == WW_OK;
}

bool ww_app_import_records(ww_app_state *state)
{
    if (!state) return false;
    char *path = record_file_path(state);
    if (!path) return false;

    ww_roi_record *loaded = NULL;
    size_t count = 0;
    ww_error error = ww_roi_records_load(path, &loaded, &count);
    if (error == WW_OK) {
        size_t imported = 0;
        for (size_t i = 0; i < count; ++i) {
            if (append_record(state, &loaded[i])) ++imported;
        }
        printf("imported %zu/%zu ROI record(s) from %s\n", imported, count,
               path);
    } else {
        fprintf(stderr, "import failed: %s\n", ww_error_string(error));
    }
    ww_roi_records_release(loaded, count);
    free(path);
    return error == WW_OK;
}

bool ww_app_replay_record(ww_app_state *state, size_t index)
{
    if (!state || index >= state->record_count) return false;
    const ww_roi_record *record = &state->records[index];
    if (!record->image_path) return false;

    if (!state->path || strcmp(record->image_path, state->path)) {
        bool found = false;
        for (size_t i = 0; i < state->file_count; ++i) {
            if (!strcmp(state->files[i], record->image_path)) {
                found = ww_app_open_path(state, state->files[i], true);
                break;
            }
        }
        if (!found) {
            found = ww_app_open_path(state, record->image_path, true);
        }
        if (!found) return false;
    }

    state->interaction.roi = record->rect;
    state->interaction.roi_active = false;
    state->interaction.roi_done = true;
    state->interaction.roi_windowed = false;
    state->interaction.roi_dirty = false;

    double slope = state->image->scale.slope;
    double intercept = state->image->scale.intercept;
    double offset = state->image->scale.storage_offset;
    bool same_scale = fabs(record->scale.slope - slope) < 1e-9 &&
                      fabs(record->scale.intercept - intercept) < 1e-9 &&
                      fabs(record->scale.storage_offset - offset) < 1e-9;

    if (same_scale) {
        state->window_setting = record->window;
    } else {
        state->window_setting.level =
            ww_scale_to_storage(&state->image->scale,
                                record->window_modality.level);
        state->window_setting.width =
            ww_scale_width_to_storage(&state->image->scale,
                                      record->window_modality.width);
    }

    double maximum = ww_image_max_value(state->image->bits_stored);
    if (state->window_setting.width < 1.0) state->window_setting.width = 1.0;
    if (state->window_setting.width > maximum) {
        state->window_setting.width = maximum;
    }

    ww_app_rebuild_lut(state);
    state->dirty = true;
    printf("replayed ROI #%u from %s\n", record->id,
           record->image_name ? record->image_name : record->image_path);
    return true;
}

bool ww_app_switch_image(ww_app_state *state, int delta)
{
    if (!state || state->file_count == 0) return false;
    int64_t count = (int64_t)state->file_count;
    int64_t index = ((int64_t)state->file_index + delta) % count;
    if (index < 0) index += count;
    if ((size_t)index == state->file_index) return false;
    return ww_app_open_path(state, state->files[index], true);
}

static void free_state(ww_app_state *state)
{
    free(state->histogram);
    free(state->roi_histogram);
    free(state->path);
    free(state->directory);
    for (size_t i = 0; i < state->file_count; ++i) free(state->files[i]);
    free(state->files);
    ww_roi_records_release(state->records, state->record_count);
    ww_annotations_free(&state->annotations);
    ww_font_destroy(state->font);
    state->font = NULL;
    ww_image_free(state->image);

    state->histogram = NULL;
    state->roi_histogram = NULL;
    state->path = NULL;
    state->directory = NULL;
    state->files = NULL;
    state->file_count = 0;
    state->records = NULL;
    state->record_count = 0;
    state->record_capacity = 0;
    state->image = NULL;
}

int ww_app_run(const char *path)
{
    char default_path[4096];
    if (!path) {
        const char *home = getenv("HOME");
        if (!home) {
            fprintf(stderr, "usage: wwview <file|dir>\n");
            return 2;
        }
        snprintf(default_path, sizeof(default_path), "%s/data", home);
        path = default_path;
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window *window = SDL_CreateWindow(
        "wwview", 1280, 800, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_Renderer *renderer = SDL_CreateRenderer(window, NULL);
    if (!renderer) {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);

    ww_app_state state = {0};
    state.window = window;
    state.renderer = renderer;
    state.running = true;
    state.next_record_id = 1;
    ww_annotations_init(&state.annotations);
    state.font = ww_font_create_default(renderer, 16.0f);
    if (!ww_ui_init(window, renderer)) {
        fprintf(stderr, "Nuklear UI init failed: %s\n", SDL_GetError());
    }

    ww_error error = ww_cpu_renderer_create(renderer, &state.cpu_renderer);
    if (error != WW_OK) {
        fprintf(stderr, "renderer create failed: %s\n", ww_error_string(error));
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    SDL_PathInfo info;
    bool is_directory = SDL_GetPathInfo(path, &info) &&
                        info.type == SDL_PATHTYPE_DIRECTORY;
    const char *load_path = path;

    if (is_directory) {
        state.directory = duplicate_string(path);
        file_list list;
        if (!collect_images(path, &list)) {
            fprintf(stderr, "no DICOM/TIFF found in %s\n", path);
            free_state(&state);
            ww_cpu_renderer_destroy(state.cpu_renderer);
            SDL_DestroyRenderer(renderer);
            SDL_DestroyWindow(window);
            SDL_Quit();
            return 1;
        }
        state.files = list.items;
        state.file_count = list.count;
        state.file_index = 0;
        load_path = state.files[0];
    } else {
        state.directory = directory_of(path);
        file_list list;
        if (state.directory && collect_images(state.directory, &list)) {
            state.files = list.items;
            state.file_count = list.count;
            update_file_index(&state, path);
        }
    }

    if (!ww_app_open_path(&state, load_path, false)) {
        free_state(&state);
        ww_cpu_renderer_destroy(state.cpu_renderer);
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    ww_app_update_title(&state);

    while (state.running) {
        ww_ui_input_begin();

        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, 16)) {
            do {
                ww_ui_handle_event(&event);
                ww_input_handle_event(&state, &event);
            } while (SDL_PollEvent(&event));
        }

        ww_ui_input_end();
        if (ww_ui_build(&state)) state.dirty = true;
        if (state.dirty) ww_app_render(&state);
    }

    ww_ui_shutdown();
    free_state(&state);
    ww_cpu_renderer_destroy(state.cpu_renderer);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
