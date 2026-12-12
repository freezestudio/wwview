#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ww/loader.h>

#ifndef WW_FIXTURE_DIR
#define WW_FIXTURE_DIR "tests/fixtures"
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

int main(void)
{
    printf("1) uncompressed multi-frame\n");
    check_multiframe("multiframe.dcm");
    printf("2) RLE multi-frame\n");
    check_multiframe("multiframe_rle.dcm");

    printf("\n%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL",
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
