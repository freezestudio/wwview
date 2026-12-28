#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "app.h"
#include "file_dialog.h"
#include "nuklear_ui.h"
#include "../core/cache.h"

typedef struct {
    char        **items;
    size_t        count;
    size_t        capacity;
} file_list;

struct ww_load_task {
    char          *path;
    ww_image      *image;
    ww_error       error;
    SDL_AtomicInt  done;
    bool           keep_state;
    bool           replace_list;
    bool           files_recursive;
    file_list      files;
    char          *directory;
};

static int SDLCALL load_worker(void *data)
{
    ww_load_task *task = data;
    task->error = ww_image_load(task->path, &task->image);
    SDL_SetAtomicInt(&task->done, 1);
    return 0;
}

static char *duplicate_string(const char *text)
{
    if (!text) return NULL;
    size_t length = strlen(text);
    char *copy = malloc(length + 1);
    if (!copy) return NULL;
    memcpy(copy, text, length + 1);
    return copy;
}

static void set_status(ww_app_state *state, const char *text)
{
    if (!state) return;
    snprintf(state->status, sizeof(state->status), "%s", text ? text : "");
}

/* 内部统一使用 '/'，避免 Windows 原生对话框返回的 '\' 影响文件名/目录解析。 */
static char *normalize_path(const char *path)
{
    char *copy = duplicate_string(path);
    if (!copy) return NULL;
    for (char *p = copy; *p; ++p) {
        if (*p == '\\') *p = '/';
    }
    return copy;
}

static void reset_pending(ww_app_state *state)
{
    if (!state) return;
    free(state->pending_path);
    state->pending_path = NULL;
    state->pending_index = 0;
    state->pending_action = WW_PENDING_NONE;
}

static void set_pending(ww_app_state *state, ww_pending_action action,
                        const char *path, size_t index)
{
    if (!state || action == WW_PENDING_NONE) return;
    char *copy = path ? duplicate_string(path) : NULL;
    if (path && !copy) {
        set_status(state, "Out of memory");
        state->dirty = true;
        return;
    }
    reset_pending(state);
    state->pending_action = action;
    state->pending_path = copy;
    state->pending_index = index;
    state->panning = false;
    state->histogram_drag_mode = WW_HISTOGRAM_DRAG_NONE;
    state->dirty = true;
}

static void execute_pending(ww_app_state *state)
{
    ww_pending_action action = state->pending_action;
    char *path = state->pending_path;
    size_t index = state->pending_index;
    state->pending_action = WW_PENDING_NONE;
    state->pending_path = NULL;
    state->pending_index = 0;
    state->dirty = true;

    switch (action) {
    case WW_PENDING_QUIT:
        state->running = false;
        break;
    case WW_PENDING_OPEN_IMAGE:
        if (path) ww_app_open_image(state, path);
        break;
    case WW_PENDING_OPEN_DIRECTORY:
        if (path) ww_app_open_directory(state, path);
        break;
    case WW_PENDING_SWITCH_IMAGE:
        ww_app_switch_to_image(state, index);
        break;
    case WW_PENDING_REPLAY_RECORD:
        ww_app_replay_record(state, index);
        break;
    default:
        break;
    }
    free(path);
}

bool ww_app_has_pending(const ww_app_state *state)
{
    return state && state->pending_action != WW_PENDING_NONE;
}

void ww_app_reload_annotations(ww_app_state *state)
{
    if (!state || !state->image || !state->path) return;
    ww_annotations_load(&state->annotations, state->path);
    if ((state->annotations.image_width != 0 &&
         state->annotations.image_width != state->image->width) ||
        (state->annotations.image_height != 0 &&
         state->annotations.image_height != state->image->height)) {
        state->annotations.source_size_mismatch = true;
    }
    state->annotations.image_width = state->image->width;
    state->annotations.image_height = state->image->height;
    state->annotations.edit_mode = false;
    state->annotation_dragging = false;
    state->annotation_drag_pushed = false;
    state->label_editing = false;
    if (state->window) SDL_StopTextInput(state->window);
    ww_app_rebuild_font(state);
    state->dirty = true;
}

void ww_app_pending_save(ww_app_state *state)
{
    if (!state || state->pending_action == WW_PENDING_NONE) return;
    ww_error error = ww_annotations_save(&state->annotations);
    if (error != WW_OK) {
        snprintf(state->status, sizeof(state->status), "Save failed: %s",
                 ww_error_string(error));
        fprintf(stderr, "annotation save failed: %s\n",
                ww_error_string(error));
        state->dirty = true;
        return;
    }
    execute_pending(state);
}

void ww_app_pending_discard(ww_app_state *state)
{
    if (!state || state->pending_action == WW_PENDING_NONE) return;
    state->annotations.dirty = false;
    if (state->image && state->path) ww_app_reload_annotations(state);
    execute_pending(state);
}

void ww_app_pending_cancel(ww_app_state *state)
{
    if (!state || state->pending_action == WW_PENDING_NONE) return;
    reset_pending(state);
    state->dirty = true;
}

bool ww_app_request_quit(ww_app_state *state)
{
    if (!state) return false;
    if (state->image && state->annotations.dirty) {
        set_pending(state, WW_PENDING_QUIT, NULL, 0);
        return false;
    }
    state->running = false;
    return true;
}

static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    if (backslash && (!slash || backslash > slash)) slash = backslash;
    return slash ? slash + 1 : path;
}

static float window_display_scale(SDL_Window *window)
{
    if (!window) return 1.0f;
    float scale = SDL_GetWindowDisplayScale(window);
    if (!(scale > 0.0f)) scale = SDL_GetWindowPixelDensity(window);
    if (!(scale > 0.0f)) {
        int pixel_width = 0;
        int pixel_height = 0;
        int logical_width = 0;
        int logical_height = 0;
        SDL_GetWindowSizeInPixels(window, &pixel_width, &pixel_height);
        SDL_GetWindowSize(window, &logical_width, &logical_height);
        if (logical_width > 0 && logical_height > 0) {
            scale = (float)pixel_width / (float)logical_width;
        }
    }
    if (!(scale > 0.0f)) scale = 1.0f;
    /* 1.0 以下（缩小的虚拟显示）仍按 1.0 排版，保证文字可读。 */
    if (scale < 1.0f) scale = 1.0f;
    return scale;
}

void ww_app_sync_ui_scale(ww_app_state *state)
{
    if (!state || !state->window || !state->renderer) return;
    float scale = window_display_scale(state->window);
    if (fabsf(scale - state->applied_ui_scale) < 0.001f) return;

    state->applied_ui_scale = scale;
    state->ui_scale = scale;
    ww_font_destroy(state->font);
    state->font = ww_font_create_default(state->renderer, 16.0f * scale);
    ww_app_rebuild_font(state);
    ww_ui_set_scale(scale);
    state->dirty = true;
}

static size_t frame_pixel_count(const ww_image *image)
{
    return image ? (size_t)image->width * image->height : 0;
}

static const uint16_t *frame_pixels(const ww_image *image, uint32_t frame)
{
    if (!image || image->frames == 0) return NULL;
    if (frame >= image->frames) frame = image->frames - 1;
    return image->pixels + (size_t)frame * frame_pixel_count(image);
}

static void compute_frame_stats(ww_app_state *state)
{
    if (!state || !state->image || !state->histogram) return;
    const uint16_t *pixels = frame_pixels(state->image, state->frame_index);
    state->stats = ww_stats_compute(pixels, frame_pixel_count(state->image),
                                    state->image->exclusion,
                                    state->histogram);
    ww_histogram_from_stats(state->histogram, state->stats,
                            &state->histogram_view);
}

static char *directory_of(const char *path)
{
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    if (backslash && (!slash || backslash > slash)) slash = backslash;
    if (!slash) return duplicate_string(".");
    if (slash == path) return duplicate_string("/");
    size_t length = (size_t)(slash - path);
    if (length == 2 && path[1] == ':') {
        char *drive_root = malloc(4);
        if (!drive_root) return NULL;
        drive_root[0] = path[0];
        drive_root[1] = ':';
        drive_root[2] = '/';
        drive_root[3] = 0;
        return drive_root;
    }
    char *directory = malloc(length + 1);
    if (!directory) return NULL;
    memcpy(directory, path, length);
    directory[length] = 0;
    for (size_t i = 0; i < length; ++i) {
        if (directory[i] == '\\') directory[i] = '/';
    }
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

static void free_load_task(ww_load_task *task)
{
    if (!task) return;
    free(task->path);
    ww_image_free(task->image);
    if (task->replace_list) {
        file_list_free(&task->files);
        free(task->directory);
    }
    free(task);
}

static char *join_path(const char *directory, const char *name)
{
    size_t directory_length = strlen(directory);
    size_t name_length = strlen(name);
    bool has_separator = directory_length > 0 &&
        (directory[directory_length - 1] == '/' ||
         directory[directory_length - 1] == '\\');
    size_t separator_length = has_separator ? 0 : 1;
    if (directory_length > SIZE_MAX - name_length - separator_length - 1) {
        return NULL;
    }
    char *path = malloc(directory_length + separator_length + name_length + 1);
    if (!path) return NULL;
    memcpy(path, directory, directory_length);
    size_t position = directory_length;
    if (!has_separator) path[position++] = '/';
    memcpy(path + position, name, name_length + 1);
    for (char *p = path; *p; ++p) {
        if (*p == '\\') *p = '/';
    }
    return path;
}

static SDL_EnumerationResult SDLCALL collect_image_callback(void *userdata,
                                                            const char *dirname,
                                                            const char *fname)
{
    file_list *list = userdata;
    if (!is_image_name(fname)) return SDL_ENUM_CONTINUE;

    char *path = join_path(dirname, fname);
    if (!path) return SDL_ENUM_FAILURE;
    bool appended = file_list_append(list, path);
    free(path);
    return appended ? SDL_ENUM_CONTINUE : SDL_ENUM_FAILURE;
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

/* 目录浏览：递归收集图像，用户选择 ~/datas 这类根目录时也能直接打开。 */
typedef struct {
    file_list *files;
    file_list *directories;
    bool       failed;
} collect_tree_context;

static SDL_EnumerationResult SDLCALL collect_tree_callback(void *userdata,
                                                           const char *dirname,
                                                           const char *fname)
{
    collect_tree_context *context = userdata;
    if (fname[0] == '.') return SDL_ENUM_CONTINUE;

    char *path = join_path(dirname, fname);
    if (!path) {
        context->failed = true;
        return SDL_ENUM_FAILURE;
    }

    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info)) {
        free(path);
        return SDL_ENUM_CONTINUE;
    }

    bool appended = true;
    if (info.type == SDL_PATHTYPE_DIRECTORY) {
        appended = file_list_append(context->directories, path);
    } else if (info.type == SDL_PATHTYPE_FILE && is_image_name(fname)) {
        appended = file_list_append(context->files, path);
    }
    free(path);
    if (!appended) {
        context->failed = true;
        return SDL_ENUM_FAILURE;
    }
    return SDL_ENUM_CONTINUE;
}

#define WW_COLLECT_MAX_FILES 20000
#define WW_COLLECT_MAX_DEPTH 6

static bool collect_images_tree(const char *directory, file_list *files,
                                int depth)
{
    if (depth > WW_COLLECT_MAX_DEPTH ||
        files->count >= WW_COLLECT_MAX_FILES) {
        return true;
    }

    file_list directories = {0};
    collect_tree_context context = { files, &directories, false };
    SDL_EnumerateDirectory(directory, collect_tree_callback, &context);
    if (context.failed) {
        file_list_free(&directories);
        return false;
    }

    bool success = true;
    for (size_t i = 0;
         i < directories.count && files->count < WW_COLLECT_MAX_FILES; ++i) {
        if (!collect_images_tree(directories.items[i], files, depth + 1)) {
            success = false;
            break;
        }
    }
    file_list_free(&directories);
    return success;
}

static bool collect_images_recursive(const char *directory, file_list *list)
{
    *list = (file_list){0};
    if (!collect_images_tree(directory, list, 0)) {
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
    if (!state) return;
    state->text_revision++;
    if (!state->font) return;

    size_t count = state->annotations.count;
    bool with_name = state->path != NULL;
    size_t total = count + (with_name ? 1 : 0);
    const char **labels =
        total > 0 ? malloc(total * sizeof(const char *)) : NULL;
    if (total > 0 && !labels) return;

    for (size_t i = 0; i < count; ++i) {
        labels[i] = state->annotations.shapes[i].label;
    }
    if (with_name) labels[count] = base_name(state->path);
    ww_font_rebuild(state->font, labels, total);
    free(labels);
}

void ww_app_apply_auto_window(ww_app_state *state)
{
    if (!state || !state->image) return;
    state->window_setting =
        ww_window_auto(state->stats, state->image->bits_stored);
    state->interaction.roi_windowed = false;
    state->dicom_window_index = -1;
    ww_app_rebuild_lut(state);
    state->dirty = true;
}

void ww_app_reset_window(ww_app_state *state)
{
    if (!state || !state->image) return;
    state->window_setting =
        ww_window_auto(state->stats, state->image->bits_stored);
    state->interaction.roi_windowed = false;
    state->dicom_window_index = -1;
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
    state->dicom_window_index = -1;
    ww_app_rebuild_lut(state);
    state->dirty = true;
}

bool ww_app_cycle_dicom_window(ww_app_state *state)
{
    if (!state || !state->image || state->image->window_count <= 0) {
        return false;
    }

    int count = state->image->window_count;
    if (count > WW_MAX_WINDOW_PRESETS) count = WW_MAX_WINDOW_PRESETS;
    int next = state->dicom_window_index + 1;
    if (next < 0 || next >= count) next = 0;

    const ww_value_scale *scale = &state->image->scale;
    double level = ww_scale_to_storage(scale,
                                        state->image->window_centers[next]);
    double width = state->image->window_widths[next];
    if (!(width >= 1.0)) width = 1.0;
    width = ww_scale_width_to_storage(scale, width);
    if (!(width >= 1.0)) width = 1.0;

    state->window_setting = (ww_window){ .level = level, .width = width };
    state->dicom_window_index = next;
    state->interaction.roi_windowed = false;
    ww_app_rebuild_lut(state);
    state->dirty = true;
    return true;
}

bool ww_app_apply_roi_window(ww_app_state *state)
{
    if (!state || !state->image || !state->roi_histogram) return false;

    ww_window window;
    const uint16_t *pixels = frame_pixels(state->image, state->frame_index);
    if (!ww_roi_compute_window(pixels, state->image->width,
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
    state->frame_index = 0;
    compute_frame_stats(state);
    state->window_setting =
        ww_window_auto(state->stats, state->image->bits_stored);
    state->invert = false;
    state->linear_filter = false;
    state->voi_mode = state->image->voi_sigmoid ? WW_VOI_SIGMOID
                                                : WW_VOI_DICOM;
    state->dicom_window_index = -1;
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
    state->histogram_drag_mode = WW_HISTOGRAM_DRAG_NONE;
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
    const uint16_t *pixels = frame_pixels(state->image, state->frame_index);
    state->cursor_value = pixels[(size_t)py * state->image->width + px];
    state->cursor_valid = true;
    state->dirty = true;
}

const char *ww_app_display_name(const ww_app_state *state, char *buffer,
                                size_t size)
{
    if (!buffer || size == 0) return "";
    if (!state || !state->path) {
        snprintf(buffer, size, "no image");
        return buffer;
    }

    const char *name = base_name(state->path);
    if (!state->font || !ww_font_can_render(state->font, name)) {
        if (state->file_count > 1) {
            snprintf(buffer, size, "image %zu/%zu", state->file_index + 1,
                     state->file_count);
        } else {
            snprintf(buffer, size, "image");
        }
        return buffer;
    }
    if (state->file_count > 1) {
        snprintf(buffer, size, "%s  [%zu/%zu]", name, state->file_index + 1,
                 state->file_count);
    } else {
        snprintf(buffer, size, "%s", name);
    }
    return buffer;
}

void ww_app_update_title(ww_app_state *state)
{
    if (!state || !state->window) return;

    char title[1024];
    if (state->loading && state->load_task) {
        snprintf(title, sizeof(title), "wwview — loading %s...",
                 base_name(state->load_task->path));
        SDL_SetWindowTitle(state->window, title);
        return;
    }
    if (!state->image) {
        SDL_SetWindowTitle(state->window, "wwview — no image (Ctrl+O to open)");
        return;
    }

    double level = ww_scale_to_modality(&state->image->scale,
                                        state->window_setting.level);
    double width = ww_scale_width_to_modality(&state->image->scale,
                                              state->window_setting.width);
    char frame[32] = "";
    if (state->image->frames > 1) {
        snprintf(frame, sizeof(frame), " — frame %u/%u",
                 state->frame_index + 1, state->image->frames);
    }
    const char *name = base_name(state->path ? state->path : "wwview");
    if (state->file_count > 1) {
        snprintf(title, sizeof(title),
                 "%s [%zu/%zu] — %ux%u %u-bit%s — L %.1f W %.1f — %.0f%%",
                 name, state->file_index + 1, state->file_count,
                 state->image->width, state->image->height,
                 state->image->bits_stored, frame, level, width,
                 state->view.scale * 100.0);
        SDL_SetWindowTitle(state->window, title);
        return;
    }
    snprintf(title, sizeof(title), "%s — %ux%u %u-bit%s — L %.1f W %.1f — %.0f%%",
             base_name(state->path ? state->path : "wwview"),
             state->image->width, state->image->height,
             state->image->bits_stored, frame, level, width,
             state->view.scale * 100.0);
    SDL_SetWindowTitle(state->window, title);
}

static void draw_centered_text(SDL_Renderer *renderer, int width, float y,
                               const char *text)
{
    float text_width = (float)strlen(text) * SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE;
    float x = ((float)width - text_width) * 0.5f;
    if (x < 8.0f) x = 8.0f;
    SDL_RenderDebugText(renderer, x, y, text);
}

void ww_app_render(ww_app_state *state)
{
    if (!state || !state->window || !state->renderer) return;

    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(state->window, &width, &height);

    if (state->image) {
        if (state->fit_to_window) {
            ww_view_fit(&state->view, (double)state->image->width,
                        (double)state->image->height, (double)width,
                        (double)height);
        }

        ww_error error = ww_cpu_renderer_draw(
            state->cpu_renderer, state->image, state->frame_index, state->lut,
            &state->view, width, height, state->linear_filter);
        if (error != WW_OK) {
            fprintf(stderr, "render failed: %s\n", ww_error_string(error));
        }
        ww_overlay_draw(state);
    } else {
        /* 空状态：启动后尚未选择图像。 */
        SDL_SetRenderDrawColor(state->renderer, 16, 16, 16, 255);
        SDL_RenderClear(state->renderer);
        SDL_SetRenderDrawColor(state->renderer, 255, 255, 255, 255);
        draw_centered_text(state->renderer, width, (float)height * 0.42f,
                           "No image loaded");
        draw_centered_text(state->renderer, width, (float)height * 0.42f + 24.0f,
                           "Ctrl+O open image   Ctrl+Shift+O open folder");
        draw_centered_text(state->renderer, width, (float)height * 0.42f + 40.0f,
                           "or drop a .dcm / .tif file here");
        if (state->status[0]) {
            SDL_SetRenderDrawColor(state->renderer, 255, 196, 96, 255);
            draw_centered_text(state->renderer, width,
                               (float)height * 0.42f + 72.0f, state->status);
        }
    }

    ww_ui_render(state->renderer);
    SDL_RenderPresent(state->renderer);
    ww_app_update_title(state);
    state->dirty = false;
}

static const char *skip_dot_prefix(const char *path)
{
    while (path[0] == '.' && path[1] == '/') {
        path += 2;
        while (*path == '/') ++path;
    }
    return path;
}

static bool paths_equal(const char *left, const char *right)
{
    if (!left || !right) return left == right;
    left = skip_dot_prefix(left);
    right = skip_dot_prefix(right);
    while (*left && *right) {
        unsigned char a = (unsigned char)*left++;
        unsigned char b = (unsigned char)*right++;
        if (a == '\\') a = '/';
        if (b == '\\') b = '/';
        if (a != b) return false;
    }
    return *left == 0 && *right == 0;
}

static void update_file_index(ww_app_state *state, const char *path)
{
    if (!path) return;
    for (size_t i = 0; i < state->file_count; ++i) {
        if (paths_equal(state->files[i], path)) {
            state->file_index = i;
            return;
        }
    }
}

static void clamp_file_index(ww_app_state *state)
{
    if (state->file_count == 0) {
        state->file_index = 0;
    } else if (state->file_index >= state->file_count) {
        state->file_index = state->file_count - 1;
    }
}

/* 把上一张图像交还缓存；没有缓存或缓存不可用时直接释放。
 * path 的所有权一并转移，函数返回后不再使用。 */
static void retire_image(ww_app_state *state, char *path, ww_image *image)
{
    if (!image) {
        free(path);
        return;
    }
    if (state->cache && path) {
        /* ww_cache_put 无论成功与否都接管 image 所有权（失败时已释放），
         * 这里不能再次释放，否则缓存分配失败时会二次释放。 */
        ww_cache_put(state->cache, path, image);
    } else {
        ww_image_free(image);
    }
    free(path);
}

/* 命中缓存时直接取走图像，避免重复解码。 */
static ww_image *take_cached_image(ww_app_state *state, const char *path)
{
    if (!state->cache || !path) return NULL;
    ww_image *image = ww_cache_take(state->cache, path);
    if (image) printf("cache hit: %s\n", path);
    return image;
}

static bool apply_loaded_image(ww_app_state *state, ww_image *image,
                               const char *path, bool keep_state)
{
    uint32_t *histogram = malloc(65536 * sizeof(uint32_t));
    uint32_t *roi_histogram = malloc(65536 * sizeof(uint32_t));
    char *new_path = duplicate_string(path);
    if (!histogram || !roi_histogram || !new_path) {
        free(histogram);
        free(roi_histogram);
        free(new_path);
        fprintf(stderr, "out of memory\n");
        return false;
    }

    ww_window previous_window = state->window_setting;
    ww_view previous_view = state->view;
    ww_interaction previous_interaction = state->interaction;
    bool previous_invert = state->invert;
    bool previous_linear = state->linear_filter;
    ww_voi_mode previous_mode = state->voi_mode;
    bool previous_fit = state->fit_to_window;

    free(state->histogram);
    free(state->roi_histogram);
    ww_image *previous_image = state->image;
    char *previous_path = state->path;

    state->histogram = histogram;
    state->roi_histogram = roi_histogram;
    state->image = image;
    state->path = new_path;
    retire_image(state, previous_path, previous_image);
    state->frame_index = 0;
    compute_frame_stats(state);
    state->cursor_valid = false;

    ww_error annotation_error =
        ww_annotations_load(&state->annotations, path);
    if (annotation_error != WW_OK && annotation_error != WW_ERR_IO) {
        fprintf(stderr, "failed to load annotations for %s: %s\n", path,
                ww_error_string(annotation_error));
    }
    if ((state->annotations.image_width != 0 &&
         state->annotations.image_width != image->width) ||
        (state->annotations.image_height != 0 &&
         state->annotations.image_height != image->height)) {
        state->annotations.source_size_mismatch = true;
        fprintf(stderr,
                "annotation size %ux%u differs from image %ux%u; coordinates used as-is, saving disabled\n",
                state->annotations.image_width, state->annotations.image_height,
                image->width, image->height);
    }
    state->dicom_window_index = -1;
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
    state->annotation_dragging = false;
    state->annotation_drag_pushed = false;

    if (keep_state) {
        state->window_setting = previous_window;
        state->view = previous_view;
        state->invert = previous_invert;
        state->linear_filter = previous_linear;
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
        state->linear_filter = false;
        state->voi_mode = image->voi_sigmoid ? WW_VOI_SIGMOID
                                             : WW_VOI_DICOM;
    }
    state->panning = false;
    state->histogram_drag_mode = WW_HISTOGRAM_DRAG_NONE;

    update_file_index(state, path);
    ww_app_rebuild_lut(state);
    state->dirty = true;

    set_status(state, "");
    printf("loaded %s: %ux%u, %u-bit, %u frame(s), range %.0f..%.0f, "
           "p1=%.0f p99=%.0f, L=%.1f W=%.1f\n",
           path, image->width, image->height, image->bits_stored,
           image->frames, state->stats.min_value, state->stats.max_value,
           state->stats.p1, state->stats.p99, state->window_setting.level,
           state->window_setting.width);
    return true;
}

static void replace_file_list(ww_app_state *state, file_list *list,
                              char *directory, bool recursive)
{
    for (size_t i = 0; i < state->file_count; ++i) free(state->files[i]);
    free(state->files);
    free(state->directory);
    state->files = list->items;
    state->file_count = list->count;
    *list = (file_list){0};
    state->directory = directory;
    state->files_recursive = recursive;
    state->files_descending = false;
    state->text_revision++;
    update_file_index(state, state->path);
    clamp_file_index(state);
}

static bool start_async_open(ww_app_state *state, const char *path,
                             file_list *list, char *directory,
                             bool recursive)
{
    if (!state || !path || !list || !directory) return false;
    if (state->loading) {
        set_status(state, "Image load already in progress");
        state->dirty = true;
        return false;
    }

    ww_image *cached = take_cached_image(state, path);
    if (cached) {
        if (!apply_loaded_image(state, cached, path, false)) {
            ww_image_free(cached);
            return false;
        }
        replace_file_list(state, list, directory, recursive);
        if (recursive) {
            char message[96];
            snprintf(message, sizeof(message),
                     "Opened %zu image(s) from folder", state->file_count);
            set_status(state, message);
        }
        state->dirty = true;
        return true;
    }

    ww_load_task *task = calloc(1, sizeof(*task));
    if (!task) {
        set_status(state, "Out of memory");
        state->dirty = true;
        return false;
    }
    task->path = duplicate_string(path);
    if (!task->path) {
        free(task);
        set_status(state, "Out of memory");
        state->dirty = true;
        return false;
    }
    task->keep_state = false;
    task->replace_list = true;
    task->files_recursive = recursive;

    SDL_Thread *thread = SDL_CreateThread(load_worker, "wwview-load", task);
    if (!thread) {
        free(task->path);
        free(task);
        set_status(state, "Could not start image loading");
        state->dirty = true;
        return false;
    }

    task->files = *list;
    *list = (file_list){0};
    task->directory = directory;
    state->load_thread = thread;
    state->load_task = task;
    state->loading = true;
    state->dirty = true;
    printf("loading %s...\n", path);
    return true;
}

static bool open_path_impl(ww_app_state *state, const char *path,
                           bool keep_state)
{
    if (state->image && state->annotations.dirty) {
        set_status(state, "Save annotations first (Ctrl+S) or discard (Ctrl+D)");
        fprintf(stderr, "annotations have unsaved changes; Ctrl+S or discard before switching\n");
        state->dirty = true;
        return false;
    }
    if (state->loading) {
        set_status(state, "Image load already in progress");
        fprintf(stderr, "image load already in progress\n");
        state->dirty = true;
        return false;
    }

    ww_image *image = take_cached_image(state, path);
    ww_error error = WW_OK;
    if (!image) {
        error = ww_image_load(path, &image);
        if (error != WW_OK) {
            set_status(state, ww_error_string(error));
            fprintf(stderr, "failed to load %s: %s\n", path,
                    ww_error_string(error));
            state->dirty = true;
            return false;
        }
    }

    if (!apply_loaded_image(state, image, path, keep_state)) {
        ww_image_free(image);
        set_status(state, "Could not apply the loaded image");
        state->dirty = true;
        return false;
    }
    return true;
}

bool ww_app_open_path(ww_app_state *state, const char *path, bool keep_state)
{
    if (!state || !path) return false;
    char *normalized = normalize_path(path);
    if (!normalized) {
        set_status(state, "Out of memory");
        return false;
    }
    bool opened = open_path_impl(state, normalized, keep_state);
    free(normalized);
    return opened;
}

/* 打开单张图像，并把同目录图像加入切换列表（Prev/Next）。 */
bool ww_app_open_image(ww_app_state *state, const char *path)
{
    if (!state || !path) return false;
    if (state->image && state->annotations.dirty) {
        set_pending(state, WW_PENDING_OPEN_IMAGE, path, 0);
        return false;
    }
    if (state->loading) {
        set_status(state, "Image load already in progress");
        state->dirty = true;
        return false;
    }

    char *normalized = normalize_path(path);
    if (!normalized) {
        set_status(state, "Out of memory");
        return false;
    }
    char *directory = directory_of(normalized);
    if (!directory) {
        free(normalized);
        set_status(state, "Out of memory");
        return false;
    }

    file_list list = {0};
    collect_images(directory, &list);

    if (!start_async_open(state, normalized, &list, directory, false)) {
        free(normalized);
        free(directory);
        file_list_free(&list);
        return false;
    }
    free(normalized);
    return true;
}

static bool open_directory_impl(ww_app_state *state, const char *path)
{
    if (state->image && state->annotations.dirty) {
        set_status(state, "Save annotations first (Ctrl+S) or discard (Ctrl+D)");
        state->dirty = true;
        return false;
    }
    if (state->loading) {
        set_status(state, "Image load already in progress");
        state->dirty = true;
        return false;
    }

    file_list list;
    if (!collect_images_recursive(path, &list)) {
        set_status(state, "No DICOM/TIFF images found in the selected folder");
        fprintf(stderr, "no DICOM/TIFF found in %s\n", path);
        state->dirty = true;
        return false;
    }

    char *directory = duplicate_string(path);
    char *first = list.count > 0 ? duplicate_string(list.items[0]) : NULL;
    if (!directory || !first) {
        free(directory);
        free(first);
        file_list_free(&list);
        set_status(state, "Out of memory");
        state->dirty = true;
        return false;
    }

    if (!start_async_open(state, first, &list, directory, true)) {
        free(first);
        free(directory);
        file_list_free(&list);
        return false;
    }
    free(first);
    return true;
}

bool ww_app_open_directory(ww_app_state *state, const char *path)
{
    if (!state || !path) return false;
    if (state->image && state->annotations.dirty) {
        set_pending(state, WW_PENDING_OPEN_DIRECTORY, path, 0);
        return false;
    }
    char *normalized = normalize_path(path);
    if (!normalized) {
        set_status(state, "Out of memory");
        return false;
    }
    bool opened = open_directory_impl(state, normalized);
    free(normalized);
    return opened;
}

bool ww_app_open_file_dialog(ww_app_state *state)
{
    if (!state || !state->window) return false;
    return ww_dialog_open_file(state->window, state->directory);
}

bool ww_app_open_folder_dialog(ww_app_state *state)
{
    if (!state || !state->window) return false;
    return ww_dialog_open_folder(state->window, state->directory);
}

bool ww_app_open_save_dialog(ww_app_state *state)
{
    if (!state || !state->window || !state->image) return false;

    char *location = NULL;
    if (state->annotations.source_path) {
        location = duplicate_string(state->annotations.source_path);
    } else if (state->path) {
        size_t length = strlen(state->path);
        location = malloc(length + 6);
        if (location) {
            snprintf(location, length + 6, "%s.json", state->path);
        }
    } else if (state->directory) {
        location = join_path(state->directory, "annotations.json");
    } else {
        location = duplicate_string("annotations.json");
    }
    if (!location) {
        set_status(state, "Out of memory");
        state->dirty = true;
        return false;
    }
    bool opened = ww_dialog_save_file(state->window, location);
    free(location);
    if (opened) state->dirty = true;
    return opened;
}

bool ww_app_save_annotations_as(ww_app_state *state, const char *path)
{
    if (!state || !path) return false;
    ww_error error = ww_annotations_save_as(&state->annotations, path);
    if (error != WW_OK) {
        snprintf(state->status, sizeof(state->status), "Save failed: %s",
                 ww_error_string(error));
        fprintf(stderr, "annotation save as failed: %s\n",
                ww_error_string(error));
        state->dirty = true;
        return false;
    }
    snprintf(state->status, sizeof(state->status), "Saved annotations to %s",
             path);
    state->dirty = true;
    return true;
}

void ww_app_poll_dialog(ww_app_state *state)
{
    if (!state) return;

    ww_dialog_kind kind = WW_DIALOG_NONE;
    char *path = NULL;
    if (!ww_dialog_poll(&kind, &path)) return;

    if (!path) {
        set_status(state, "Selection canceled");
        state->dirty = true;
        return;
    }

    if (kind == WW_DIALOG_OPEN_FILE) {
        ww_app_open_image(state, path);
    } else if (kind == WW_DIALOG_OPEN_FOLDER) {
        ww_app_open_directory(state, path);
    } else if (kind == WW_DIALOG_SAVE_FILE) {
        ww_app_save_annotations_as(state, path);
    }
    free(path);
    state->dirty = true;
}

static bool start_async_load(ww_app_state *state, const char *path)
{
    if (!state || state->loading || !path) return false;

    ww_image *cached = take_cached_image(state, path);
    if (cached) {
        if (!apply_loaded_image(state, cached, path, true)) {
            ww_image_free(cached);
            return false;
        }
        return true;
    }

    ww_load_task *task = calloc(1, sizeof(*task));
    if (!task) {
        set_status(state, "Out of memory");
        state->dirty = true;
        return false;
    }
    task->path = duplicate_string(path);
    if (!task->path) {
        free(task);
        set_status(state, "Out of memory");
        state->dirty = true;
        return false;
    }
    task->keep_state = true;

    SDL_Thread *thread =
        SDL_CreateThread(load_worker, "wwview-load", task);
    if (!thread) {
        free(task->path);
        free(task);
        set_status(state, "Could not start image loading");
        state->dirty = true;
        return false;
    }

    state->load_thread = thread;
    state->load_task = task;
    state->loading = true;
    state->dirty = true;
    printf("loading %s...\n", path);
    return true;
}

void ww_app_poll_load(ww_app_state *state)
{
    if (!state || !state->loading || !state->load_task) return;
    if (!SDL_GetAtomicInt(&state->load_task->done)) return;

    SDL_WaitThread(state->load_thread, NULL);
    state->load_thread = NULL;

    ww_load_task *task = state->load_task;
    state->load_task = NULL;
    state->loading = false;

    if (task->error != WW_OK) {
        fprintf(stderr, "failed to load %s: %s\n", task->path,
                ww_error_string(task->error));
        set_status(state, ww_error_string(task->error));
        ww_image_free(task->image);
        task->image = NULL;
    } else if (state->annotations.dirty) {
        fprintf(stderr,
                "annotations changed during load; keeping current image\n");
        set_status(state,
                   "Annotations changed during load — kept current image");
        ww_image_free(task->image);
        task->image = NULL;
    } else if (!apply_loaded_image(state, task->image, task->path,
                                   task->keep_state)) {
        ww_image_free(task->image);
        task->image = NULL;
        set_status(state, "Could not apply the loaded image");
    } else {
        task->image = NULL; /* 所有权已转交给 state->image */
        if (task->replace_list) {
            replace_file_list(state, &task->files, task->directory,
                              task->files_recursive);
            task->directory = NULL;
            if (task->files_recursive) {
                char message[96];
                snprintf(message, sizeof(message),
                         "Opened %zu image(s) from folder", state->file_count);
                set_status(state, message);
            }
        }
    }

    free_load_task(task);
    state->dirty = true;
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
    record.frame = state->frame_index;
    record.window = state->window_setting;
    record.scale = state->image->scale;
    record.window_modality.level =
        ww_scale_to_modality(&state->image->scale, record.window.level);
    record.window_modality.width =
        ww_scale_width_to_modality(&state->image->scale, record.window.width);
    record.image_name = duplicate_string(base_name(state->path));
    record.image_path = duplicate_string(state->path);
    if (state->image->modality_unit[0]) {
        snprintf(record.modality_unit, sizeof(record.modality_unit), "%s",
                 state->image->modality_unit);
    }

    if (!record.image_name || !record.image_path) {
        ww_roi_record_release(&record);
        return false;
    }

    if (!append_record(state, &record)) {
        ww_roi_record_release(&record);
        return false;
    }
    ww_roi_record_release(&record);
    state->dirty = true;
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
    state->dirty = true;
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
        if (imported > 0) state->dirty = true;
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

    if (!state->path || !paths_equal(record->image_path, state->path)) {
        if (state->annotations.dirty) {
            set_pending(state, WW_PENDING_REPLAY_RECORD, NULL, index);
            return false;
        }
        bool found = false;
        for (size_t i = 0; i < state->file_count; ++i) {
            if (paths_equal(state->files[i], record->image_path)) {
                found = ww_app_open_path(state, state->files[i], true);
                break;
            }
        }
        if (!found) {
            found = ww_app_open_path(state, record->image_path, true);
        }
        if (!found) return false;
    }

    if (record->frame < state->image->frames) {
        state->frame_index = record->frame;
        compute_frame_stats(state);
    }
    state->cursor_valid = false;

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
    state->dicom_window_index = -1;

    ww_app_rebuild_lut(state);
    state->dirty = true;
    printf("replayed ROI #%u from %s\n", record->id,
           record->image_name ? record->image_name : record->image_path);
    return true;
}

bool ww_app_switch_frame(ww_app_state *state, int delta)
{
    if (!state || !state->image || state->image->frames <= 1) return false;
    int64_t count = (int64_t)state->image->frames;
    int64_t index = ((int64_t)state->frame_index + delta) % count;
    if (index < 0) index += count;
    if ((uint32_t)index == state->frame_index) return false;

    state->frame_index = (uint32_t)index;
    compute_frame_stats(state);
    state->interaction.roi_windowed = false;
    state->cursor_valid = false;
    state->dirty = true;
    printf("frame %u/%u\n", state->frame_index + 1, state->image->frames);
    return true;
}

const char *ww_app_file_label(const ww_app_state *state, size_t index)
{
    if (!state || index >= state->file_count || !state->files[index]) return "";
    const char *path = state->files[index];
    if (state->files_recursive && state->directory) {
        size_t length = strlen(state->directory);
        while (length > 0 && state->directory[length - 1] == '/') --length;
        if (length > 0 && !strncmp(path, state->directory, length) &&
            path[length] == '/') {
            return path + length + 1;
        }
    }
    return base_name(path);
}

static void sort_state_files(ww_app_state *state)
{
    if (state->file_count > 1) {
        qsort(state->files, state->file_count, sizeof(char *), compare_paths);
        if (state->files_descending) {
            for (size_t i = 0; i < state->file_count / 2; ++i) {
                char *swap = state->files[i];
                state->files[i] = state->files[state->file_count - 1 - i];
                state->files[state->file_count - 1 - i] = swap;
            }
        }
    }
    update_file_index(state, state->path);
    clamp_file_index(state);
}

void ww_app_toggle_image_sort(ww_app_state *state)
{
    if (!state || state->file_count <= 1) return;
    state->files_descending = !state->files_descending;
    sort_state_files(state);
    set_status(state, state->files_descending ? "Images sorted Z-A"
                                              : "Images sorted A-Z");
    state->text_revision++;
    state->dirty = true;
}

bool ww_app_refresh_image_list(ww_app_state *state)
{
    if (!state || !state->directory) {
        if (state) {
            set_status(state, "No folder to refresh");
            state->dirty = true;
        }
        return false;
    }

    file_list list;
    bool has_list = state->files_recursive
        ? collect_images_recursive(state->directory, &list)
        : collect_images(state->directory, &list);
    if (!has_list) {
        set_status(state, "No DICOM/TIFF images found in the current folder");
        state->dirty = true;
        return false;
    }

    for (size_t i = 0; i < state->file_count; ++i) free(state->files[i]);
    free(state->files);
    state->files = list.items;
    state->file_count = list.count;
    sort_state_files(state);

    char message[96];
    snprintf(message, sizeof(message), "Images refreshed: %zu file(s)",
             state->file_count);
    set_status(state, message);
    state->text_revision++;
    state->dirty = true;
    return true;
}

bool ww_app_switch_to_image(ww_app_state *state, size_t index)
{
    if (!state || index >= state->file_count) return false;
    if (state->loading) {
        set_status(state, "Image load already in progress");
        fprintf(stderr, "image load already in progress\n");
        state->dirty = true;
        return false;
    }
    if (index == state->file_index && state->image) return false;
    if (state->annotations.dirty) {
        set_pending(state, WW_PENDING_SWITCH_IMAGE, NULL, index);
        return false;
    }
    return start_async_load(state, state->files[index]);
}

bool ww_app_switch_image(ww_app_state *state, int delta)
{
    if (!state || state->file_count == 0) return false;
    int64_t count = (int64_t)state->file_count;
    int64_t index = ((int64_t)state->file_index + delta) % count;
    if (index < 0) index += count;
    return ww_app_switch_to_image(state, (size_t)index);
}

static void free_state(ww_app_state *state)
{
    if (state->load_thread) {
        SDL_WaitThread(state->load_thread, NULL);
        state->load_thread = NULL;
    }
    if (state->load_task) {
        free_load_task(state->load_task);
        state->load_task = NULL;
    }
    free(state->histogram);
    free(state->roi_histogram);
    reset_pending(state);
    free(state->path);
    free(state->directory);
    for (size_t i = 0; i < state->file_count; ++i) free(state->files[i]);
    free(state->files);
    ww_roi_records_release(state->records, state->record_count);
    ww_annotations_free(&state->annotations);
    ww_font_destroy(state->font);
    state->font = NULL;
    ww_image_free(state->image);
    ww_cache_destroy(state->cache);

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
    state->cache = NULL;
}

/* 启动时的浏览起点：优先 ~/datas，其次用户主目录。 */
static char *default_browse_directory(void)
{
    const char *home = SDL_GetUserFolder(SDL_FOLDER_HOME);
    if (!home) return duplicate_string(".");

    size_t length = strlen(home);
    char *candidate = malloc(length + 7);
    if (!candidate) return duplicate_string(home);
    snprintf(candidate, length + 7, "%s/datas", home);

    SDL_PathInfo info;
    if (SDL_GetPathInfo(candidate, &info) &&
        info.type == SDL_PATHTYPE_DIRECTORY) {
        return candidate;
    }
    free(candidate);
    return duplicate_string(home);
}

int ww_app_run(const char *path)
{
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
    state.show_annotations = true;
    state.show_labels = true;
    state.cache = ww_cache_create(4, 512u * 1024u * 1024u);
    if (!state.cache) fprintf(stderr, "image cache unavailable; loading each file\n");
    ww_annotations_init(&state.annotations);
    if (!ww_ui_init(window, renderer)) {
        fprintf(stderr, "Nuklear UI init failed: %s\n", SDL_GetError());
    }
    ww_app_sync_ui_scale(&state);

    ww_error error = ww_cpu_renderer_create(renderer, &state.cpu_renderer);
    if (error != WW_OK) {
        fprintf(stderr, "renderer create failed: %s\n", ww_error_string(error));
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    /* 没有参数时保持空状态启动；有参数时仍支持文件或目录。 */
    state.directory = default_browse_directory();

    if (path) {
        SDL_PathInfo info;
        if (SDL_GetPathInfo(path, &info)) {
            if (info.type == SDL_PATHTYPE_DIRECTORY) {
                ww_app_open_directory(&state, path);
            } else {
                ww_app_open_image(&state, path);
            }
        } else {
            set_status(&state, "File not found");
            fprintf(stderr, "file not found: %s\n", path);
        }
    }

    state.dirty = true;
    ww_app_render(&state);

    /* 第一帧渲染时 UI 尚未 build，确保随后至少再渲染一次。 */
    bool needs_render = true;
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
        ww_app_sync_ui_scale(&state);
        ww_app_poll_load(&state);
        ww_app_poll_dialog(&state);
        if (ww_ui_build(&state)) state.dirty = true;
        if (state.dirty || needs_render) {
            ww_app_render(&state);
            needs_render = false;
        } else {
            ww_ui_discard_frame();
        }
    }

    ww_dialog_shutdown();
    ww_ui_shutdown();
    free_state(&state);
    ww_cpu_renderer_destroy(state.cpu_renderer);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
