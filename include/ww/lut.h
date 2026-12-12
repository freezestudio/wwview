#ifndef WW_LUT_H
#define WW_LUT_H

#include <stdbool.h>
#include <stdint.h>

#include <ww/image.h>
#include <ww/window.h>

void ww_lut_build(const ww_image *image, ww_window window, ww_voi_mode mode,
                  bool invert, uint8_t lut[65536]);

#endif
