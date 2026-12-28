#ifndef WW_NUKLEAR_UI_H
#define WW_NUKLEAR_UI_H

#include <stdbool.h>

#include <SDL3/SDL.h>

typedef struct ww_app_state ww_app_state;

bool ww_ui_init(SDL_Window *window, SDL_Renderer *renderer);
void ww_ui_shutdown(void);

void ww_ui_input_begin(void);
void ww_ui_handle_event(const SDL_Event *event);
void ww_ui_input_end(void);
void ww_ui_discard_frame(void);
void ww_ui_set_scale(float scale);

bool ww_ui_build(ww_app_state *state);
void ww_ui_render(SDL_Renderer *renderer);
bool ww_ui_contains(float window_x, float window_y);
bool ww_ui_histogram_bounds(SDL_FRect *out);
bool ww_ui_histogram_plot_bounds(SDL_FRect *out);
float ww_ui_histogram_header_height(void);

#endif
