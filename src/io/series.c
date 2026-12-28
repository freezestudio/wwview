#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ww/dicom.h>
#include <ww/loader.h>

#include "../core/utf8_path.h"

static bool has_extension(const char *path, const char *extension)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return false;
    return !strcmp(dot, extension);
}

static int32_t storage_value(int32_t value, bool is_signed, uint32_t bits)
{
    if (!is_signed) return value;
    return value + (int32_t)(1u << (bits - 1));
}

static bool equals_ignore_case(const char *left, const char *right)
{
    while (*left && *right) {
        unsigned char a = (unsigned char)*left++;
        unsigned char b = (unsigned char)*right++;
        if (a >= 'a' && a <= 'z') a = (unsigned char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (unsigned char)(b - 'a' + 'A');
        if (a != b) return false;
    }
    return *left == 0 && *right == 0;
}

ww_error ww_dicom_load_image(const char *utf8_path, ww_image **out)
{
    if (!utf8_path || !out) return WW_ERR_IO;
    *out = NULL;

    ww_dicom *dicom = NULL;
    ww_error error = ww_dicom_open(utf8_path, &dicom);
    if (error != WW_OK) return error;

    ww_dicom_meta meta;
    error = ww_dicom_get_meta(dicom, &meta);
    if (error != WW_OK) {
        ww_dicom_close(dicom);
        return error;
    }

    uint16_t *pixels = NULL;
    size_t count = 0;
    int owned = 0;
    error = ww_dicom_read_pixels(dicom, &pixels, &count, &owned);
    if (error != WW_OK) {
        ww_dicom_close(dicom);
        return error;
    }

    ww_image *image = calloc(1, sizeof(*image));
    if (!image) {
        if (owned) free(pixels);
        ww_dicom_close(dicom);
        return WW_ERR_OOM;
    }

    image->width = meta.width;
    image->height = meta.height;
    image->frames = meta.frames ? meta.frames : 1;
    image->pixels = pixels;
    image->bits_stored = meta.bits_stored;
    image->sample_kind = meta.pixel_representation ? WW_SAMPLE_INT
                                                   : WW_SAMPLE_UINT;
    image->scale.slope = meta.rescale_slope;
    image->scale.intercept = meta.rescale_intercept;
    image->scale.storage_offset = meta.pixel_representation
        ? (double)(1u << (meta.bits_stored - 1))
        : 0.0;
    image->scale.is_float = false;
    image->monochrome1 = !strcmp(meta.photometric, "MONOCHROME1");
    image->owned = true;
    image->exclusion.enabled = false;
    snprintf(image->modality, sizeof(image->modality), "%s", meta.modality);
    if (equals_ignore_case(meta.modality, "CT")) {
        snprintf(image->modality_unit, sizeof(image->modality_unit), "HU");
    }
    image->window_count = meta.window_count > WW_MAX_WINDOW_PRESETS
        ? WW_MAX_WINDOW_PRESETS : meta.window_count;
    for (int i = 0; i < image->window_count; ++i) {
        image->window_centers[i] = meta.window_centers[i];
        image->window_widths[i] = meta.window_widths[i];
    }
    image->voi_sigmoid = equals_ignore_case(meta.voi_lut_function, "SIGMOID");

    if (meta.has_padding) {
        double low = (double)storage_value(meta.padding_value,
                                           meta.pixel_representation != 0,
                                           meta.bits_stored);
        double high = meta.has_padding_range
            ? (double)storage_value(meta.padding_range_limit,
                                    meta.pixel_representation != 0,
                                    meta.bits_stored)
            : low;
        if (low > high) {
            double temporary = low;
            low = high;
            high = temporary;
        }
        image->exclusion.enabled = true;
        image->exclusion.low = low;
        image->exclusion.high = high;
    }

    ww_dicom_close(dicom);
    *out = image;
    return WW_OK;
}

ww_error ww_image_load(const char *utf8_path, ww_image **out)
{
    if (!utf8_path || !out) return WW_ERR_IO;
    *out = NULL;

    if (has_extension(utf8_path, ".dcm") || has_extension(utf8_path, ".dicom")) {
        return ww_dicom_load_image(utf8_path, out);
    }
    if (has_extension(utf8_path, ".tif") || has_extension(utf8_path, ".tiff")) {
        return ww_tiff_load_image(utf8_path, out);
    }

    FILE *file = ww_fopen_utf8(utf8_path, "rb");
    if (!file) return WW_ERR_IO;

    uint8_t header[132] = {0};
    size_t read_count = fread(header, 1, sizeof(header), file);
    fclose(file);

    if (read_count >= 132 && !memcmp(header + 128, "DICM", 4)) {
        return ww_dicom_load_image(utf8_path, out);
    }
    if (read_count >= 4 &&
        ((!memcmp(header, "II*\0", 4)) || (!memcmp(header, "MM\0*", 4)))) {
        return ww_tiff_load_image(utf8_path, out);
    }

    return WW_ERR_UNSUPPORTED;
}
