#ifndef WW_VIEW_H
#define WW_VIEW_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    double scale;
    double x;
    double y;
    int    rotation;          /* 0..3，顺时针 90° */
    bool   flip_horizontal;
    bool   flip_vertical;
} ww_view;

void ww_view_fit(ww_view *view, double image_width, double image_height,
                 double viewport_width, double viewport_height);
void ww_view_zoom_at(ww_view *view, double screen_x, double screen_y,
                     double factor);
void ww_view_pan(ww_view *view, double dx, double dy);

void ww_view_screen_to_image(const ww_view *view,
                             uint32_t image_width, uint32_t image_height,
                             double screen_x, double screen_y,
                             double *image_x, double *image_y);
void ww_view_image_to_screen(const ww_view *view,
                             uint32_t image_width, uint32_t image_height,
                             double image_x, double image_y,
                             double *screen_x, double *screen_y);

#endif
