#include <stdlib.h>

#include <ww/image.h>

void ww_image_free(ww_image *image)
{
    if (!image) return;
    if (image->owned) free(image->pixels);
    free(image);
}

double ww_image_max_value(uint32_t bits)
{
    if (bits == 0 || bits >= 16) return 65535.0;
    return (double)((1u << bits) - 1u);
}
