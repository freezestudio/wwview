#ifndef WW_FONT_H
#define WW_FONT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <SDL3/SDL.h>

typedef struct ww_font ww_font;

ww_font *ww_font_create_default(SDL_Renderer *renderer, float pixel_size);
void     ww_font_destroy(ww_font *font);
bool     ww_font_rebuild(ww_font *font, const char *const *labels,
                         size_t label_count);
bool     ww_font_can_render(const ww_font *font, const char *text);
void     ww_font_draw(const ww_font *font, const char *text, float x, float y,
                      SDL_Color color);
float    ww_font_height(const ww_font *font);
float    ww_font_text_width(const ww_font *font, const char *text);
/* 与 ww_font_create_default 使用相同的系统字体查找顺序。 */
const char *ww_font_default_path(void);

#endif
