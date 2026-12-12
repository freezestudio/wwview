#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <ww/roi.h>
#include <ww/window.h>

static int g_failures;

static void check(bool condition, const char *what)
{
    printf("  [%s] %s\n", condition ? "OK" : "FAIL", what);
    if (!condition) ++g_failures;
}

static bool near(double a, double b)
{
    return fabs(a - b) <= 1e-9;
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

    printf("1) normalize / clip\n");
    ww_rect reversed = { 100.0, 120.0, -50.0, -60.0 };
    ww_rect normalized = ww_roi_normalize(reversed);
    check(near(normalized.x, 50.0) && near(normalized.y, 60.0) &&
              near(normalized.width, 50.0) && near(normalized.height, 60.0),
          "negative width/height normalized");

    ww_rect outside = { -20.0, -30.0, 400.0, 500.0 };
    ww_rect clipped = ww_roi_clip(outside, width, height);
    check(near(clipped.x, 0.0) && near(clipped.y, 0.0) &&
              near(clipped.width, 256.0) && near(clipped.height, 256.0),
          "outside rect clipped to image");

    printf("2) validity\n");
    check(ww_roi_is_valid((ww_rect){ 0, 0, 4, 4 }, width, height),
          "4x4 is valid");
    check(!ww_roi_is_valid((ww_rect){ 0, 0, 3, 4 }, width, height),
          "3x4 is invalid");

    printf("3) ROI window\n");
    ww_rect right_half = { 128.0, 0.0, 128.0, 256.0 };
    ww_window roi_window;
    check(ww_roi_compute_window(pixels, width, height, right_half,
                                (ww_value_exclusion){0}, 16, histogram,
                                &roi_window),
          "right half ROI valid");

    ww_stats stats = ww_stats_compute(pixels, (size_t)width * height,
                                      (ww_value_exclusion){0}, histogram);
    ww_window auto_window = ww_window_auto(stats, 16);
    check(fabs(roi_window.level - auto_window.level) > 1000.0,
          "ROI window differs from full-image auto window");
    check(roi_window.width >= 1.0, "ROI width >= 1");

    check(!ww_roi_compute_window(pixels, width, height,
                                 (ww_rect){ 0, 0, 2, 2 },
                                 (ww_value_exclusion){0}, 16, histogram,
                                 &roi_window),
          "2x2 ROI invalid");

    printf("4) exclusion\n");
    ww_value_exclusion exclusion = { .enabled = true, .low = 0, .high = 999 };
    check(ww_roi_compute_window(pixels, width, height,
                                (ww_rect){ 0, 0, 256, 256 }, exclusion, 16,
                                histogram, &roi_window),
          "ROI with excluded low values still valid");
    check(roi_window.level >= 1000.0, "excluded values do not lower window");

    free(pixels);
    free(histogram);
    printf("\n%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL",
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
