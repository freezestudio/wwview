#include <math.h>
#include <string.h>

#include <ww/window.h>

static const ww_preset k_presets[] = {
    { "全范围",  0.50, 1.00 },
    { "宽窗 80%", 0.50, 0.80 },
    { "中窗 50%", 0.50, 0.50 },
    { "窄窗 20%", 0.50, 0.20 },
    { "低值窗",  0.25, 0.30 },
    { "高值窗",  0.75, 0.30 },
};

const ww_preset *ww_window_preset(size_t index)
{
    if (index >= sizeof(k_presets) / sizeof(k_presets[0])) return NULL;
    return &k_presets[index];
}

size_t ww_window_preset_count(void)
{
    return sizeof(k_presets) / sizeof(k_presets[0]);
}

double ww_window_min_auto_width(uint32_t bits)
{
    return fmax(1.0, 100.0 * ww_image_max_value(bits) / 65535.0);
}

ww_stats ww_stats_compute(const uint16_t *pixels, size_t count,
                          ww_value_exclusion exclusion,
                          uint32_t hist[65536])
{
    memset(hist, 0, 65536 * sizeof(uint32_t));

    uint32_t min_value = 65535;
    uint32_t max_value = 0;
    size_t included = 0;

    for (size_t i = 0; i < count; ++i) {
        uint16_t value = pixels[i];
        if (exclusion.enabled && value >= exclusion.low && value <= exclusion.high) {
            continue;
        }
        hist[value]++;
        if (value < min_value) min_value = value;
        if (value > max_value) max_value = value;
        included++;
    }

    if (included == 0) return (ww_stats){0};

    size_t rank = included / 100;
    if (rank < 1) rank = 1;

    uint32_t p1 = min_value;
    uint32_t p99 = max_value;
    uint64_t accumulated = 0;
    bool found = false;

    for (uint32_t v = 0; v < 65536; ++v) {
        accumulated += hist[v];
        if (!found && accumulated >= rank) {
            p1 = v;
            found = true;
        }
    }

    accumulated = 0;
    for (int v = 65535; v >= 0; --v) {
        accumulated += hist[v];
        if (accumulated >= rank) {
            p99 = (uint32_t)v;
            break;
        }
    }
    if (p99 <= p1) p99 = p1 + 1;

    return (ww_stats){
        .min_value = (double)min_value,
        .max_value = (double)max_value,
        .p1 = (double)p1,
        .p99 = (double)p99,
        .value_range = (double)(max_value - min_value),
    };
}

void ww_histogram_from_stats(const uint32_t full_hist[65536],
                             ww_stats stats, ww_histogram *out)
{
    memset(out, 0, sizeof(*out));
    out->low = stats.min_value;
    out->high = stats.max_value > stats.min_value
        ? stats.max_value
        : stats.min_value + 1.0;

    double range = out->high - out->low;
    for (uint32_t value = 0; value < 65536; ++value) {
        uint32_t count = full_hist[value];
        if (count == 0) continue;

        double ratio = ((double)value - out->low) / range;
        int bin = (int)(ratio * 256.0);
        if (bin < 0) bin = 0;
        if (bin > 255) bin = 255;
        out->bins[bin] += count;
        if (out->bins[bin] > out->peak) out->peak = out->bins[bin];
    }
}

ww_window ww_window_auto(ww_stats stats, uint32_t bits)
{
    return (ww_window){
        .level = (stats.p1 + stats.p99) * 0.5,
        .width = fmax(stats.p99 - stats.p1, ww_window_min_auto_width(bits)),
    };
}

ww_window ww_window_drag(ww_window base, double dx, double dy,
                         double min_width, double max_width)
{
    double width = base.width * exp(dx / 600.0);
    if (width < min_width) width = min_width;
    if (width > max_width) width = max_width;

    double level = base.level - dy * width / 400.0;
    return (ww_window){ .level = level, .width = width };
}

ww_window ww_window_from_preset(ww_stats stats, const ww_preset *preset)
{
    double range = fmax(stats.value_range, 1.0);
    return (ww_window){
        .level = stats.min_value + range * preset->center_ratio,
        .width = fmax(range * preset->width_ratio, 1.0),
    };
}

double ww_voi_ratio(double value, ww_window window, bool invert,
                    ww_voi_mode mode)
{
    double ratio = 0.0;

    if (mode == WW_VOI_SIGMOID) {
        double width = fmax(window.width, 1e-6);
        double exponent = -4.0 * (value - window.level) / width;
        if (exponent < -60.0) exponent = -60.0;
        if (exponent > 60.0) exponent = 60.0;
        ratio = 1.0 / (1.0 + exp(exponent));
    } else if (mode == WW_VOI_DICOM) {
        double width = fmax(window.width, 1e-6);
        if (width <= 1.0) {
            ratio = (value > window.level - 0.5) ? 1.0 : 0.0;
        } else {
            double center = window.level - 0.5;
            double lower = center - (width - 1.0) * 0.5;
            double upper = center + (width - 1.0) * 0.5;
            if (value <= lower) {
                ratio = 0.0;
            } else if (value > upper) {
                ratio = 1.0;
            } else {
                ratio = (value - center) / (width - 1.0) + 0.5;
            }
        }
    } else {
        double width = fmax(window.width, 1e-6);
        double lower = window.level - width * 0.5;
        ratio = (value - lower) / width;
    }

    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    return invert ? 1.0 - ratio : ratio;
}

double ww_scale_to_modality(const ww_value_scale *scale, double storage)
{
    if (scale->is_float) return storage;
    return (storage - scale->storage_offset) * scale->slope + scale->intercept;
}

double ww_scale_to_storage(const ww_value_scale *scale, double modality)
{
    if (scale->is_float) return modality;
    double slope = (scale->slope != 0.0) ? scale->slope : 1.0;
    return (modality - scale->intercept) / slope + scale->storage_offset;
}

double ww_scale_width_to_modality(const ww_value_scale *scale, double width)
{
    return scale->is_float ? width : width * fabs(scale->slope);
}

double ww_scale_width_to_storage(const ww_value_scale *scale, double width)
{
    if (scale->is_float) return width;
    double slope = fmax(fabs(scale->slope), 1e-12);
    return width / slope;
}

bool ww_scale_flips_display(const ww_value_scale *scale)
{
    return !scale->is_float && scale->slope < 0.0;
}
