#ifndef WW_WINDOW_H
#define WW_WINDOW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ww/image.h>

typedef struct {
    double level;
    double width;
} ww_window;

typedef struct {
    double min_value;
    double max_value;
    double p1;
    double p99;
    double value_range;
} ww_stats;

typedef struct {
    uint32_t bins[256];
    double   low;
    double   high;
    uint32_t peak;
} ww_histogram;

typedef enum {
    WW_VOI_SIMPLIFIED = 0,
    WW_VOI_DICOM      = 1,
    WW_VOI_SIGMOID    = 2
} ww_voi_mode;

typedef struct {
    const char *name;
    double      center_ratio;
    double      width_ratio;
} ww_preset;

ww_stats ww_stats_compute(const uint16_t *pixels, size_t count,
                          ww_value_exclusion exclusion,
                          uint32_t hist[65536]);
void     ww_histogram_from_stats(const uint32_t full_hist[65536],
                                 ww_stats stats, ww_histogram *out);

ww_window ww_window_auto(ww_stats stats, uint32_t bits);
double    ww_window_min_auto_width(uint32_t bits);
ww_window ww_window_drag(ww_window base, double dx, double dy,
                         double min_width, double max_width);
ww_window ww_window_from_preset(ww_stats stats, const ww_preset *preset);

const ww_preset *ww_window_preset(size_t index);
size_t           ww_window_preset_count(void);

double ww_voi_ratio(double value, ww_window window, bool invert,
                    ww_voi_mode mode);

double ww_scale_to_modality(const ww_value_scale *scale, double storage);
double ww_scale_to_storage(const ww_value_scale *scale, double modality);
double ww_scale_width_to_modality(const ww_value_scale *scale, double width);
double ww_scale_width_to_storage(const ww_value_scale *scale, double width);
bool   ww_scale_flips_display(const ww_value_scale *scale);

#endif
