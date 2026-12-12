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
    LARGE_INTEGER frequency, counter;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart * 1000.0 / (double)frequency.QuadPart;
}
#else
#include <time.h>
static double now_ms(void)
{
    struct timespec timestamp;
    clock_gettime(CLOCK_MONOTONIC, &timestamp);
    return (double)timestamp.tv_sec * 1000.0 + (double)timestamp.tv_nsec / 1e6;
}
#endif

/* 与设计文档 8.1 节一致的 DICOM 线性 VOI LUT（C.11.2.1.2.1） */
static uint8_t voi_linear_dicom(double value, double center, double width)
{
    const double ymin = 0.0, ymax = 255.0;
    if (width < 1.0) {
        width = 1.0;
    }
    if (value <= center - 0.5 - (width - 1.0) * 0.5) {
        return (uint8_t)ymin;
    }
    if (value > center - 0.5 + (width - 1.0) * 0.5) {
        return (uint8_t)ymax;
    }
    {
        double y = ((value - (center - 0.5)) / (width - 1.0) + 0.5) *
                       (ymax - ymin) + ymin;
        return (uint8_t)(y + 0.5);
    }
}

/* 与设计一致：raw 为 16 位无符号存储值，LUT 覆盖 0..65535 */
static void lut_build(uint8_t lut[65536], double center, double width)
{
    for (uint32_t i = 0; i < 65536; ++i) {
        lut[i] = voi_linear_dicom((double)i, center, width);
    }
}

static volatile uint64_t g_sink;

int main(void)
{
    static uint8_t lut[65536];
    static const int k_sizes[] = { 256, 512, 1024, 2048, 4096 };

    lut_build(lut, 40.0, 400.0);

    printf("size          pixels      time       throughput\n");
    printf("--------------------------------------------------\n");

    for (size_t size_index = 0;
         size_index < sizeof(k_sizes) / sizeof(k_sizes[0]); ++size_index) {
        const int side = k_sizes[size_index];
        const size_t pixel_count = (size_t)side * (size_t)side;
        uint16_t *source = malloc(pixel_count * sizeof(*source));
        uint8_t *destination = malloc(pixel_count * sizeof(*destination));
        if (!source || !destination) {
            fprintf(stderr, "out of memory\n");
            free(source);
            free(destination);
            return 1;
        }

        /* 12 位值域 + 伪随机分布，避免 LUT 访问过于集中 */
        for (size_t i = 0; i < pixel_count; ++i) {
            source[i] = (uint16_t)(((i * 2654435761u) >> 20) & 0xFFFu);
        }

        for (size_t i = 0; i < pixel_count; ++i) {
            destination[i] = lut[source[i]];
        }

        const int repeat_count =
            pixel_count <= 1024u * 1024u ? 50 : 10;
        uint64_t checksum = 0;
        const double start_ms = now_ms();
        for (int repeat = 0; repeat < repeat_count; ++repeat) {
            for (size_t i = 0; i < pixel_count; ++i) {
                destination[i] = lut[source[i]];
            }
            checksum += destination[(size_t)repeat % pixel_count];
        }
        const double end_ms = now_ms();
        g_sink = checksum;

        const double elapsed_ms = (end_ms - start_ms) / (double)repeat_count;
        const double throughput_mpix_s =
            (double)pixel_count / 1e6 / (elapsed_ms / 1e3);
        printf("%4d x %-4d  %7.2f MP  %8.3f ms  %6.2f Mpix/s\n",
               side, side, (double)pixel_count / 1e6, elapsed_ms,
               throughput_mpix_s);

        free(source);
        free(destination);
    }

    return 0;
}
