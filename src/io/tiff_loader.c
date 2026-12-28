#include <stdlib.h>
#include <string.h>

#include <tiffio.h>

#include <ww/loader.h>

#include "../core/utf8_path.h"

static TIFF *open_tiff(const char *utf8_path)
{
#ifdef _WIN32
    wchar_t *wide_path = ww_utf8_to_wide(utf8_path);
    if (!wide_path) return NULL;
    TIFF *tiff = TIFFOpenW(wide_path, "r");
    free(wide_path);
    return tiff;
#else
    return TIFFOpen(utf8_path, "r");
#endif
}

ww_error ww_tiff_load_image(const char *utf8_path, ww_image **out)
{
    if (!utf8_path || !out) return WW_ERR_IO;
    *out = NULL;

    TIFF *tiff = open_tiff(utf8_path);
    if (!tiff) return WW_ERR_IO;

    uint32_t width = 0;
    uint32_t height = 0;
    uint16_t bits_per_sample = 0;
    uint16_t samples_per_pixel = 0;
    uint16_t sample_format = SAMPLEFORMAT_UINT;
    uint16_t photometric = PHOTOMETRIC_MINISBLACK;
    uint16_t orientation = ORIENTATION_TOPLEFT;
    uint16_t planar_config = PLANARCONFIG_CONTIG;

    TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &width);
    TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &height);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &bits_per_sample);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples_per_pixel);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLEFORMAT, &sample_format);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_PHOTOMETRIC, &photometric);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_ORIENTATION, &orientation);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_PLANARCONFIG, &planar_config);

    if (width == 0 || height == 0) {
        TIFFClose(tiff);
        return WW_ERR_CORRUPT;
    }
    if (samples_per_pixel != 1 ||
        (bits_per_sample != 8 && bits_per_sample != 16)) {
        TIFFClose(tiff);
        return WW_ERR_UNSUPPORTED;
    }
    if (sample_format != SAMPLEFORMAT_UINT &&
        sample_format != SAMPLEFORMAT_INT) {
        TIFFClose(tiff);
        return WW_ERR_UNSUPPORTED;
    }
    if (photometric != PHOTOMETRIC_MINISBLACK &&
        photometric != PHOTOMETRIC_MINISWHITE) {
        TIFFClose(tiff);
        return WW_ERR_UNSUPPORTED;
    }
    if (orientation != ORIENTATION_TOPLEFT ||
        planar_config != PLANARCONFIG_CONTIG) {
        TIFFClose(tiff);
        return WW_ERR_UNSUPPORTED;
    }
    if (TIFFIsTiled(tiff)) {
        TIFFClose(tiff);
        return WW_ERR_UNSUPPORTED;
    }

    ww_image *image = calloc(1, sizeof(*image));
    if (!image) {
        TIFFClose(tiff);
        return WW_ERR_OOM;
    }

    if ((size_t)width > SIZE_MAX / (size_t)height) {
        free(image);
        TIFFClose(tiff);
        return WW_ERR_CORRUPT;
    }
    size_t pixel_count = (size_t)width * height;
    if (pixel_count > SIZE_MAX / sizeof(uint16_t)) {
        free(image);
        TIFFClose(tiff);
        return WW_ERR_CORRUPT;
    }
    image->pixels = malloc(pixel_count * sizeof(uint16_t));
    if (!image->pixels) {
        free(image);
        TIFFClose(tiff);
        return WW_ERR_OOM;
    }

    image->width = width;
    image->height = height;
    image->frames = 1;
    image->bits_stored = bits_per_sample;
    image->owned = true;
    image->monochrome1 = photometric == PHOTOMETRIC_MINISWHITE;
    image->scale.slope = 1.0;
    image->scale.intercept = 0.0;
    image->scale.is_float = false;
    image->exclusion.enabled = false;

    bool is_signed = sample_format == SAMPLEFORMAT_INT;
    image->sample_kind = is_signed ? WW_SAMPLE_INT : WW_SAMPLE_UINT;
    image->scale.storage_offset = is_signed
        ? (bits_per_sample == 16 ? 32768.0 : 128.0)
        : 0.0;

    tmsize_t scanline_size = TIFFScanlineSize(tiff);
    size_t bytes_per_sample = bits_per_sample / 8;
    if (scanline_size < 0 ||
        (size_t)scanline_size < (size_t)width * bytes_per_sample) {
        ww_image_free(image);
        TIFFClose(tiff);
        return WW_ERR_CORRUPT;
    }

    void *row = malloc((size_t)scanline_size);
    if (!row) {
        ww_image_free(image);
        TIFFClose(tiff);
        return WW_ERR_OOM;
    }

    for (uint32_t y = 0; y < height; ++y) {
        if (TIFFReadScanline(tiff, row, y, 0) < 0) {
            free(row);
            ww_image_free(image);
            TIFFClose(tiff);
            return WW_ERR_CORRUPT;
        }

        uint16_t *destination = image->pixels + (size_t)y * width;
        if (bits_per_sample == 16) {
            const uint16_t *source = row;
            for (uint32_t x = 0; x < width; ++x) {
                uint16_t raw = source[x];
                if (is_signed) {
                    int32_t signed_value = (int16_t)raw;
                    destination[x] = (uint16_t)(signed_value + 32768);
                } else {
                    destination[x] = raw;
                }
            }
        } else {
            const uint8_t *source = row;
            for (uint32_t x = 0; x < width; ++x) {
                uint8_t raw = source[x];
                if (is_signed) {
                    int32_t signed_value = (int8_t)raw;
                    destination[x] = (uint16_t)(signed_value + 128);
                } else {
                    destination[x] = raw;
                }
            }
        }
    }

    free(row);
    TIFFClose(tiff);
    *out = image;
    return WW_OK;
}
