#ifndef WW_IMAGE_H
#define WW_IMAGE_H

#include <stdbool.h>
#include <stdint.h>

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
} ww_image;

void   ww_image_free(ww_image *image);
double ww_image_max_value(uint32_t bits);

#endif
