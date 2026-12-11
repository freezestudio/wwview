/*
 * window_poc.c — 窗宽窗位 / ROI 拉框核心算法的纯 C 验证
 *
 * 目的：在不引入 SDL/DICOM/TIFF 的情况下，验证功能设计中的：
 *   统计、自动窗、ROI 窗、拖动调窗、预设窗、三种 VOI 公式、位深上限。
 *
 * 用例参考 ~/Codes/Works/voilut/tests/window_model_test.cxx（MIT），
 * 按 C17 重新实现，仅用于设计验证。
 *
 * 构建：
 *   cc -O2 -Wall -Wextra -o window_poc poc/window_poc.c -lm
 * 运行：
 *   ./window_poc
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { double level, width; } ww_window;
typedef struct { double x, y, width, height; } ww_rect;
typedef struct { bool enabled; double low, high; } ww_value_exclusion;
typedef struct { double min_value, max_value, p1, p99, value_range; } ww_stats;

typedef enum {
    WW_VOI_SIMPLIFIED = 0,
    WW_VOI_DICOM = 1,
    WW_VOI_SIGMOID = 2
} ww_voi_mode;

static double ww_image_max_value(uint32_t bits)
{
    if (bits == 0 || bits > 16) bits = 16;
    return (double)((1u << bits) - 1u);
}

static double ww_window_min_auto_width(uint32_t bits)
{
    return fmax(1.0, 100.0 * ww_image_max_value(bits) / 65535.0);
}

static ww_stats ww_stats_compute(const uint16_t *pixels, size_t count,
                                 ww_value_exclusion exclusion,
                                 uint32_t *histogram)
{
    memset(histogram, 0, 65536 * sizeof(uint32_t));

    uint32_t min_value = 65535, max_value = 0;
    size_t included = 0;
    for (size_t i = 0; i < count; ++i) {
        uint16_t v = pixels[i];
        if (exclusion.enabled && v >= exclusion.low && v <= exclusion.high) {
            continue;
        }
        histogram[v]++;
        if (v < min_value) min_value = v;
        if (v > max_value) max_value = v;
        included++;
    }
    if (included == 0) return (ww_stats){0};

    size_t rank = included / 100;
    if (rank < 1) rank = 1;

    uint32_t p1 = min_value, p99 = max_value;
    uint64_t accumulated = 0;
    bool found = false;
    for (uint32_t v = 0; v < 65536; ++v) {
        accumulated += histogram[v];
        if (!found && accumulated >= rank) { p1 = v; found = true; }
    }
    accumulated = 0;
    for (int v = 65535; v >= 0; --v) {
        accumulated += histogram[v];
        if (accumulated >= rank) { p99 = (uint32_t)v; break; }
    }
    if (p99 <= p1) p99 = p1 + 1;

    return (ww_stats){ (double)min_value, (double)max_value, (double)p1,
                       (double)p99, (double)(max_value - min_value) };
}

static ww_window ww_window_auto(ww_stats stats, uint32_t bits)
{
    return (ww_window){
        .level = (stats.p1 + stats.p99) * 0.5,
        .width = fmax(stats.p99 - stats.p1, ww_window_min_auto_width(bits)),
    };
}

static bool ww_roi_compute_window(const uint16_t *pixels,
                                  uint32_t width, uint32_t height,
                                  ww_rect roi, ww_value_exclusion exclusion,
                                  uint32_t bits, uint32_t *histogram,
                                  ww_window *out)
{
    int64_t x0 = (int64_t)floor(roi.x);
    int64_t y0 = (int64_t)floor(roi.y);
    int64_t x1 = (int64_t)ceil(roi.x + roi.width);
    int64_t y1 = (int64_t)ceil(roi.y + roi.height);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)width) x1 = width;
    if (y1 > (int64_t)height) y1 = height;

    int64_t roi_width = x1 - x0;
    int64_t roi_height = y1 - y0;
    if (roi_width < 4 || roi_height < 4) return false;

    const int64_t kTargetSamples = 500000;
    int64_t stride = 1;
    while (((roi_width + stride - 1) / stride) *
           ((roi_height + stride - 1) / stride) > kTargetSamples) {
        ++stride;
    }

    memset(histogram, 0, 65536 * sizeof(uint32_t));
    int64_t included = 0;
    int64_t step_width = (roi_width + stride - 1) / stride;
    int64_t step_height = (roi_height + stride - 1) / stride;

    for (int64_t y = 0; y < step_height; ++y) {
        const uint16_t *row = pixels + (y0 + y * stride) * width + x0;
        for (int64_t x = 0; x < step_width; ++x) {
            uint16_t v = row[x * stride];
            if (exclusion.enabled && v >= exclusion.low && v <= exclusion.high) {
                continue;
            }
            histogram[v]++;
            included++;
        }
    }
    if (included == 0) return false;

    int64_t rank = included / 100;
    if (rank < 1) rank = 1;

    uint32_t p1 = 0, p99 = 65535;
    bool found = false;
    int64_t accumulated = 0;
    for (uint32_t v = 0; v < 65536; ++v) {
        accumulated += histogram[v];
        if (!found && accumulated >= rank) { p1 = v; found = true; }
    }
    accumulated = 0;
    for (int v = 65535; v >= 0; --v) {
        accumulated += histogram[v];
        if (accumulated >= rank) { p99 = (uint32_t)v; break; }
    }
    if (p99 <= p1) p99 = p1 + 1;

    *out = (ww_window){
        .level = (p1 + p99) * 0.5,
        .width = fmax((double)(p99 - p1), ww_window_min_auto_width(bits)),
    };
    return true;
}

static ww_window ww_window_drag(ww_window base, double dx, double dy,
                                double min_width, double max_width)
{
    double width = base.width * exp(dx / 600.0);
    if (width < min_width) width = min_width;
    if (width > max_width) width = max_width;
    double level = base.level - dy * width / 400.0;
    return (ww_window){ .level = level, .width = width };
}

typedef struct {
    const char *name;
    double center_ratio, width_ratio;
} ww_preset;

static const ww_preset k_presets[] = {
    { "full", 0.5, 1.0 }, { "wide", 0.5, 0.8 }, { "mid", 0.5, 0.5 },
    { "narrow", 0.5, 0.2 }, { "low", 0.25, 0.3 }, { "high", 0.75, 0.3 },
};

static ww_window ww_window_from_preset(ww_stats stats, ww_preset preset)
{
    double range = fmax(stats.value_range, 1.0);
    return (ww_window){
        .level = stats.min_value + range * preset.center_ratio,
        .width = fmax(range * preset.width_ratio, 1.0),
    };
}

static double ww_voi_ratio(double value, ww_window window, bool invert,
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
            if (value <= lower) ratio = 0.0;
            else if (value > upper) ratio = 1.0;
            else ratio = (value - center) / (width - 1.0) + 0.5;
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

static int g_failures;

static void check(bool ok, const char *what)
{
    printf("  [%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++g_failures;
}

static bool near(double a, double b, double eps)
{
    return fabs(a - b) <= eps;
}

int main(void)
{
    const uint32_t kWidth = 256, kHeight = 256;
    uint16_t *pixels = malloc((size_t)kWidth * kHeight * sizeof(uint16_t));
    uint32_t *histogram = malloc(65536 * sizeof(uint32_t));
    if (!pixels || !histogram) return 1;

    for (uint32_t y = 0; y < kHeight; ++y) {
        for (uint32_t x = 0; x < kWidth; ++x) {
            uint32_t v = x < kWidth / 2
                ? 1000u + x * 1000u / (kWidth / 2) + (x * y) % 13u
                : 30000u + (x - kWidth / 2) * 10000u / (kWidth / 2) + (x * y) % 13u;
            pixels[(size_t)y * kWidth + x] = (uint16_t)v;
        }
    }

    ww_stats stats = ww_stats_compute(pixels, (size_t)kWidth * kHeight,
                                      (ww_value_exclusion){0}, histogram);
    printf("stats: min=%.0f max=%.0f p1=%.0f p99=%.0f\n",
           stats.min_value, stats.max_value, stats.p1, stats.p99);

    printf("1) 自动窗\n");
    ww_window auto_window = ww_window_auto(stats, 16);
    check(auto_window.width >= 1.0, "窗宽 >= 1");
    check(near(auto_window.level, (stats.p1 + stats.p99) / 2.0, 1e-6),
          "窗位 = (p1+p99)/2");
    check(ww_voi_ratio(auto_window.level - auto_window.width / 2.0, auto_window,
                       false, WW_VOI_DICOM) < 0.02,
          "窗下界附近映射到 0");
    check(ww_voi_ratio(auto_window.level + auto_window.width / 2.0, auto_window,
                       false, WW_VOI_DICOM) > 0.98,
          "窗上界附近映射到 1");

    printf("2) ROI 窗\n");
    ww_rect roi = { kWidth / 2.0, 0.0, kWidth / 2.0, kHeight };
    ww_window roi_window;
    check(ww_roi_compute_window(pixels, kWidth, kHeight, roi,
                                (ww_value_exclusion){0}, 16, histogram,
                                &roi_window),
          "右半 ROI 有效");
    check(fabs(roi_window.level - auto_window.level) > 1000.0,
          "ROI 窗与整图自动窗明显不同");
    check(!ww_roi_compute_window(pixels, kWidth, kHeight,
                                 (ww_rect){0, 0, 2, 2},
                                 (ww_value_exclusion){0}, 16, histogram,
                                 &roi_window),
          "2×2 ROI 无效");

    printf("3) 拖动调窗\n");
    check(ww_window_drag(auto_window, 40, 0, 1, 65535).width > auto_window.width,
          "右拖增大窗宽");
    check(ww_window_drag(auto_window, -40, 0, 1, 65535).width < auto_window.width,
          "左拖减小窗宽");
    check(ww_window_drag(auto_window, 0, 30, 1, 65535).level < auto_window.level,
          "下拖降低窗位");
    check(ww_window_drag((ww_window){32768, 65535}, 100000, 0, 1, 65535).width <= 65535,
          "窗宽上限 65535");
    check(ww_window_drag((ww_window){32768, 1}, -100000, 0, 1, 65535).width >= 1,
          "窗宽下限 1");

    printf("4) 预设窗\n");
    ww_window preset_full = ww_window_from_preset(stats, k_presets[0]);
    ww_window preset_wide = ww_window_from_preset(stats, k_presets[1]);
    ww_window preset_mid = ww_window_from_preset(stats, k_presets[2]);
    ww_window preset_narrow = ww_window_from_preset(stats, k_presets[3]);
    check(preset_full.width > preset_wide.width &&
          preset_wide.width > preset_mid.width &&
          preset_mid.width > preset_narrow.width,
          "全范围 → 宽 → 中 → 窄 窗宽递减");
    check(ww_window_from_preset(stats, k_presets[4]).level <
          ww_window_from_preset(stats, k_presets[5]).level,
          "低值窗窗位低于高值窗");

    printf("5) VOI 公式\n");
    ww_window sample = { 100.0, 100.0 };
    check(near(ww_voi_ratio(50, sample, false, WW_VOI_SIMPLIFIED), 0.0, 1e-9) &&
          near(ww_voi_ratio(100, sample, false, WW_VOI_SIMPLIFIED), 0.5, 1e-9) &&
          near(ww_voi_ratio(150, sample, false, WW_VOI_SIMPLIFIED), 1.0, 1e-9),
          "简化公式 50/100/150 → 0/0.5/1");
    check(near(ww_voi_ratio(50, sample, false, WW_VOI_DICOM), 0.0, 1e-9) &&
          near(ww_voi_ratio(99.5, sample, false, WW_VOI_DICOM), 0.5, 1e-9) &&
          near(ww_voi_ratio(149, sample, false, WW_VOI_DICOM), 1.0, 1e-9),
          "DICOM 公式 50/99.5/149 → 0/0.5/1");
    ww_window unit = { 100.0, 1.0 };
    check(near(ww_voi_ratio(99.5, unit, false, WW_VOI_DICOM), 0.0, 1e-9) &&
          near(ww_voi_ratio(100, unit, false, WW_VOI_DICOM), 1.0, 1e-9),
          "DICOM W=1 阈值");
    check(near(ww_voi_ratio(100, sample, false, WW_VOI_SIGMOID), 0.5, 1e-9) &&
          near(ww_voi_ratio(150, sample, false, WW_VOI_SIGMOID),
               1.0 / (1.0 + exp(-2.0)), 1e-9),
          "SIGMOID 中心与 L+W/2");

    printf("6) 位深\n");
    check(near(ww_image_max_value(8), 255, 1e-9) &&
          near(ww_image_max_value(12), 4095, 1e-9) &&
          near(ww_image_max_value(16), 65535, 1e-9),
          "窗宽上限按位深 8/12/16");
    check(ww_window_min_auto_width(8) == 1.0 &&
          ww_window_min_auto_width(16) > ww_window_min_auto_width(8),
          "最小自动窗宽随位深增大");

    printf("\n%s（失败 %d 项）\n", g_failures == 0 ? "全部通过" : "存在失败",
           g_failures);
    free(pixels);
    free(histogram);
    return g_failures == 0 ? 0 : 1;
}
