/*
 * tiff_loader_poc.c — 读取 16 位 TIFF 并输出尺寸/字节序/像素统计
 *
 * 用途：验证 libtiff 对大端/小端 16 位 TIFF 的读取，以及自动窗所需的
 *       min/max/百分位统计。
 * 构建（macOS / Homebrew）：
 *   cc -O2 -o tiff_loader_poc poc/tiff_loader_poc.c \
 *      $(pkg-config --cflags --libs libtiff-4)
 * 运行：
 *   ./tiff_loader_poc ~/data/1-views-2/0015-1.tif
 *
 * 预期（本机样本）：
 *   width=3008 height=2512 bits_per_sample=16 samples_per_pixel=1
 *   sample_format=1 photometric=1 orientation=1
 *   min=0 max=64075 mean=32199.02
 *   p0.1=614 p1.0=3057 p5.0=3857 p50.0=28875 p95.0=59757 p99.0=59778 p99.9=59825
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <tiffio.h>

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s file.tif\n", argv[0]);
        return 2;
    }

    TIFF *tiff = TIFFOpen(argv[1], "r");
    if (!tiff) {
        fprintf(stderr, "open failed: %s\n", argv[1]);
        return 1;
    }

    uint32_t width = 0, height = 0;
    uint16_t bits_per_sample = 0, samples_per_pixel = 0;
    uint16_t sample_format = 0, photometric = 0, orientation = 0;
    TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &width);
    TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &height);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &bits_per_sample);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples_per_pixel);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLEFORMAT, &sample_format);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_PHOTOMETRIC, &photometric);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_ORIENTATION, &orientation);

    printf("width=%u height=%u bits_per_sample=%u samples_per_pixel=%u "
           "sample_format=%u photometric=%u orientation=%u\n",
           width, height, bits_per_sample, samples_per_pixel,
           sample_format, photometric, orientation);

    if (bits_per_sample != 16 || samples_per_pixel != 1) {
        fprintf(stderr, "only 16-bit single-sample is handled by this PoC\n");
        TIFFClose(tiff);
        return 0;
    }

    uint16_t *row = malloc((size_t)width * sizeof(uint16_t));
    if (!row) {
        TIFFClose(tiff);
        return 1;
    }

    static uint64_t histogram[65536];
    memset(histogram, 0, sizeof(histogram));

    uint32_t min_value = 65535, max_value = 0;
    unsigned long long sum = 0, count = 0;

    for (uint32_t y = 0; y < height; ++y) {
        if (TIFFReadScanline(tiff, row, y, 0) < 0) {
            fprintf(stderr, "read failed at row %u\n", y);
            break;
        }
        for (uint32_t x = 0; x < width; ++x) {
            uint16_t v = row[x];
            if (v < min_value) min_value = v;
            if (v > max_value) max_value = v;
            histogram[v]++;
            sum += v;
            count++;
        }
    }

    printf("min=%u max=%u mean=%.2f\n", min_value, max_value,
           count ? (double)sum / (double)count : 0.0);

    const double percentiles[] = { 0.1, 1.0, 5.0, 50.0, 95.0, 99.0, 99.9 };
    for (size_t i = 0; i < sizeof(percentiles) / sizeof(percentiles[0]); ++i) {
        uint64_t target_count =
            (uint64_t)(percentiles[i] / 100.0 * (double)count);
        uint64_t accumulated = 0;
        uint32_t bin_index = 0;
        for (; bin_index < 65536; ++bin_index) {
            accumulated += histogram[bin_index];
            if (accumulated >= target_count) break;
        }
        printf("p%.1f=%u ", percentiles[i], bin_index);
    }
    printf("\n");

    free(row);
    TIFFClose(tiff);
    return 0;
}
