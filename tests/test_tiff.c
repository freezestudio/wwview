#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <tiffio.h>

#include <ww/loader.h>

#ifndef WW_TEST_TMP_DIR
#define WW_TEST_TMP_DIR "."
#endif

static int g_failures;

static void check(bool condition, const char *what)
{
    printf("  [%s] %s\n", condition ? "OK" : "FAIL", what);
    if (!condition) ++g_failures;
}

static void make_path(char *path, size_t size, const char *name)
{
    snprintf(path, size, "%s/%s", WW_TEST_TMP_DIR, name);
}

static void write_header(TIFF *tiff, uint32_t width, uint32_t height,
                         uint16_t bits_per_sample, uint16_t sample_format,
                         uint16_t photometric)
{
    TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, width);
    TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, height);
    TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, bits_per_sample);
    TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 1);
    TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT, sample_format);
    TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, photometric);
    TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
    TIFFSetField(tiff, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
    TIFFSetField(tiff, TIFFTAG_ROWSPERSTRIP, height);
}

static void test_valid_unsigned_and_signed(void)
{
    printf("1) valid 16-bit TIFF\n");
    char path[512];
    make_path(path, sizeof(path), "wwview_valid_u16.tif");
    TIFF *tiff = TIFFOpen(path, "w");
    if (!tiff) {
        check(false, "create TIFF");
        return;
    }
    write_header(tiff, 2, 2, 16, SAMPLEFORMAT_UINT, PHOTOMETRIC_MINISBLACK);
    uint16_t rows[2][2] = { { 0, 1000 }, { 2000, 65535 } };
    TIFFWriteScanline(tiff, rows[0], 0, 0);
    TIFFWriteScanline(tiff, rows[1], 1, 0);
    TIFFClose(tiff);

    ww_image *image = NULL;
    ww_error error = ww_image_load(path, &image);
    check(error == WW_OK, "unsigned load ok");
    if (error == WW_OK && image) {
        check(image->pixels[0] == 0 && image->pixels[1] == 1000 &&
                  image->pixels[2] == 2000 && image->pixels[3] == 65535,
              "unsigned pixels match");
        ww_image_free(image);
    }
    remove(path);

    make_path(path, sizeof(path), "wwview_valid_i16.tif");
    tiff = TIFFOpen(path, "w");
    if (!tiff) return;
    write_header(tiff, 2, 2, 16, SAMPLEFORMAT_INT, PHOTOMETRIC_MINISBLACK);
    int16_t signed_rows[2][2] = { { -32768, -1 }, { 0, 32767 } };
    TIFFWriteScanline(tiff, signed_rows[0], 0, 0);
    TIFFWriteScanline(tiff, signed_rows[1], 1, 0);
    TIFFClose(tiff);

    image = NULL;
    error = ww_image_load(path, &image);
    check(error == WW_OK, "signed load ok");
    if (error == WW_OK && image) {
        check(image->scale.storage_offset == 32768.0 &&
                  image->pixels[0] == 0 && image->pixels[1] == 32767 &&
                  image->pixels[2] == 32768 && image->pixels[3] == 65535,
              "signed pixels normalized with offset");
        ww_image_free(image);
    }
    remove(path);
}

static void test_unsupported_formats(void)
{
    printf("2) unsupported format rejection\n");
    char path[512];
    make_path(path, sizeof(path), "wwview_float16.tif");
    TIFF *tiff = TIFFOpen(path, "w");
    if (!tiff) return;
    write_header(tiff, 2, 2, 16, SAMPLEFORMAT_IEEEFP, PHOTOMETRIC_MINISBLACK);
    uint16_t row[2] = { 0, 0 };
    TIFFWriteScanline(tiff, row, 0, 0);
    TIFFWriteScanline(tiff, row, 1, 0);
    TIFFClose(tiff);

    ww_image *image = NULL;
    check(ww_image_load(path, &image) == WW_ERR_UNSUPPORTED,
          "16-bit float TIFF rejected");
    if (image) ww_image_free(image);
    remove(path);

    make_path(path, sizeof(path), "wwview_palette.tif");
    tiff = TIFFOpen(path, "w");
    if (!tiff) return;
    write_header(tiff, 2, 2, 8, SAMPLEFORMAT_UINT, PHOTOMETRIC_PALETTE);
    uint16_t palette[256 * 3] = { 0 };
    TIFFSetField(tiff, TIFFTAG_COLORMAP, palette, palette, palette);
    uint8_t byte_row[2] = { 1, 2 };
    TIFFWriteScanline(tiff, byte_row, 0, 0);
    TIFFWriteScanline(tiff, byte_row, 1, 0);
    TIFFClose(tiff);

    image = NULL;
    check(ww_image_load(path, &image) == WW_ERR_UNSUPPORTED,
          "palette TIFF rejected");
    if (image) ww_image_free(image);
    remove(path);
}

int main(void)
{
    test_valid_unsigned_and_signed();
    test_unsupported_formats();

    printf("\n%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL",
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
