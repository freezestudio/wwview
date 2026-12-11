/*
 * window_model_check.c — 窗宽窗位 / ROI 拉框核心算法的纯 C 验证
 *
 * 目的：在不引入 SDL/DICOM/TIFF 的情况下，验证功能设计中的：
 *   统计、自动窗、ROI 窗、拖动调窗、预设窗、三种 VOI 公式、位深上限。
 *
 * 用例参考 ~/Codes/Works/voilut/tests/window_model_test.cxx（MIT），
 * 按 C17 重新实现，仅用于设计验证。
 *
 * 构建：
 *   cc -O2 -Wall -Wextra -o window_model_check poc/window_model_check.c -lm
 * 运行：
 *   ./window_model_check
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { double level, width; } ww_window;
typedef struct { double x, y, width, height; } ww_rect;
typedef struct { bool enabled; double low, high; } ww_exclusion;
typedef struct { double min_value, max_value, p1, p99, value_range; } ww_stats;

enum { WW_VOI_SIMPLIFIED = 0, WW_VOI_DICOM = 1, WW_VOI_SIGMOID = 2 };

static double ww_max_stored(uint32_t bits)
{
    if (bits == 0 || bits > 16) bits = 16;
    return (double)((1u << bits) - 1u);
}

static double ww_min_auto_width(uint32_t bits)
{
    return fmax(1.0, 100.0 * ww_max_stored(bits) / 65535.0);
}

static ww_stats ww_compute_stats(const uint16_t *px, size_t n,
                                 ww_exclusion ex, uint32_t *hist)
{
    memset(hist, 0, 65536 * sizeof(uint32_t));

    uint32_t mn = 65535, mx = 0;
    size_t included = 0;
    for (size_t i = 0; i < n; ++i) {
        uint16_t v = px[i];
        if (ex.enabled && v >= ex.low && v <= ex.high) continue;
        hist[v]++;
        if (v < mn) mn = v;
        if (v > mx) mx = v;
        included++;
    }
    if (included == 0) return (ww_stats){0};

    size_t rank = included / 100;
    if (rank < 1) rank = 1;

    uint32_t p1 = mn, p99 = mx;
    uint64_t acc = 0;
    bool found = false;
    for (uint32_t v = 0; v < 65536; ++v) {
        acc += hist[v];
        if (!found && acc >= rank) { p1 = v; found = true; }
    }
    acc = 0;
    for (int v = 65535; v >= 0; --v) {
        acc += hist[v];
        if (acc >= rank) { p99 = (uint32_t)v; break; }
    }
    if (p99 <= p1) p99 = p1 + 1;

    return (ww_stats){ (double)mn, (double)mx, (double)p1, (double)p99,
                       (double)(mx - mn) };
}

static ww_window ww_auto_window(ww_stats s, uint32_t bits)
{
    return (ww_window){
        .level = (s.p1 + s.p99) * 0.5,
        .width = fmax(s.p99 - s.p1, ww_min_auto_width(bits)),
    };
}

static bool ww_window_for_roi(const uint16_t *px, uint32_t w, uint32_t h,
                              ww_rect roi, ww_exclusion ex, uint32_t bits,
                              uint32_t *hist, ww_window *out)
{
    int64_t x0 = (int64_t)floor(roi.x);
    int64_t y0 = (int64_t)floor(roi.y);
    int64_t x1 = (int64_t)ceil(roi.x + roi.width);
    int64_t y1 = (int64_t)ceil(roi.y + roi.height);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)w) x1 = w;
    if (y1 > (int64_t)h) y1 = h;

    int64_t rw = x1 - x0, rh = y1 - y0;
    if (rw < 4 || rh < 4) return false;

    const int64_t target = 500000;
    int64_t stride = 1;
    while (((rw + stride - 1) / stride) * ((rh + stride - 1) / stride) > target) {
        ++stride;
    }

    memset(hist, 0, 65536 * sizeof(uint32_t));
    int64_t included = 0;
    int64_t step_w = (rw + stride - 1) / stride;
    int64_t step_h = (rh + stride - 1) / stride;

    for (int64_t y = 0; y < step_h; ++y) {
        const uint16_t *row = px + (y0 + y * stride) * w + x0;
        for (int64_t x = 0; x < step_w; ++x) {
            uint16_t v = row[x * stride];
            if (ex.enabled && v >= ex.low && v <= ex.high) continue;
            hist[v]++;
            included++;
        }
    }
    if (included == 0) return false;

    int64_t rank = included / 100;
    if (rank < 1) rank = 1;

    uint32_t p1 = 0, p99 = 65535;
    bool found = false;
    int64_t acc = 0;
    for (uint32_t v = 0; v < 65536; ++v) {
        acc += hist[v];
        if (!found && acc >= rank) { p1 = v; found = true; }
    }
    acc = 0;
    for (int v = 65535; v >= 0; --v) {
        acc += hist[v];
        if (acc >= rank) { p99 = (uint32_t)v; break; }
    }
    if (p99 <= p1) p99 = p1 + 1;

    *out = (ww_window){
        .level = (p1 + p99) * 0.5,
        .width = fmax((double)(p99 - p1), ww_min_auto_width(bits)),
    };
    return true;
}

static ww_window ww_drag_window(ww_window base, double dx, double dy,
                                double min_width, double max_width)
{
    double w = base.width * exp(dx / 600.0);
    if (w < min_width) w = min_width;
    if (w > max_width) w = max_width;
    double level = base.level - dy * w / 400.0;
    return (ww_window){ .level = level, .width = w };
}

typedef struct { const char *name; double center_ratio, width_ratio; } ww_preset;

static const ww_preset k_presets[] = {
    { "full", 0.5, 1.0 }, { "wide", 0.5, 0.8 }, { "mid", 0.5, 0.5 },
    { "narrow", 0.5, 0.2 }, { "low", 0.25, 0.3 }, { "high", 0.75, 0.3 },
};

static ww_window ww_preset_window(ww_stats s, ww_preset p)
{
    double range = fmax(s.value_range, 1.0);
    return (ww_window){
        .level = s.min_value + range * p.center_ratio,
        .width = fmax(range * p.width_ratio, 1.0),
    };
}

static double ww_display_ratio(double value, ww_window win, bool invert, int mode)
{
    double ratio = 0.0;
    if (mode == WW_VOI_SIGMOID) {
        double w = fmax(win.width, 1e-6);
        double e = -4.0 * (value - win.level) / w;
        if (e < -60.0) e = -60.0;
        if (e > 60.0) e = 60.0;
        ratio = 1.0 / (1.0 + exp(e));
    } else if (mode == WW_VOI_DICOM) {
        double w = fmax(win.width, 1e-6);
        if (w <= 1.0) {
            ratio = (value > win.level - 0.5) ? 1.0 : 0.0;
        } else {
            double c = win.level - 0.5;
            double lo = c - (w - 1.0) * 0.5;
            double hi = c + (w - 1.0) * 0.5;
            if (value <= lo) ratio = 0.0;
            else if (value > hi) ratio = 1.0;
            else ratio = (value - c) / (w - 1.0) + 0.5;
        }
    } else {
        double w = fmax(win.width, 1e-6);
        double lo = win.level - w * 0.5;
        ratio = (value - lo) / w;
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
    const uint32_t W = 256, H = 256;
    uint16_t *px = malloc((size_t)W * H * sizeof(uint16_t));
    uint32_t *hist = malloc(65536 * sizeof(uint32_t));
    if (!px || !hist) return 1;

    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            uint32_t v = x < W / 2
                ? 1000u + x * 1000u / (W / 2) + (x * y) % 13u
                : 30000u + (x - W / 2) * 10000u / (W / 2) + (x * y) % 13u;
            px[(size_t)y * W + x] = (uint16_t)v;
        }
    }

    ww_stats s = ww_compute_stats(px, (size_t)W * H, (ww_exclusion){0}, hist);
    printf("stats: min=%.0f max=%.0f p1=%.0f p99=%.0f\n",
           s.min_value, s.max_value, s.p1, s.p99);

    printf("1) 自动窗\n");
    ww_window a = ww_auto_window(s, 16);
    check(a.width >= 1.0, "窗宽 >= 1");
    check(near(a.level, (s.p1 + s.p99) / 2.0, 1e-6), "窗位 = (p1+p99)/2");
    check(ww_display_ratio(a.level - a.width / 2.0, a, false, WW_VOI_DICOM) < 0.02,
          "窗下界附近映射到 0");
    check(ww_display_ratio(a.level + a.width / 2.0, a, false, WW_VOI_DICOM) > 0.98,
          "窗上界附近映射到 1");

    printf("2) ROI 窗\n");
    ww_rect roi = { W / 2.0, 0.0, W / 2.0, H };
    ww_window r;
    check(ww_window_for_roi(px, W, H, roi, (ww_exclusion){0}, 16, hist, &r),
          "右半 ROI 有效");
    check(fabs(r.level - a.level) > 1000.0, "ROI 窗与整图自动窗明显不同");
    check(!ww_window_for_roi(px, W, H, (ww_rect){0, 0, 2, 2},
                             (ww_exclusion){0}, 16, hist, &r),
          "2×2 ROI 无效");

    printf("3) 拖动调窗\n");
    check(ww_drag_window(a, 40, 0, 1, 65535).width > a.width, "右拖增大窗宽");
    check(ww_drag_window(a, -40, 0, 1, 65535).width < a.width, "左拖减小窗宽");
    check(ww_drag_window(a, 0, 30, 1, 65535).level < a.level, "下拖降低窗位");
    check(ww_drag_window((ww_window){32768, 65535}, 100000, 0, 1, 65535).width <= 65535,
          "窗宽上限 65535");
    check(ww_drag_window((ww_window){32768, 1}, -100000, 0, 1, 65535).width >= 1,
          "窗宽下限 1");

    printf("4) 预设窗\n");
    ww_window p0 = ww_preset_window(s, k_presets[0]);
    ww_window p1 = ww_preset_window(s, k_presets[1]);
    ww_window p2 = ww_preset_window(s, k_presets[2]);
    ww_window p3 = ww_preset_window(s, k_presets[3]);
    check(p0.width > p1.width && p1.width > p2.width && p2.width > p3.width,
          "全范围 → 宽 → 中 → 窄 窗宽递减");
    check(ww_preset_window(s, k_presets[4]).level <
          ww_preset_window(s, k_presets[5]).level,
          "低值窗窗位低于高值窗");

    printf("5) VOI 公式\n");
    ww_window sample = { 100.0, 100.0 };
    check(near(ww_display_ratio(50, sample, false, WW_VOI_SIMPLIFIED), 0.0, 1e-9) &&
          near(ww_display_ratio(100, sample, false, WW_VOI_SIMPLIFIED), 0.5, 1e-9) &&
          near(ww_display_ratio(150, sample, false, WW_VOI_SIMPLIFIED), 1.0, 1e-9),
          "简化公式 50/100/150 → 0/0.5/1");
    check(near(ww_display_ratio(50, sample, false, WW_VOI_DICOM), 0.0, 1e-9) &&
          near(ww_display_ratio(99.5, sample, false, WW_VOI_DICOM), 0.5, 1e-9) &&
          near(ww_display_ratio(149, sample, false, WW_VOI_DICOM), 1.0, 1e-9),
          "DICOM 公式 50/99.5/149 → 0/0.5/1");
    ww_window unit = { 100.0, 1.0 };
    check(near(ww_display_ratio(99.5, unit, false, WW_VOI_DICOM), 0.0, 1e-9) &&
          near(ww_display_ratio(100, unit, false, WW_VOI_DICOM), 1.0, 1e-9),
          "DICOM W=1 阈值");
    check(near(ww_display_ratio(100, sample, false, WW_VOI_SIGMOID), 0.5, 1e-9) &&
          near(ww_display_ratio(150, sample, false, WW_VOI_SIGMOID),
               1.0 / (1.0 + exp(-2.0)), 1e-9),
          "SIGMOID 中心与 L+W/2");

    printf("6) 位深\n");
    check(near(ww_max_stored(8), 255, 1e-9) &&
          near(ww_max_stored(12), 4095, 1e-9) &&
          near(ww_max_stored(16), 65535, 1e-9),
          "窗宽上限按位深 8/12/16");
    check(ww_min_auto_width(8) == 1.0 &&
          ww_min_auto_width(16) > ww_min_auto_width(8),
          "最小自动窗宽随位深增大");

    printf("\n%s（失败 %d 项）\n", g_failures == 0 ? "全部通过" : "存在失败", g_failures);
    free(px);
    free(hist);
    return g_failures == 0 ? 0 : 1;
}
