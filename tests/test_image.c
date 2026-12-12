#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ww/error.h>
#include <ww/image.h>

static int g_failures;

static void check(bool condition, const char *what)
{
    printf("  [%s] %s\n", condition ? "OK" : "FAIL", what);
    if (!condition) ++g_failures;
}

int main(void)
{
    printf("1) max value\n");
    check(ww_image_max_value(0) == 65535.0, "0 bits -> 16-bit max");
    check(ww_image_max_value(8) == 255.0, "8-bit max");
    check(ww_image_max_value(12) == 4095.0, "12-bit max");
    check(ww_image_max_value(16) == 65535.0, "16-bit max");

    printf("2) free owned pixels\n");
    ww_image *image = calloc(1, sizeof(*image));
    if (!image) return 1;
    image->pixels = malloc(16 * sizeof(uint16_t));
    if (!image->pixels) {
        free(image);
        return 1;
    }
    image->owned = true;
    ww_image_free(image);
    check(true, "freed without crash");

    printf("3) error strings\n");
    check(strcmp(ww_error_string(WW_OK), "ok") == 0, "ok string");
    check(ww_error_string(WW_ERR_CORRUPT) != NULL, "corrupt string");

    printf("\n%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL",
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
