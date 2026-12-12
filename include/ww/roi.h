#ifndef WW_ROI_H
#define WW_ROI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ww/error.h>
#include <ww/image.h>
#include <ww/window.h>

typedef struct {
    double x;
    double y;
    double width;
    double height;
} ww_rect;

typedef struct {
    uint32_t       id;
    char          *image_name;       /* 拥有，UTF-8 */
    char          *image_path;       /* 拥有，UTF-8 */
    ww_rect        rect;             /* 原图坐标 */
    uint32_t       frame;            /* 帧索引，0 表示单帧 */
    ww_window      window;           /* 存储域窗值 */
    ww_window      window_modality;  /* 模态域窗值，便于跨设备复现 */
    ww_value_scale scale;
    char           modality_unit[16];
} ww_roi_record;

typedef struct {
    /* ROI 拖拽 */
    bool    roi_active;
    bool    roi_done;
    bool    roi_windowed;       /* 当前窗是否来自 ROI 统计 */
    bool    roi_dirty;
    double  roi_start_x;
    double  roi_start_y;
    ww_rect roi;                /* 原图坐标 */

    /* Shift+左键手动调窗 */
    bool      window_dragging;
    double    window_start_x;
    double    window_start_y;
    ww_window window_base;
} ww_interaction;

ww_rect ww_roi_normalize(ww_rect rect);
ww_rect ww_roi_clip(ww_rect rect, uint32_t width, uint32_t height);
bool    ww_roi_is_valid(ww_rect rect, uint32_t width, uint32_t height);

/* 返回 false 表示 ROI 无效（太小 / 全被排除 / 空）。 */
bool ww_roi_compute_window(const uint16_t *pixels,
                           uint32_t width, uint32_t height,
                           ww_rect roi,
                           ww_value_exclusion exclusion,
                           uint32_t bits,
                           uint32_t hist[65536],
                           ww_window *out);

bool    ww_roi_record_copy(ww_roi_record *destination,
                           const ww_roi_record *source);
void    ww_roi_record_release(ww_roi_record *record);
void    ww_roi_records_release(ww_roi_record *records, size_t count);

ww_error ww_roi_records_save(const char *path, const ww_roi_record *records,
                             size_t count);
ww_error ww_roi_records_load(const char *path, ww_roi_record **records,
                             size_t *count);

#endif
