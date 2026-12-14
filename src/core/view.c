#include <math.h>

#include <ww/view.h>

static void display_size(const ww_view *view, uint32_t image_width,
                         uint32_t image_height, double *width, double *height)
{
    if (view->rotation == 1 || view->rotation == 3) {
        *width = (double)image_height;
        *height = (double)image_width;
    } else {
        *width = (double)image_width;
        *height = (double)image_height;
    }
}

void ww_view_fit(ww_view *view, double image_width, double image_height,
                 double viewport_width, double viewport_height)
{
    double width = image_width;
    double height = image_height;

    if (view->rotation == 1 || view->rotation == 3) {
        width = image_height;
        height = image_width;
    }

    if (width <= 0.0 || height <= 0.0 || viewport_width <= 0.0 ||
        viewport_height <= 0.0) {
        view->scale = 1.0;
        view->x = 0.0;
        view->y = 0.0;
        return;
    }

    double scale_x = viewport_width / width;
    double scale_y = viewport_height / height;
    view->scale = fmin(scale_x, scale_y);
    if (view->scale <= 0.0) view->scale = 1.0;

    view->x = (viewport_width - width * view->scale) * 0.5;
    view->y = (viewport_height - height * view->scale) * 0.5;
}

void ww_view_zoom_at(ww_view *view, double screen_x, double screen_y,
                     double factor)
{
    if (factor <= 0.0) return;

    double old_scale = view->scale > 0.0 ? view->scale : 1.0;
    double lower = 0.001;
    double upper = 512.0;
    /* fit 可能让当前比例越过限制（例如很小的图像被放大数百倍）。
     * 此时把边界扩到当前比例，避免第一次滚轮就突然跳到边界。 */
    if (old_scale < lower) lower = old_scale;
    if (old_scale > upper) upper = old_scale;

    double new_scale = old_scale * factor;
    if (new_scale < lower) new_scale = lower;
    if (new_scale > upper) new_scale = upper;
    if (new_scale == old_scale) {
        view->scale = old_scale;
        return;
    }

    double ratio = new_scale / old_scale;
    view->x = screen_x - (screen_x - view->x) * ratio;
    view->y = screen_y - (screen_y - view->y) * ratio;
    view->scale = new_scale;
}

void ww_view_pan(ww_view *view, double dx, double dy)
{
    view->x += dx;
    view->y += dy;
}

void ww_view_screen_to_image(const ww_view *view,
                             uint32_t image_width, uint32_t image_height,
                             double screen_x, double screen_y,
                             double *image_x, double *image_y)
{
    double width = 0.0;
    double height = 0.0;
    display_size(view, image_width, image_height, &width, &height);

    double dx = (screen_x - view->x) / view->scale;
    double dy = (screen_y - view->y) / view->scale;

    if (view->flip_horizontal) dx = width - dx;
    if (view->flip_vertical) dy = height - dy;

    double ix = 0.0;
    double iy = 0.0;
    switch (view->rotation) {
    case 1:
        ix = dy;
        iy = (double)image_height - dx;
        break;
    case 2:
        ix = (double)image_width - dx;
        iy = (double)image_height - dy;
        break;
    case 3:
        ix = (double)image_width - dy;
        iy = dx;
        break;
    default:
        ix = dx;
        iy = dy;
        break;
    }

    *image_x = ix;
    *image_y = iy;
}

void ww_view_image_to_screen(const ww_view *view,
                             uint32_t image_width, uint32_t image_height,
                             double image_x, double image_y,
                             double *screen_x, double *screen_y)
{
    double width = 0.0;
    double height = 0.0;
    display_size(view, image_width, image_height, &width, &height);

    double dx = image_x;
    double dy = image_y;
    switch (view->rotation) {
    case 1:
        dx = (double)image_height - image_y;
        dy = image_x;
        break;
    case 2:
        dx = (double)image_width - image_x;
        dy = (double)image_height - image_y;
        break;
    case 3:
        dx = image_y;
        dy = (double)image_width - image_x;
        break;
    default:
        break;
    }

    if (view->flip_horizontal) dx = width - dx;
    if (view->flip_vertical) dy = height - dy;

    *screen_x = view->x + dx * view->scale;
    *screen_y = view->y + dy * view->scale;
}
