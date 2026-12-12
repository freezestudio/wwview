#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ww/window.h>

static int g_failures;

static void check(bool condition, const char *what)
{
    printf("  [%s] %s\n", condition ? "OK" : "FAIL", what);
    if (!condition) ++g_failures;
}

static bool near(double a, double b, double epsilon)
{
    return fabs(a - b) <= epsilon;
}

int main(void)
{
    const uint32_t width = 256;
    const uint32_t height = 256;
    uint16_t *pixels = malloc((size_t)width * height * sizeof(uint16_t));
    uint32_t *histogram = malloc(65536 * sizeof(uint32_t));
    if (!pixels || !histogram) return 1;

    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            uint32_t value = x < width / 2
                ? 1000u + x * 1000u / (width / 2) + (x * y) % 13u
                : 30000u + (x - width / 2) * 10000u / (width / 2) +
                      (x * y) % 13u;
            pixels[(size_t)y * width + x] = (uint16_t)value;
        }
    }

    ww_stats stats = ww_stats_compute(pixels, (size_t)width * height,
                                      (ww_value_exclusion){0}, histogram);

    printf("1) stats / auto window\n");
    check(stats.min_value == 1000.0 && stats.max_value > 39000.0,
          "min/max");
    check(stats.p1 < stats.p99, "p1 < p99");
    ww_window auto_window = ww_window_auto(stats, 16);
    check(auto_window.width >= 1.0, "width >= 1");
    check(near(auto_window.level, (stats.p1 + stats.p99) * 0.5, 1e-9),
          "level = (p1+p99)/2");

    printf("2) histogram\n");
    ww_histogram histogram_view;
    ww_histogram_from_stats(histogram, stats, &histogram_view);
    check(histogram_view.peak > 0, "histogram peak > 0");
    check(histogram_view.low <= histogram_view.high, "histogram range valid");

    printf("3) ROI-style exclusion\n");
    ww_value_exclusion exclusion = { .enabled = true, .low = 0, .high = 999 };
    ww_stats excluded = ww_stats_compute(pixels, (size_t)width * height,
                                         exclusion, histogram);
    check(excluded.min_value >= 1000.0, "excluded low values");

    printf("4) drag / presets\n");
    check(ww_window_drag(auto_window, 40, 0, 1, 65535).width >
              auto_window.width,
          "right drag widens");
    check(ww_window_drag(auto_window, -40, 0, 1, 65535).width <
              auto_window.width,
          "left drag narrows");
    check(ww_window_drag(auto_window, 0, 30, 1, 65535).level <
              auto_window.level,
          "down drag lowers level");
    ww_window full = ww_window_from_preset(stats, ww_window_preset(0));
    ww_window wide = ww_window_from_preset(stats, ww_window_preset(1));
    ww_window mid = ww_window_from_preset(stats, ww_window_preset(2));
    ww_window narrow = ww_window_from_preset(stats, ww_window_preset(3));
    check(full.width > wide.width && wide.width > mid.width &&
              mid.width > narrow.width,
          "presets narrow monotonically");

    printf("5) VOI formulas\n");
    ww_window sample = { 100.0, 100.0 };
    check(near(ww_voi_ratio(50, sample, false, WW_VOI_SIMPLIFIED), 0.0, 1e-9) &&
              near(ww_voi_ratio(100, sample, false, WW_VOI_SIMPLIFIED), 0.5,
                   1e-9) &&
              near(ww_voi_ratio(150, sample, false, WW_VOI_SIMPLIFIED), 1.0,
                   1e-9),
          "simplified 50/100/150");
    check(near(ww_voi_ratio(50, sample, false, WW_VOI_DICOM), 0.0, 1e-9) &&
              near(ww_voi_ratio(99.5, sample, false, WW_VOI_DICOM), 0.5, 1e-9) &&
              near(ww_voi_ratio(149, sample, false, WW_VOI_DICOM), 1.0, 1e-9),
          "DICOM 50/99.5/149");
    ww_window unit = { 100.0, 1.0 };
    check(near(ww_voi_ratio(99.5, unit, false, WW_VOI_DICOM), 0.0, 1e-9) &&
              near(ww_voi_ratio(100, unit, false, WW_VOI_DICOM), 1.0, 1e-9),
          "DICOM W=1 threshold");

    printf("6) scale conversions\n");
    ww_value_scale scale = { .slope = 1.0, .intercept = -1024.0,
                             .storage_offset = 32768.0 };
    check(near(ww_scale_to_modality(&scale, 32768.0), -1024.0, 1e-9),
          "storage 32768 -> HU -1024");
    check(near(ww_scale_to_storage(&scale, -1024.0), 32768.0, 1e-9),
          "HU -1024 -> storage 32768");
    check(near(ww_scale_width_to_modality(&scale, 400.0), 400.0, 1e-9),
          "width conversion");
    check(!ww_scale_flips_display(&scale), "positive slope does not flip");
    scale.slope = -1.0;
    check(ww_scale_flips_display(&scale), "negative slope flips");

    printf("7) bit depth\n");
    check(near(ww_image_max_value(8), 255.0, 1e-9) &&
              near(ww_image_max_value(12), 4095.0, 1e-9) &&
              near(ww_image_max_value(16), 65535.0, 1e-9),
          "max value by bit depth");
    check(ww_window_min_auto_width(8) == 1.0 &&
              ww_window_min_auto_width(16) >
                  ww_window_min_auto_width(8),
          "min auto width grows with bits");

    free(pixels);
    free(histogram);
    printf("\n%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL",
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
