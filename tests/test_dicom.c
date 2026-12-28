#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ww/ww.h>

#ifndef WW_FIXTURE_DIR
#define WW_FIXTURE_DIR "tests/fixtures"
#endif

#ifndef WW_TEST_TMP_DIR
#define WW_TEST_TMP_DIR "."
#endif

static int g_failures;

static void check(bool condition, const char *what)
{
    printf("  [%s] %s\n", condition ? "OK" : "FAIL", what);
    if (!condition) ++g_failures;
}

static void check_multiframe(const char *name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", WW_FIXTURE_DIR, name);

    ww_image *image = NULL;
    ww_error error = ww_image_load(path, &image);
    check(error == WW_OK, "load");
    if (error != WW_OK || !image) return;

    check(image->width == 4 && image->height == 4, "dimensions");
    check(image->frames == 2, "two frames");

    size_t frame_pixels = (size_t)image->width * image->height;
    const uint16_t *frame0 = image->pixels;
    const uint16_t *frame1 = image->pixels + frame_pixels;
    check(frame0[0] == 10 && frame0[15] == 25, "frame 0 values");
    check(frame1[0] == 1000 && frame1[15] == 1015, "frame 1 values");

    ww_image_free(image);
}

/* ---- 合成最小 DICOM 夹具（Implicit VR Little Endian） ---- */

static void put_u16_le(FILE *file, uint16_t value)
{
    uint8_t bytes[2] = { (uint8_t)(value & 0xFFu), (uint8_t)(value >> 8) };
    fwrite(bytes, 1, sizeof(bytes), file);
}

static void put_u32_le(FILE *file, uint32_t value)
{
    uint8_t bytes[4] = {
        (uint8_t)(value & 0xFFu),
        (uint8_t)((value >> 8) & 0xFFu),
        (uint8_t)((value >> 16) & 0xFFu),
        (uint8_t)((value >> 24) & 0xFFu),
    };
    fwrite(bytes, 1, sizeof(bytes), file);
}

/* 组 0002 始终使用 Explicit VR Little Endian。 */
static void meta_ui(FILE *file, uint16_t element, const char *value)
{
    put_u16_le(file, 0x0002);
    put_u16_le(file, element);
    fwrite("UI", 1, 2, file);
    size_t length = strlen(value);
    size_t padded = length + (length & 1u);
    put_u16_le(file, (uint16_t)padded);
    fwrite(value, 1, length, file);
    if (length & 1u) fputc(0, file);
}

static void implicit_tag(FILE *file, uint16_t group, uint16_t element,
                         const void *data, uint32_t length)
{
    put_u16_le(file, group);
    put_u16_le(file, element);
    put_u32_le(file, length);
    if (length > 0) fwrite(data, 1, length, file);
}

static void implicit_us(FILE *file, uint16_t group, uint16_t element,
                        uint16_t value)
{
    uint8_t bytes[2] = { (uint8_t)(value & 0xFFu), (uint8_t)(value >> 8) };
    implicit_tag(file, group, element, bytes, 2);
}

static void implicit_string(FILE *file, uint16_t group, uint16_t element,
                            const char *value)
{
    size_t length = strlen(value);
    size_t padded = length + (length & 1u);
    char buffer[256];
    if (padded > sizeof(buffer)) padded = sizeof(buffer);
    memset(buffer, ' ', padded);
    memcpy(buffer, value, length);
    implicit_tag(file, group, element, buffer, (uint32_t)padded);
}

static FILE *begin_dicom(const char *filename, const char *syntax,
                         char *path, size_t path_size)
{
    snprintf(path, path_size, "%s/%s", WW_TEST_TMP_DIR, filename);
    FILE *file = fopen(path, "wb");
    if (!file) {
        printf("  [FAIL] cannot create %s\n", path);
        ++g_failures;
        return NULL;
    }

    uint8_t preamble[128] = {0};
    fwrite(preamble, 1, sizeof(preamble), file);
    fwrite("DICM", 1, 4, file);
    meta_ui(file, 0x0010, syntax);
    return file;
}

static void write_image_attributes(FILE *file, uint16_t rows, uint16_t columns,
                                   uint16_t bits_allocated,
                                   uint16_t bits_stored,
                                   uint16_t pixel_representation,
                                   const char *photometric)
{
    implicit_us(file, 0x0028, 0x0002, 1);
    implicit_us(file, 0x0028, 0x0010, rows);
    implicit_us(file, 0x0028, 0x0011, columns);
    implicit_us(file, 0x0028, 0x0100, bits_allocated);
    implicit_us(file, 0x0028, 0x0101, bits_stored);
    implicit_us(file, 0x0028, 0x0102, (uint16_t)(bits_stored - 1));
    implicit_us(file, 0x0028, 0x0103, pixel_representation);
    implicit_string(file, 0x0028, 0x0004, photometric);
}

static void explicit_tag(FILE *file, uint16_t group, uint16_t element,
                         const char *vr, const void *data, uint32_t length)
{
    put_u16_le(file, group);
    put_u16_le(file, element);
    fwrite(vr, 1, 2, file);
    if (!strcmp(vr, "OB") || !strcmp(vr, "OW") || !strcmp(vr, "OF") ||
        !strcmp(vr, "SQ") || !strcmp(vr, "UN") || !strcmp(vr, "UT")) {
        put_u16_le(file, 0);
        put_u32_le(file, length);
    } else {
        put_u16_le(file, (uint16_t)length);
    }
    if (length > 0) fwrite(data, 1, length, file);
}

static void explicit_us(FILE *file, uint16_t group, uint16_t element,
                        uint16_t value)
{
    uint8_t bytes[2] = { (uint8_t)(value & 0xFFu), (uint8_t)(value >> 8) };
    explicit_tag(file, group, element, "US", bytes, 2);
}

static void explicit_string(FILE *file, uint16_t group, uint16_t element,
                            const char *vr, const char *value)
{
    size_t length = strlen(value);
    size_t padded = length + (length & 1u);
    char buffer[256];
    if (padded > sizeof(buffer)) padded = sizeof(buffer);
    memset(buffer, ' ', padded);
    memcpy(buffer, value, length);
    explicit_tag(file, group, element, vr, buffer, (uint32_t)padded);
}

static void write_explicit_image_attributes(FILE *file, uint16_t rows,
                                            uint16_t columns,
                                            uint16_t bits_allocated,
                                            uint16_t bits_stored,
                                            uint16_t pixel_representation,
                                            const char *photometric)
{
    explicit_us(file, 0x0028, 0x0002, 1);
    explicit_us(file, 0x0028, 0x0010, rows);
    explicit_us(file, 0x0028, 0x0011, columns);
    explicit_us(file, 0x0028, 0x0100, bits_allocated);
    explicit_us(file, 0x0028, 0x0101, bits_stored);
    explicit_us(file, 0x0028, 0x0102, (uint16_t)(bits_stored - 1));
    explicit_us(file, 0x0028, 0x0103, pixel_representation);
    explicit_string(file, 0x0028, 0x0004, "CS", photometric);
}

static void write_pixels_u16(FILE *file, const uint16_t *pixels, size_t count)
{
    uint8_t *bytes = malloc(count * 2);
    if (!bytes) {
        printf("  [FAIL] out of memory\n");
        ++g_failures;
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        bytes[i * 2] = (uint8_t)(pixels[i] & 0xFFu);
        bytes[i * 2 + 1] = (uint8_t)(pixels[i] >> 8);
    }
    implicit_tag(file, 0x7FE0, 0x0010, bytes, (uint32_t)(count * 2));
    free(bytes);
}

static void test_bits12_signed(void)
{
    printf("3) 12-bit signed pixel normalization\n");
    char path[512];
    const char *syntax = "1.2.840.10008.1.2";
    FILE *file = begin_dicom("bits12_signed.dcm", syntax, path, sizeof(path));
    if (!file) return;

    write_image_attributes(file, 2, 2, 16, 12, 1, "MONOCHROME2");
    const uint16_t raw[4] = { 0x0FFF, 0x0800, 0x0000, 0x07FF };
    write_pixels_u16(file, raw, 4);
    fclose(file);

    ww_image *image = NULL;
    ww_error error = ww_image_load(path, &image);
    check(error == WW_OK, "load");
    if (error != WW_OK || !image) return;

    check(image->bits_stored == 12, "bits stored");
    check(image->sample_kind == WW_SAMPLE_INT, "signed sample kind");
    check(image->scale.storage_offset == 2048.0, "storage offset 2048");
    const uint16_t expected[4] = { 2047, 0, 2048, 4095 };
    bool pixels_match = image->pixels[0] == expected[0] &&
                        image->pixels[1] == expected[1] &&
                        image->pixels[2] == expected[2] &&
                        image->pixels[3] == expected[3];
    check(pixels_match, "bit mask + sign extension + offset");

    check(ww_scale_to_modality(&image->scale, 2047) == -1.0, "-1 modality");
    check(ww_scale_to_modality(&image->scale, 0) == -2048.0, "-2048 modality");
    check(ww_scale_to_modality(&image->scale, 4095) == 2047.0, "2047 modality");

    ww_image_free(image);
}

static void test_monochrome1(void)
{
    printf("4) MONOCHROME1 LUT flip\n");
    char path[512];
    const char *syntax = "1.2.840.10008.1.2";
    FILE *file = begin_dicom("monochrome1.dcm", syntax, path, sizeof(path));
    if (!file) return;

    write_image_attributes(file, 2, 2, 16, 16, 0, "MONOCHROME1");
    const uint16_t raw[4] = { 0, 1000, 2000, 4095 };
    write_pixels_u16(file, raw, 4);
    fclose(file);

    ww_image *image = NULL;
    ww_error error = ww_image_load(path, &image);
    check(error == WW_OK, "load");
    if (error != WW_OK || !image) return;

    check(image->monochrome1, "monochrome1 flag");
    uint8_t lut[65536];
    ww_window window = { .level = 2047.5, .width = 4095.0 };
    ww_lut_build(image, window, WW_VOI_DICOM, false, lut);
    check(lut[0] == 255, "low value renders white");
    check(lut[4095] == 0, "high value renders black");
    check(lut[0] > lut[4095], "display order flipped");

    ww_image_free(image);
}

static void test_padding(void)
{
    printf("5) PixelPadding exclusion\n");
    char path[512];
    const char *syntax = "1.2.840.10008.1.2";
    FILE *file = begin_dicom("padding.dcm", syntax, path, sizeof(path));
    if (!file) return;

    write_image_attributes(file, 2, 2, 16, 16, 0, "MONOCHROME2");
    implicit_us(file, 0x0028, 0x0120, 0);
    implicit_us(file, 0x0028, 0x0121, 10);
    const uint16_t raw[4] = { 0, 10, 100, 200 };
    write_pixels_u16(file, raw, 4);
    fclose(file);

    ww_image *image = NULL;
    ww_error error = ww_image_load(path, &image);
    check(error == WW_OK, "load");
    if (error != WW_OK || !image) return;

    check(image->exclusion.enabled, "exclusion enabled");
    check(image->exclusion.low == 0.0 && image->exclusion.high == 10.0,
          "padding range [0,10]");

    uint32_t histogram[65536];
    ww_stats stats = ww_stats_compute(image->pixels, 4, image->exclusion,
                                      histogram);
    check(stats.min_value == 100.0, "min excludes padding");
    check(stats.max_value == 200.0, "max excludes padding");
    check(histogram[0] == 0 && histogram[10] == 0, "histogram excludes padding");
    check(histogram[100] == 1 && histogram[200] == 1, "histogram keeps data");

    ww_image_free(image);
}

static void test_windows_and_voi(void)
{
    printf("6) multi-value window + VOILUTFunction\n");
    char path[512];
    const char *syntax = "1.2.840.10008.1.2";
    FILE *file = begin_dicom("multi_window.dcm", syntax, path, sizeof(path));
    if (!file) return;

    write_image_attributes(file, 2, 2, 16, 16, 0, "MONOCHROME2");
    implicit_string(file, 0x0028, 0x1050, "100\\300");
    implicit_string(file, 0x0028, 0x1051, "50\\400");
    implicit_string(file, 0x0028, 0x1056, "SIGMOID");
    const uint16_t raw[4] = { 0, 100, 200, 300 };
    write_pixels_u16(file, raw, 4);
    fclose(file);

    ww_dicom *dicom = NULL;
    ww_error error = ww_dicom_open(path, &dicom);
    check(error == WW_OK, "open");
    if (error == WW_OK && dicom) {
        ww_dicom_meta meta;
        error = ww_dicom_get_meta(dicom, &meta);
        check(error == WW_OK, "meta");
        check(meta.has_window && meta.window_count == 2, "two windows parsed");
        check(meta.window_centers[0] == 100.0 &&
              meta.window_centers[1] == 300.0, "window centers");
        check(meta.window_widths[0] == 50.0 &&
              meta.window_widths[1] == 400.0, "window widths");
        check(!strcmp(meta.voi_lut_function, "SIGMOID"),
              "VOILUTFunction parsed");
        ww_dicom_close(dicom);
    }

    ww_image *image = NULL;
    error = ww_image_load(path, &image);
    check(error == WW_OK, "image load");
    if (error == WW_OK && image) {
        check(image->window_count == 2, "image exposes two windows");
        check(image->window_centers[0] == 100.0 &&
              image->window_centers[1] == 300.0, "image window centers");
        check(image->window_widths[0] == 50.0 &&
              image->window_widths[1] == 400.0, "image window widths");
        check(image->voi_sigmoid, "image sigmoid flag");
        ww_image_free(image);
    }
}

static void test_unsupported_transfer_syntaxes(void)
{
    printf("7) unsupported transfer syntaxes\n");
    const char *syntaxes[] = {
        "1.2.840.10008.1.2.4.50",  /* JPEG Baseline */
        "1.2.840.10008.1.2.1.99",  /* Deflated Explicit VR LE */
    };
    const char *names[] = { "unsupported_jpeg.dcm", "unsupported_deflated.dcm" };
    const uint16_t raw[4] = { 1, 2, 3, 4 };

    for (size_t i = 0; i < 2; ++i) {
        char path[512];
        FILE *file = begin_dicom(names[i], syntaxes[i], path, sizeof(path));
        if (!file) continue;
        if (i == 0) {
            /* JPEG 基线传输语法的数据集为 Explicit VR Little Endian。 */
            write_explicit_image_attributes(file, 2, 2, 8, 8, 0,
                                            "MONOCHROME2");
            const uint8_t jpeg_pixels[4] = { 1, 2, 3, 4 };
            explicit_tag(file, 0x7FE0, 0x0010, "OB", jpeg_pixels, 4);
        } else {
            write_image_attributes(file, 2, 2, 8, 8, 0, "MONOCHROME2");
            write_pixels_u16(file, raw, 4);
        }
        fclose(file);

        ww_image *image = NULL;
        ww_error error = ww_image_load(path, &image);
        if (error != WW_ERR_UNSUPPORTED) {
            printf("    %s -> %s\n", names[i], ww_error_string(error));
        }
        check(error == WW_ERR_UNSUPPORTED, names[i]);
        if (image) ww_image_free(image);
    }
}

static void test_malformed_elements(void)
{
    printf("8) malformed element lengths / missing PixelData\n");
    char path[512];
    const char *syntax = "1.2.840.10008.1.2";

    /* 末尾出现长度 0 的 US 元素，必须返回 CORRUPT 而不是越界读取。 */
    FILE *file = begin_dicom("malformed_us.dcm", syntax, path, sizeof(path));
    if (file) {
        write_image_attributes(file, 2, 2, 16, 16, 0, "MONOCHROME2");
        implicit_tag(file, 0x0028, 0x0010, NULL, 0);
        fclose(file);
        ww_image *image = NULL;
        check(ww_image_load(path, &image) == WW_ERR_CORRUPT,
              "truncated US length rejected");
        if (image) ww_image_free(image);
    }

    /* 没有 PixelData 元素。 */
    file = begin_dicom("missing_pixels.dcm", syntax, path, sizeof(path));
    if (file) {
        write_image_attributes(file, 2, 2, 16, 16, 0, "MONOCHROME2");
        fclose(file);
        ww_image *image = NULL;
        check(ww_image_load(path, &image) == WW_ERR_CORRUPT,
              "missing PixelData rejected");
        if (image) ww_image_free(image);
    }

    /* PixelData 声明长度不足。 */
    file = begin_dicom("short_pixels.dcm", syntax, path, sizeof(path));
    if (file) {
        write_image_attributes(file, 2, 2, 16, 16, 0, "MONOCHROME2");
        const uint8_t short_pixels[2] = { 1, 2 };
        implicit_tag(file, 0x7FE0, 0x0010, short_pixels, 2);
        fclose(file);
        ww_image *image = NULL;
        check(ww_image_load(path, &image) == WW_ERR_CORRUPT,
              "declared PixelData length enforced");
        if (image) ww_image_free(image);
    }

    /* 超大 DS 指数不得触发整数溢出或产生非有限窗值。 */
    file = begin_dicom("huge_exponent.dcm", syntax, path, sizeof(path));
    if (file) {
        write_image_attributes(file, 2, 2, 16, 16, 0, "MONOCHROME2");
        implicit_string(file, 0x0028, 0x1050, "1e9999999999");
        implicit_string(file, 0x0028, 0x1051, "100");
        const uint16_t raw[4] = { 0, 100, 200, 300 };
        write_pixels_u16(file, raw, 4);
        fclose(file);
        ww_dicom *dicom = NULL;
        check(ww_dicom_open(path, &dicom) == WW_OK,
              "huge DS exponent parsed safely");
        if (dicom) {
            ww_dicom_meta meta;
            if (ww_dicom_get_meta(dicom, &meta) == WW_OK) {
                check(isfinite(meta.window_centers[0]),
                      "window center stays finite");
            }
            ww_dicom_close(dicom);
        }
    }

    /* 负数与超大 NumberOfFrames。 */
    file = begin_dicom("bad_frames.dcm", syntax, path, sizeof(path));
    if (file) {
        write_image_attributes(file, 2, 2, 16, 16, 0, "MONOCHROME2");
        implicit_string(file, 0x0028, 0x0008, "-2");
        const uint16_t raw[4] = { 0, 1, 2, 3 };
        write_pixels_u16(file, raw, 4);
        fclose(file);
        ww_image *image = NULL;
        check(ww_image_load(path, &image) == WW_ERR_CORRUPT,
              "negative NumberOfFrames rejected");
        if (image) ww_image_free(image);
    }
}

static void test_high_bit_normalization(void)
{
    printf("9) HighBit normalization\n");
    char path[512];
    FILE *file = begin_dicom("highbit.dcm", "1.2.840.10008.1.2", path,
                             sizeof(path));
    if (!file) return;
    implicit_us(file, 0x0028, 0x0002, 1);
    implicit_us(file, 0x0028, 0x0010, 2);
    implicit_us(file, 0x0028, 0x0011, 2);
    implicit_us(file, 0x0028, 0x0100, 16);
    implicit_us(file, 0x0028, 0x0101, 12);
    implicit_us(file, 0x0028, 0x0102, 15);
    implicit_us(file, 0x0028, 0x0103, 0);
    implicit_string(file, 0x0028, 0x0004, "MONOCHROME2");
    const uint16_t raw[4] = { 0x1230, 0xF000, 0x0010, 0x7890 };
    write_pixels_u16(file, raw, 4);
    fclose(file);

    ww_image *image = NULL;
    ww_error error = ww_image_load(path, &image);
    check(error == WW_OK, "load");
    if (error != WW_OK || !image) return;
    check(image->pixels[0] == 0x123 && image->pixels[1] == 0xF00 &&
              image->pixels[2] == 0x001 && image->pixels[3] == 0x789,
          "bits shifted down from HighBit");
    ww_image_free(image);
}

static void test_unsupported_photometric(void)
{
    printf("10) unsupported photometric\n");
    char path[512];
    FILE *file = begin_dicom("palette.dcm", "1.2.840.10008.1.2", path,
                             sizeof(path));
    if (!file) return;
    write_image_attributes(file, 2, 2, 8, 8, 0, "PALETTE COLOR");
    const uint16_t raw[4] = { 1, 2, 3, 4 };
    write_pixels_u16(file, raw, 4);
    fclose(file);
    ww_image *image = NULL;
    check(ww_image_load(path, &image) == WW_ERR_UNSUPPORTED,
          "palette color rejected");
    if (image) ww_image_free(image);
}

int main(void)
{
    printf("1) uncompressed multi-frame\n");
    check_multiframe("multiframe.dcm");
    printf("2) RLE multi-frame\n");
    check_multiframe("multiframe_rle.dcm");

    test_bits12_signed();
    test_monochrome1();
    test_padding();
    test_windows_and_voi();
    test_unsupported_transfer_syntaxes();
    test_malformed_elements();
    test_high_bit_normalization();
    test_unsupported_photometric();

    printf("\n%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL",
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
