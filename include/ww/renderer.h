#ifndef WW_RENDERER_H
#define WW_RENDERER_H

#include <stdbool.h>
#include <stdint.h>

#include <SDL3/SDL_render.h>

#include <ww/error.h>
#include <ww/image.h>
#include <ww/view.h>

typedef struct ww_cpu_renderer ww_cpu_renderer;

ww_error ww_cpu_renderer_create(SDL_Renderer *renderer, ww_cpu_renderer **out);
void     ww_cpu_renderer_destroy(ww_cpu_renderer *renderer);
ww_error ww_cpu_renderer_draw(ww_cpu_renderer *renderer, const ww_image *image,
                              uint32_t frame_index,
                              const uint8_t lut[65536], const ww_view *view,
                              int viewport_width, int viewport_height,
                              bool linear_filter);

#endif
