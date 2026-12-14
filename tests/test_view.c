#include <math.h>
#include <stdbool.h>
#include <stdio.h>

#include <ww/view.h>

static int g_failures;

static void check(bool condition, const char *what)
{
    printf("  [%s] %s\n", condition ? "OK" : "FAIL", what);
    if (!condition) ++g_failures;
}

static bool near(double a, double b)
{
    return fabs(a - b) < 1e-6;
}

int main(void)
{
    printf("1) fit\n");
    ww_view view = {0};
    ww_view_fit(&view, 100.0, 200.0, 200.0, 200.0);
    check(near(view.scale, 1.0), "scale = min(2,1)");
    check(near(view.x, 50.0) && near(view.y, 0.0), "centered");

    printf("2) zoom / pan\n");
    ww_view_zoom_at(&view, 100.0, 100.0, 2.0);
    check(near(view.scale, 2.0), "zoom doubles scale");
    ww_view pan_view = { .scale = 1.5, .x = 20.0, .y = 30.0 };
    ww_view_pan(&pan_view, 10.0, -5.0);
    check(near(pan_view.x, 30.0) && near(pan_view.y, 25.0),
          "pan offsets origin");

    printf("3) zoom anchor and limits\n");
    ww_view anchor = { .scale = 2.0, .x = 10.0, .y = 20.0 };
    double before_x = 0.0;
    double before_y = 0.0;
    double after_x = 0.0;
    double after_y = 0.0;
    ww_view_screen_to_image(&anchor, 100, 200, 150.0, 160.0, &before_x,
                            &before_y);
    ww_view_zoom_at(&anchor, 150.0, 160.0, 1.7);
    ww_view_screen_to_image(&anchor, 100, 200, 150.0, 160.0, &after_x,
                            &after_y);
    check(near(before_x, after_x) && near(before_y, after_y),
          "zoom keeps point under cursor");

    ww_view big = { .scale = 200.0, .x = 0.0, .y = 0.0 };
    ww_view_zoom_at(&big, 100.0, 100.0, 1.0 / 1.1);
    check(big.scale > 181.0 && big.scale < 182.0,
          "zoom out from fit does not jump");
    ww_view_zoom_at(&big, 100.0, 100.0, 1.1);
    check(near(big.scale, 200.0), "zoom back to fit scale");

    ww_view upper = { .scale = 500.0 };
    ww_view_zoom_at(&upper, 0.0, 0.0, 2.0);
    check(near(upper.scale, 512.0), "upper zoom limit");
    ww_view lower = { .scale = 0.002 };
    ww_view_zoom_at(&lower, 0.0, 0.0, 0.5);
    check(near(lower.scale, 0.001), "lower zoom limit");

    printf("4) screen <-> image roundtrip\n");
    ww_view view2 = { .scale = 1.5, .x = 20.0, .y = 30.0 };
    for (int rotation = 0; rotation < 4; ++rotation) {
        view2.rotation = rotation;
        for (int flip = 0; flip < 4; ++flip) {
            view2.flip_horizontal = (flip & 1) != 0;
            view2.flip_vertical = (flip & 2) != 0;
            double sx = 0.0;
            double sy = 0.0;
            double ix = 0.0;
            double iy = 0.0;
            ww_view_image_to_screen(&view2, 100, 200, 37.5, 88.5, &sx, &sy);
            ww_view_screen_to_image(&view2, 100, 200, sx, sy, &ix, &iy);
            check(near(ix, 37.5) && near(iy, 88.5),
                  "roundtrip rotation/flip");
        }
    }

    printf("\n%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL",
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
