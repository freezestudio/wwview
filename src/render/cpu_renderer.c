#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_render.h>

#include <ww/renderer.h>

struct ww_cpu_renderer {
    SDL_Renderer *renderer;
    SDL_Texture  *texture;
    int           width;
    int           height;
};

ww_error ww_cpu_renderer_create(SDL_Renderer *renderer, ww_cpu_renderer **out)
{
    if (!renderer || !out) return WW_ERR_IO;

    ww_cpu_renderer *cpu = calloc(1, sizeof(*cpu));
    if (!cpu) return WW_ERR_OOM;
    cpu->renderer = renderer;
    *out = cpu;
    return WW_OK;
}

void ww_cpu_renderer_destroy(ww_cpu_renderer *cpu)
{
    if (!cpu) return;
    SDL_DestroyTexture(cpu->texture);
    free(cpu);
}

static ww_error ensure_texture(ww_cpu_renderer *cpu, int width, int height)
{
    if (cpu->texture && cpu->width == width && cpu->height == height) {
        return WW_OK;
    }

    SDL_DestroyTexture(cpu->texture);
    cpu->texture = SDL_CreateTexture(cpu->renderer, SDL_PIXELFORMAT_ARGB8888,
                                     SDL_TEXTUREACCESS_STREAMING, width, height);
    if (!cpu->texture) {
        cpu->width = 0;
        cpu->height = 0;
        return WW_ERR_OOM;
    }
    cpu->width = width;
    cpu->height = height;
    return WW_OK;
}

static uint16_t sample_bilinear(const uint16_t *pixels, uint32_t width,
                                uint32_t height, double image_x,
                                double image_y)
{
    double sample_x = image_x - 0.5;
    double sample_y = image_y - 0.5;
    int64_t x0 = (int64_t)floor(sample_x);
    int64_t y0 = (int64_t)floor(sample_y);
    double fx = sample_x - (double)x0;
    double fy = sample_y - (double)y0;
    int64_t x1 = x0 + 1;
    int64_t y1 = y0 + 1;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x0 >= (int64_t)width) x0 = (int64_t)width - 1;
    if (x1 >= (int64_t)width) x1 = (int64_t)width - 1;
    if (y0 >= (int64_t)height) y0 = (int64_t)height - 1;
    if (y1 >= (int64_t)height) y1 = (int64_t)height - 1;

    double top_left = (double)pixels[(size_t)y0 * width + (size_t)x0];
    double top_right = (double)pixels[(size_t)y0 * width + (size_t)x1];
    double bottom_left = (double)pixels[(size_t)y1 * width + (size_t)x0];
    double bottom_right = (double)pixels[(size_t)y1 * width + (size_t)x1];
    double top = top_left * (1.0 - fx) + top_right * fx;
    double bottom = bottom_left * (1.0 - fx) + bottom_right * fx;
    double value = top * (1.0 - fy) + bottom * fy;
    if (value < 0.0) value = 0.0;
    if (value > 65535.0) value = 65535.0;
    return (uint16_t)(value + 0.5);
}

ww_error ww_cpu_renderer_draw(ww_cpu_renderer *cpu, const ww_image *image,
                              uint32_t frame_index,
                              const uint8_t lut[65536], const ww_view *view,
                              int viewport_width, int viewport_height,
                              bool linear_filter)
{
    if (!cpu || !image || !lut || !view) return WW_ERR_IO;
    if (viewport_width <= 0 || viewport_height <= 0) return WW_OK;
    if (image->frames > 0 && frame_index >= image->frames) {
        frame_index = image->frames - 1;
    }
    const uint16_t *frame_data =
        image->pixels + (size_t)frame_index * image->width * image->height;

    ww_error error = ensure_texture(cpu, viewport_width, viewport_height);
    if (error != WW_OK) return error;

    void *texture_pixels = NULL;
    int pitch = 0;
    if (!SDL_LockTexture(cpu->texture, NULL, &texture_pixels, &pitch)) {
        return WW_ERR_IO;
    }

    const uint32_t background = 0xFF101010u;
    for (int y = 0; y < viewport_height; ++y) {
        uint32_t *row =
            (uint32_t *)((uint8_t *)texture_pixels + (size_t)y * pitch);
        for (int x = 0; x < viewport_width; ++x) {
            double image_x = 0.0;
            double image_y = 0.0;
            ww_view_screen_to_image(view, image->width, image->height,
                                    (double)x + 0.5, (double)y + 0.5,
                                    &image_x, &image_y);
            if (image_x < 0.0 || image_y < 0.0 ||
                image_x >= (double)image->width ||
                image_y >= (double)image->height) {
                row[x] = background;
                continue;
            }

            uint16_t value = 0;
            if (linear_filter) {
                value = sample_bilinear(frame_data, image->width, image->height,
                                        image_x, image_y);
            } else {
                uint32_t px = (uint32_t)image_x;
                uint32_t py = (uint32_t)image_y;
                value = frame_data[(size_t)py * image->width + px];
            }
            uint8_t gray = lut[value];
            row[x] = 0xFF000000u | ((uint32_t)gray << 16) |
                     ((uint32_t)gray << 8) | gray;
        }
    }

    SDL_UnlockTexture(cpu->texture);

    SDL_SetRenderDrawColor(cpu->renderer, 16, 16, 16, 255);
    SDL_RenderClear(cpu->renderer);
    SDL_RenderTexture(cpu->renderer, cpu->texture, NULL, NULL);
    return WW_OK;
}
