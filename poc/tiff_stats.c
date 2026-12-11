/*
 * tiff_stats.c — 读取 16 位 TIFF 并输出尺寸/字节序/像素统计
 *
 * 用途：验证 libtiff 对大端/小端 16 位 TIFF 的读取，以及自动窗所需的
 *       min/max/百分位统计。
 * 构建（macOS / Homebrew）：
 *   cc -O2 -o tiff_stats poc/tiff_stats.c $(pkg-config --cflags --libs libtiff-4)
 * 运行：
 *   ./tiff_stats ~/data/1-views-2/0015-1.tif
 *
 * 预期（本机样本）：
 *   w=3008 h=2512 bps=16 spp=1 sampleformat=1 photo=1 orient=1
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

    TIFF *tif = TIFFOpen(argv[1], "r");
    if (!tif) {
        fprintf(stderr, "open failed: %s\n", argv[1]);
        return 1;
    }

    uint32_t w = 0, h = 0;
    uint16_t bps = 0, spp = 0, sf = 0, photo = 0, orient = 0;
    TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &w);
    TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &h);
    TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &bps);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLESPERPIXEL, &spp);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLEFORMAT, &sf);
    TIFFGetFieldDefaulted(tif, TIFFTAG_PHOTOMETRIC, &photo);
    TIFFGetFieldDefaulted(tif, TIFFTAG_ORIENTATION, &orient);

    printf("w=%u h=%u bps=%u spp=%u sampleformat=%u photo=%u orient=%u\n",
           w, h, bps, spp, sf, photo, orient);

    if (bps != 16 || spp != 1) {
        fprintf(stderr, "only 16-bit single-sample is handled by this PoC\n");
        TIFFClose(tif);
        return 0;
    }

    uint16_t *row = malloc((size_t)w * sizeof(uint16_t));
    if (!row) {
        TIFFClose(tif);
        return 1;
    }

    static uint64_t hist[65536];
    memset(hist, 0, sizeof(hist));

    uint32_t mn = 65535, mx = 0;
    unsigned long long sum = 0, n = 0;

    for (uint32_t y = 0; y < h; ++y) {
        if (TIFFReadScanline(tif, row, y, 0) < 0) {
            fprintf(stderr, "read failed at row %u\n", y);
            break;
        }
        for (uint32_t x = 0; x < w; ++x) {
            uint16_t v = row[x];
            if (v < mn) mn = v;
            if (v > mx) mx = v;
            hist[v]++;
            sum += v;
            n++;
        }
    }

    printf("min=%u max=%u mean=%.2f\n", mn, mx,
           n ? (double)sum / (double)n : 0.0);

    const double ps[] = { 0.1, 1.0, 5.0, 50.0, 95.0, 99.0, 99.9 };
    for (size_t i = 0; i < sizeof(ps) / sizeof(ps[0]); ++i) {
        uint64_t target = (uint64_t)(ps[i] / 100.0 * (double)n);
        uint64_t acc = 0;
        uint32_t idx = 0;
        for (; idx < 65536; ++idx) {
            acc += hist[idx];
            if (acc >= target) break;
        }
        printf("p%.1f=%u ", ps[i], idx);
    }
    printf("\n");

    free(row);
    TIFFClose(tif);
    return 0;
}
