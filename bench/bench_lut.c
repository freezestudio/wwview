/*
 * bench_lut.c — 16 位像素 → 8 位显示的窗宽窗位 LUT 映射基准
 *
 * 用途：验证“整幅图像逐像素 LUT 映射”的吞吐，作为渲染方案选型依据。
 * 构建：cc -O3 -o bench_lut bench/bench_lut.c
 * 运行：./bench_lut
 *
 * 说明：实际查看器按“屏幕可见像素”渲染，开销通常低于本基准。
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
static double now_ms(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}
#else
#include <time.h>
static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}
#endif

/* 与设计文档 6.2 节一致的 DICOM 线性 VOI LUT（C.11.2.1.2.1） */
static uint8_t voi_linear(double x, double c, double w)
{
    const double ymin = 0.0, ymax = 255.0;
    if (w < 1.0) {
        w = 1.0;
    }
    if (x <= c - 0.5 - (w - 1.0) * 0.5) {
        return (uint8_t)ymin;
    }
    if (x > c - 0.5 + (w - 1.0) * 0.5) {
        return (uint8_t)ymax;
    }
    {
        double y = ((x - (c - 0.5)) / (w - 1.0) + 0.5) * (ymax - ymin) + ymin;
        return (uint8_t)(y + 0.5);
    }
}

static void build_lut(uint8_t lut[65536], double center, double width)
{
    for (uint32_t i = 0; i < 65536; ++i) {
        lut[i] = voi_linear((double)(int16_t)i, center, width);
    }
}

static volatile uint64_t g_sink;

int main(void)
{
    static uint8_t lut[65536];
    static const int sizes[] = { 256, 512, 1024, 2048, 4096 };

    build_lut(lut, 40.0, 400.0);

    printf("size          pixels      time       throughput\n");
    printf("--------------------------------------------------\n");

    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
        const int n = sizes[s];
        const size_t px = (size_t)n * (size_t)n;
        uint16_t *src = malloc(px * sizeof(*src));
        uint8_t *dst = malloc(px * sizeof(*dst));
        if (!src || !dst) {
            fprintf(stderr, "out of memory\n");
            free(src);
            free(dst);
            return 1;
        }

        /* 12 位值域 + 伪随机分布，避免 LUT 访问过于集中 */
        for (size_t i = 0; i < px; ++i) {
            src[i] = (uint16_t)(((i * 2654435761u) >> 20) & 0xFFFu);
        }

        for (size_t i = 0; i < px; ++i) {
            dst[i] = lut[src[i]];
        }

        const int reps = px <= 1024u * 1024u ? 50 : 10;
        uint64_t acc = 0;
        const double t0 = now_ms();
        for (int r = 0; r < reps; ++r) {
            for (size_t i = 0; i < px; ++i) {
                dst[i] = lut[src[i]];
            }
            acc += dst[(size_t)r % px];
        }
        const double t1 = now_ms();
        g_sink = acc;

        const double per = (t1 - t0) / (double)reps;
        const double mpix = (double)px / 1e6 / (per / 1e3);
        printf("%4d x %-4d  %7.2f MP  %8.3f ms  %6.2f Mpix/s\n",
               n, n, (double)px / 1e6, per, mpix);

        free(src);
        free(dst);
    }

    return 0;
}
