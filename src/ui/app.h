#ifndef WW_APP_H
#define WW_APP_H

#include <stdbool.h>
#include <stdint.h>

#include <SDL3/SDL.h>

#include <ww/ww.h>

#include "font.h"

typedef struct ww_load_task ww_load_task;
typedef struct ww_cache ww_cache;

typedef enum {
    WW_PENDING_NONE = 0,
    WW_PENDING_QUIT,
    WW_PENDING_OPEN_IMAGE,
    WW_PENDING_OPEN_DIRECTORY,
    WW_PENDING_SWITCH_IMAGE,
    WW_PENDING_REPLAY_RECORD
} ww_pending_action;

typedef enum {
    WW_HISTOGRAM_DRAG_NONE = 0,
    WW_HISTOGRAM_DRAG_MOVE,
    WW_HISTOGRAM_DRAG_LEFT_EDGE,
    WW_HISTOGRAM_DRAG_RIGHT_EDGE
} ww_histogram_drag_mode;

typedef struct ww_app_state {
    SDL_Window       *window;
    SDL_Renderer     *renderer;
    ww_cpu_renderer  *cpu_renderer;
    ww_font          *font;

    ww_image         *image;
    ww_cache         *cache;
    uint32_t          frame_index;
    ww_stats          stats;
    uint32_t         *histogram;
    uint32_t         *roi_histogram;
    ww_histogram      histogram_view;
    ww_interaction    interaction;
    ww_window         window_setting;
    ww_view           view;
    ww_voi_mode       voi_mode;
    int               dicom_window_index;
    bool              invert;
    bool              linear_filter;
    float             ui_scale;
    float             applied_ui_scale;

    uint8_t           lut[65536];
    char             *path;
    char            **files;
    size_t            file_count;
    size_t            file_index;
    char             *directory;
    bool              files_recursive;
    bool              files_descending;
    uint32_t          text_revision;
    ww_roi_record    *records;
    size_t            record_count;
    size_t            record_capacity;
    uint32_t          next_record_id;

    ww_annotations    annotations;
    bool              show_annotations;
    bool              show_labels;
    bool              annotation_dragging;
    bool              annotation_drag_pushed;
    int32_t           annotation_drag_shape;
    int32_t           annotation_drag_vertex;
    double            annotation_last_image_x;
    double            annotation_last_image_y;
    bool              label_editing;
    char              label_edit_buffer[1024];

    SDL_Thread       *load_thread;
    ww_load_task     *load_task;
    bool              loading;

    ww_pending_action pending_action;
    char             *pending_path;
    size_t            pending_index;

    bool              running;
    bool              dirty;
    bool              fit_to_window;
    char              status[192];

    bool              panning;
    float             pan_x;
    float             pan_y;
    ww_histogram_drag_mode histogram_drag_mode;
    double            histogram_drag_start_x;
    double            histogram_drag_start_level;
    double            histogram_drag_start_width;

    bool              cursor_valid;
    double            cursor_image_x;
    double            cursor_image_y;
    uint16_t          cursor_value;
} ww_app_state;

int  ww_app_run(const char *path);

bool ww_input_handle_event(ww_app_state *state, const SDL_Event *event);
void ww_app_rebuild_lut(ww_app_state *state);
void ww_app_apply_auto_window(ww_app_state *state);
void ww_app_reset_window(ww_app_state *state);
void ww_app_apply_preset(ww_app_state *state, size_t index);
bool ww_app_cycle_dicom_window(ww_app_state *state);
bool ww_app_apply_roi_window(ww_app_state *state);
void ww_app_clear_roi(ww_app_state *state);
void ww_app_reset(ww_app_state *state);
bool ww_app_open_path(ww_app_state *state, const char *path, bool keep_state);
bool ww_app_open_image(ww_app_state *state, const char *path);
bool ww_app_open_directory(ww_app_state *state, const char *path);
bool ww_app_open_file_dialog(ww_app_state *state);
bool ww_app_open_folder_dialog(ww_app_state *state);
bool ww_app_open_save_dialog(ww_app_state *state);
bool ww_app_save_annotations_as(ww_app_state *state, const char *path);
void ww_app_reload_annotations(ww_app_state *state);
bool ww_app_request_quit(ww_app_state *state);
bool ww_app_has_pending(const ww_app_state *state);
void ww_app_pending_save(ww_app_state *state);
void ww_app_pending_discard(ww_app_state *state);
void ww_app_pending_cancel(ww_app_state *state);
void ww_app_poll_dialog(ww_app_state *state);
bool ww_app_record_roi(ww_app_state *state);
bool ww_app_replay_record(ww_app_state *state, size_t index);
void ww_app_clear_records(ww_app_state *state);
bool ww_app_switch_image(ww_app_state *state, int delta);
bool ww_app_switch_to_image(ww_app_state *state, size_t index);
bool ww_app_refresh_image_list(ww_app_state *state);
void ww_app_toggle_image_sort(ww_app_state *state);
const char *ww_app_file_label(const ww_app_state *state, size_t index);
bool ww_app_switch_frame(ww_app_state *state, int delta);
bool ww_app_export_records(ww_app_state *state);
bool ww_app_import_records(ww_app_state *state);
void ww_app_poll_load(ww_app_state *state);
void ww_app_render(ww_app_state *state);
void ww_app_update_title(ww_app_state *state);
/* UI 字体只有 ASCII 时使用的显示名；非 ASCII 文件名回退为 image i/n。 */
const char *ww_app_display_name(const ww_app_state *state, char *buffer,
                                size_t size);
void ww_app_update_cursor(ww_app_state *state, float screen_x, float screen_y);
void ww_app_rebuild_font(ww_app_state *state);
void ww_app_sync_ui_scale(ww_app_state *state);

void ww_overlay_draw(const ww_app_state *state);

#endif
