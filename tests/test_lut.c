#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <ww/lut.h>

static int g_failures;

static void check(bool condition, const char *what)
{
    printf("  [%s] %s\n", condition ? "OK" : "FAIL", what);
    if (!condition) ++g_failures;
}

int main(void)
{
    uint8_t lut[65536];
    ww_image image = {0};
    image.bits_stored = 16;
    image.sample_kind = WW_SAMPLE_UINT;
    image.scale.slope = 1.0;
    image.scale.intercept = 0.0;
    image.scale.storage_offset = 0.0;

    ww_window window = { .level = 100.0, .width = 100.0 };
    ww_lut_build(&image, window, WW_VOI_DICOM, false, lut);

    printf("1) unsigned DICOM LUT\n");
    check(lut[0] == 0, "below window -> 0");
    check(lut[50] == 0, "lower edge -> 0");
    check(lut[65535] == 255, "above window -> 255");
    check(lut[100] > 100 && lut[100] < 160, "center is mid gray");

    printf("2) invert\n");
    ww_lut_build(&image, window, WW_VOI_DICOM, true, lut);
    check(lut[0] == 255 && lut[65535] == 0, "invert flips endpoints");

    printf("3) MONOCHROME1\n");
    image.monochrome1 = true;
    ww_lut_build(&image, window, WW_VOI_DICOM, false, lut);
    check(lut[0] == 255, "monochrome1 inverts display");
    image.monochrome1 = false;

    printf("4) signed storage + rescale\n");
    image.sample_kind = WW_SAMPLE_INT;
    image.scale.intercept = -1024.0;
    image.scale.storage_offset = 32768.0;
    ww_window hu = { .level = -1024.0, .width = 100.0 };
    ww_lut_build(&image, hu, WW_VOI_DICOM, false, lut);
    check(lut[0] == 0, "low storage maps to 0");
    check(lut[32768] > 100 && lut[32768] < 160, "storage 32768 maps to center");
    check(lut[65535] == 255, "high storage maps to 255");

    printf("5) negative slope\n");
    image.scale.slope = -1.0;
    image.scale.intercept = -1024.0;
    ww_lut_build(&image, hu, WW_VOI_DICOM, false, lut);
    check(lut[0] == 0, "negative slope above-window maps to 0");
    check(lut[32768] > 100 && lut[32768] < 160,
          "negative slope center remains mid gray");

    printf("\n%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL",
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
