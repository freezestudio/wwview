#ifndef WW_IMAGE_H
#define WW_IMAGE_H

#include <stdbool.h>
#include <stdint.h>

#define WW_MAX_WINDOW_PRESETS 16

typedef enum {
    WW_SAMPLE_UINT = 0,
    WW_SAMPLE_INT = 1
} ww_sample_kind;

typedef struct {
    double slope;
    double intercept;
    double storage_offset;
    bool   is_float;
} ww_value_scale;

typedef struct {
    bool   enabled;
    double low;
    double high;
} ww_value_exclusion;

typedef struct {
    uint32_t       width;
    uint32_t       height;
    uint32_t       frames;
    uint16_t      *pixels;       /* 存储域：无符号原值，或有符号原值 + 偏移 */
    uint32_t       bits_stored;
    ww_sample_kind sample_kind;
    ww_value_scale scale;
    bool           monochrome1;
    bool           owned;
    ww_value_exclusion exclusion;

    char           modality[16]; /* DICOM Modality，如 CT/MR；TIFF 为空 */
    char           modality_unit[16]; /* 模态单位，如 CT 的 HU */

    /* DICOM 文件自带窗值（模态域）与 VOI LUT 函数；TIFF 全为 0。 */
    int            window_count;
    double         window_centers[WW_MAX_WINDOW_PRESETS];
    double         window_widths[WW_MAX_WINDOW_PRESETS];
    bool           voi_sigmoid;
} ww_image;

void   ww_image_free(ww_image *image);
double ww_image_max_value(uint32_t bits);

#endif
