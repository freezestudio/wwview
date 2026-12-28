#ifndef WW_DICOM_H
#define WW_DICOM_H

#include <stddef.h>
#include <stdint.h>

#include <ww/error.h>
#include <ww/image.h>

typedef struct ww_dicom ww_dicom;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t frames;
    uint16_t bits_allocated;
    uint16_t bits_stored;
    uint16_t high_bit;
    uint8_t  pixel_representation;   /* 0 unsigned, 1 signed */
    uint8_t  samples_per_pixel;
    char     photometric[32];

    int      has_window;
    int      window_count;
    double   window_centers[WW_MAX_WINDOW_PRESETS];
    double   window_widths[WW_MAX_WINDOW_PRESETS];
    double   window_center;
    double   window_width;
    char     voi_lut_function[16];
    double   rescale_slope;
    double   rescale_intercept;

    int      has_padding;
    int      has_padding_range;
    int32_t  padding_value;
    int32_t  padding_range_limit;

    char     modality[16];
    char     study_date[16];
    char     series_uid[65];
    char     sop_instance_uid[65];
    char     transfer_syntax_uid[65];
} ww_dicom_meta;

ww_error ww_dicom_open(const char *utf8_path, ww_dicom **out);
ww_error ww_dicom_get_meta(ww_dicom *dicom, ww_dicom_meta *out);
ww_error ww_dicom_read_pixels(ww_dicom *dicom, uint16_t **pixels, size_t *count,
                              int *owned);
void     ww_dicom_close(ww_dicom *dicom);

#endif
