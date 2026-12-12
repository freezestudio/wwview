#include <ww/lut.h>

void ww_lut_build(const ww_image *image, ww_window window, ww_voi_mode mode,
                  bool invert, uint8_t lut[65536])
{
    bool flip = invert ^ image->monochrome1 ^
                ww_scale_flips_display(&image->scale);

    for (uint32_t raw = 0; raw < 65536; ++raw) {
        double storage = (double)raw;
        double modality = ww_scale_to_modality(&image->scale, storage);
        double ratio = ww_voi_ratio(modality, window, false, mode);
        uint8_t gray = (uint8_t)(ratio * 255.0 + 0.5);
        lut[raw] = flip ? (uint8_t)(255 - gray) : gray;
    }
}
