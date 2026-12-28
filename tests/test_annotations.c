#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ww/annotations.h>

#ifdef _MSC_VER
#define strdup _strdup
#endif

static int g_failures;

static void check(bool condition, const char *what)
{
    printf("  [%s] %s\n", condition ? "OK" : "FAIL", what);
    if (!condition) ++g_failures;
}

static ww_annotations make_polygon(void)
{
    ww_annotations annotations;
    ww_annotations_init(&annotations);
    annotations.image_width = 100;
    annotations.image_height = 100;
    annotations.count = 1;
    annotations.capacity = 1;
    annotations.shapes = calloc(1, sizeof(ww_shape));

    ww_shape *shape = &annotations.shapes[0];
    shape->type = WW_SHAPE_POLYGON;
    shape->label = strdup("lesion");
    shape->point_count = 4;
    shape->points = malloc(8 * sizeof(double));
    double points[] = { 10, 10, 50, 10, 50, 50, 10, 50 };
    memcpy(shape->points, points, sizeof(points));
    shape->visible = true;
    shape->source_index = 0;
    ww_annotations_color_for_label(shape->label, shape->color);
    return annotations;
}

int main(void)
{
    ww_annotations annotations = make_polygon();
    ww_view view = { .scale = 1.0, .x = 0.0, .y = 0.0 };

    printf("1) hit test\n");
    ww_annotation_hit interior =
        ww_annotation_hit_test(&annotations, &view, 30, 30, 6);
    check(interior.shape_index == 0 && !interior.on_vertex, "inside");

    ww_annotation_hit vertex =
        ww_annotation_hit_test(&annotations, &view, 10, 10, 6);
    check(vertex.shape_index == 0 && vertex.on_vertex &&
              vertex.vertex_index == 0,
          "vertex priority");

    ww_annotation_hit miss =
        ww_annotation_hit_test(&annotations, &view, 90, 90, 6);
    check(miss.shape_index == -1, "outside miss");

    printf("2) move / vertex / undo / redo\n");
    ww_annotation_select(&annotations, 0);
    ww_annotation_push_undo(&annotations);
    ww_annotation_move(&annotations, 0, 5, 5);
    check(fabs(annotations.shapes[0].points[0] - 15.0) < 1e-9,
          "move applies delta");

    ww_annotation_move_vertex(&annotations, 0, 2, 60, 60);
    check(fabs(annotations.shapes[0].points[4] - 60.0) < 1e-9,
          "vertex move");

    check(ww_annotation_undo(&annotations), "undo");
    check(fabs(annotations.shapes[0].points[0] - 10.0) < 1e-9,
          "undo restores");

    check(ww_annotation_redo(&annotations), "redo");
    check(fabs(annotations.shapes[0].points[4] - 60.0) < 1e-9,
          "redo restores");

    printf("3) delete / undo\n");
    check(ww_annotation_delete(&annotations, 0), "delete");
    check(annotations.count == 0, "count after delete");
    check(ww_annotation_undo(&annotations), "undo delete");
    check(annotations.count == 1, "count after undo");

    printf("4) visibility\n");
    ww_annotation_toggle_visible(&annotations, 0);
    check(!annotations.shapes[0].visible, "hidden");
    ww_annotation_toggle_visible(&annotations, 0);
    check(annotations.shapes[0].visible, "shown");

    printf("5) circle bounds\n");
    ww_annotations circle;
    ww_annotations_init(&circle);
    circle.image_width = 100;
    circle.image_height = 100;
    circle.count = 1;
    circle.capacity = 1;
    circle.shapes = calloc(1, sizeof(ww_shape));
    if (!circle.shapes) return 1;
    circle.shapes[0].type = WW_SHAPE_CIRCLE;
    circle.shapes[0].point_count = 2;
    circle.shapes[0].points = malloc(4 * sizeof(double));
    if (!circle.shapes[0].points) return 1;
    double circle_points[] = { 50, 50, 30, 50 };
    memcpy(circle.shapes[0].points, circle_points, sizeof(circle_points));
    circle.shapes[0].visible = true;
    circle.shapes[0].source_index = 0;
    ww_annotation_move(&circle, 0, 50, 0);
    check(fabs(circle.shapes[0].points[0] - 80.0) < 1e-9,
          "circle right edge clamped to image");
    ww_annotation_move(&circle, 0, 0, 50);
    check(fabs(circle.shapes[0].points[1] - 80.0) < 1e-9,
          "circle bottom edge clamped to image");
    ww_annotations_free(&circle);

    ww_annotations_free(&annotations);
    printf("\n%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL",
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
