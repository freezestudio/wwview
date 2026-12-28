#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <ww/annotations.h>

typedef struct {
    ww_shape *shapes;
    uint32_t  count;
    uint32_t  capacity;
} ww_snapshot;

struct ww_annotation_history {
    ww_snapshot *undo;
    size_t       undo_count;
    size_t       undo_capacity;
    ww_snapshot *redo;
    size_t       redo_count;
    size_t       redo_capacity;
};

static char *duplicate_string(const char *text)
{
    if (!text) return NULL;
    size_t length = strlen(text);
    char *copy = malloc(length + 1);
    if (!copy) return NULL;
    memcpy(copy, text, length + 1);
    return copy;
}

static void shape_free(ww_shape *shape)
{
    if (!shape) return;
    free(shape->label);
    free(shape->source_shape_type);
    free(shape->points);
    *shape = (ww_shape){0};
}

static void annotations_clear_shapes(ww_annotations *annotations)
{
    for (uint32_t i = 0; i < annotations->count; ++i) {
        shape_free(&annotations->shapes[i]);
    }
    free(annotations->shapes);
    annotations->shapes = NULL;
    annotations->count = 0;
    annotations->capacity = 0;
    annotations->selected_index = -1;
}

static bool copy_shape(ww_shape *destination, const ww_shape *source)
{
    *destination = *source;
    destination->label = duplicate_string(source->label);
    destination->source_shape_type = duplicate_string(source->source_shape_type);
    if ((source->label && !destination->label) ||
        (source->source_shape_type && !destination->source_shape_type)) {
        free(destination->label);
        free(destination->source_shape_type);
        *destination = (ww_shape){0};
        return false;
    }

    destination->points = NULL;
    if (source->point_count > 0) {
        destination->points =
            malloc((size_t)source->point_count * 2 * sizeof(double));
        if (!destination->points) {
            free(destination->label);
            free(destination->source_shape_type);
            *destination = (ww_shape){0};
            return false;
        }
        memcpy(destination->points, source->points,
               (size_t)source->point_count * 2 * sizeof(double));
    }
    destination->point_count = source->point_count;
    return true;
}

static ww_snapshot snapshot_capture(const ww_annotations *annotations)
{
    ww_snapshot snapshot = {0};
    if (annotations->count == 0) return snapshot;

    snapshot.shapes = calloc(annotations->count, sizeof(ww_shape));
    if (!snapshot.shapes) return snapshot;

    for (uint32_t i = 0; i < annotations->count; ++i) {
        if (!copy_shape(&snapshot.shapes[i], &annotations->shapes[i])) {
            for (uint32_t j = 0; j < i; ++j) shape_free(&snapshot.shapes[j]);
            free(snapshot.shapes);
            return (ww_snapshot){0};
        }
    }
    snapshot.count = annotations->count;
    snapshot.capacity = annotations->count;
    return snapshot;
}

static void snapshot_free(ww_snapshot *snapshot)
{
    if (!snapshot) return;
    for (uint32_t i = 0; i < snapshot->count; ++i) {
        shape_free(&snapshot->shapes[i]);
    }
    free(snapshot->shapes);
    *snapshot = (ww_snapshot){0};
}

static void snapshot_replace(ww_annotations *annotations, ww_snapshot *snapshot)
{
    annotations_clear_shapes(annotations);
    annotations->shapes = snapshot->shapes;
    annotations->count = snapshot->count;
    annotations->capacity = snapshot->capacity;
    annotations->selected_index = -1;
    annotations->dirty = true;
    *snapshot = (ww_snapshot){0};
}

static bool snapshot_push(ww_snapshot **array, size_t *count, size_t *capacity,
                          ww_snapshot snapshot)
{
    if (*count == *capacity) {
        size_t next = *capacity ? *capacity * 2 : 8;
        ww_snapshot *resized = realloc(*array, next * sizeof(ww_snapshot));
        if (!resized) return false;
        *array = resized;
        *capacity = next;
    }
    (*array)[(*count)++] = snapshot;
    return true;
}

static ww_annotation_history *history_get(ww_annotations *annotations,
                                          bool create)
{
    if (annotations->history || !create) return annotations->history;
    annotations->history = calloc(1, sizeof(ww_annotation_history));
    return annotations->history;
}

static void history_trim(ww_annotation_history *history)
{
    while (history->undo_count > 100) {
        snapshot_free(&history->undo[0]);
        memmove(&history->undo[0], &history->undo[1],
                (history->undo_count - 1) * sizeof(ww_snapshot));
        --history->undo_count;
    }
}

void ww_annotations_init(ww_annotations *annotations)
{
    if (!annotations) return;
    *annotations = (ww_annotations){ .selected_index = -1 };
}

void ww_annotations_free(ww_annotations *annotations)
{
    if (!annotations) return;
    annotations_clear_shapes(annotations);
    free(annotations->image_path);
    free(annotations->source_path);
    annotations->image_path = NULL;
    annotations->source_path = NULL;

    if (annotations->history) {
        for (size_t i = 0; i < annotations->history->undo_count; ++i) {
            snapshot_free(&annotations->history->undo[i]);
        }
        for (size_t i = 0; i < annotations->history->redo_count; ++i) {
            snapshot_free(&annotations->history->redo[i]);
        }
        free(annotations->history->undo);
        free(annotations->history->redo);
        free(annotations->history);
        annotations->history = NULL;
    }
    annotations->dirty = false;
    annotations->edit_mode = false;
    annotations->source_size_mismatch = false;
}

void ww_annotation_select(ww_annotations *annotations, int32_t index)
{
    if (!annotations) return;
    if (index < 0 || (uint32_t)index >= annotations->count) {
        annotations->selected_index = -1;
    } else {
        annotations->selected_index = index;
    }
}

void ww_annotation_push_undo(ww_annotations *annotations)
{
    if (!annotations) return;
    ww_annotation_history *history = history_get(annotations, true);
    if (!history) return;

    for (size_t i = 0; i < history->redo_count; ++i) {
        snapshot_free(&history->redo[i]);
    }
    history->redo_count = 0;

    ww_snapshot snapshot = snapshot_capture(annotations);
    if (annotations->count > 0 && !snapshot.shapes) return;
    if (!snapshot_push(&history->undo, &history->undo_count,
                       &history->undo_capacity, snapshot)) {
        snapshot_free(&snapshot);
        return;
    }
    history_trim(history);
}

bool ww_annotation_undo(ww_annotations *annotations)
{
    if (!annotations || !annotations->history ||
        annotations->history->undo_count == 0) {
        return false;
    }
    ww_annotation_history *history = annotations->history;
    ww_snapshot current = snapshot_capture(annotations);
    if (annotations->count > 0 && !current.shapes) return false;
    if (!snapshot_push(&history->redo, &history->redo_count,
                       &history->redo_capacity, current)) {
        snapshot_free(&current);
        return false;
    }

    ww_snapshot previous = history->undo[--history->undo_count];
    snapshot_replace(annotations, &previous);
    return true;
}

bool ww_annotation_redo(ww_annotations *annotations)
{
    if (!annotations || !annotations->history ||
        annotations->history->redo_count == 0) {
        return false;
    }
    ww_annotation_history *history = annotations->history;
    ww_snapshot current = snapshot_capture(annotations);
    if (annotations->count > 0 && !current.shapes) return false;
    if (!snapshot_push(&history->undo, &history->undo_count,
                       &history->undo_capacity, current)) {
        snapshot_free(&current);
        return false;
    }

    ww_snapshot next = history->redo[--history->redo_count];
    snapshot_replace(annotations, &next);
    return true;
}

static void shape_vertex(const ww_shape *shape, int32_t index, double *x,
                         double *y)
{
    if (shape->type == WW_SHAPE_RECTANGLE && shape->point_count >= 2) {
        double x0 = shape->points[0];
        double y0 = shape->points[1];
        double x1 = shape->points[2];
        double y1 = shape->points[3];
        switch (index & 3) {
        case 0: *x = x0; *y = y0; break;
        case 1: *x = x1; *y = y0; break;
        case 2: *x = x1; *y = y1; break;
        default: *x = x0; *y = y1; break;
        }
        return;
    }
    if (shape->point_count == 0) {
        *x = 0.0;
        *y = 0.0;
        return;
    }
    uint32_t vertex = (uint32_t)index < shape->point_count
        ? (uint32_t)index
        : shape->point_count - 1;
    *x = shape->points[vertex * 2];
    *y = shape->points[vertex * 2 + 1];
}

static int32_t shape_vertex_count(const ww_shape *shape)
{
    switch (shape->type) {
    case WW_SHAPE_RECTANGLE:
        return shape->point_count >= 2 ? 4 : 0;
    case WW_SHAPE_POLYGON:
    case WW_SHAPE_LINE:
    case WW_SHAPE_POINT:
        return (int32_t)shape->point_count;
    case WW_SHAPE_CIRCLE:
        return shape->point_count >= 2 ? 2 : 0;
    default:
        return 0;
    }
}

static void shape_bounds(const ww_shape *shape, double *min_x, double *min_y,
                         double *max_x, double *max_y)
{
    *min_x = *min_y = DBL_MAX;
    *max_x = *max_y = -DBL_MAX;
    if (shape->type == WW_SHAPE_CIRCLE && shape->point_count >= 2) {
        double cx = shape->points[0];
        double cy = shape->points[1];
        double radius = hypot(shape->points[2] - cx, shape->points[3] - cy);
        *min_x = cx - radius;
        *max_x = cx + radius;
        *min_y = cy - radius;
        *max_y = cy + radius;
        return;
    }
    int32_t count = shape_vertex_count(shape);
    for (int32_t i = 0; i < count; ++i) {
        double x = 0.0;
        double y = 0.0;
        shape_vertex(shape, i, &x, &y);
        if (x < *min_x) *min_x = x;
        if (y < *min_y) *min_y = y;
        if (x > *max_x) *max_x = x;
        if (y > *max_y) *max_y = y;
    }
    if (count == 0) {
        *min_x = *min_y = *max_x = *max_y = 0.0;
    }
}

static double distance_point_segment(double px, double py, double x1,
                                     double y1, double x2, double y2,
                                     double *t)
{
    double dx = x2 - x1;
    double dy = y2 - y1;
    double length_squared = dx * dx + dy * dy;
    double projection = 0.0;
    if (length_squared > 1e-12) {
        projection = ((px - x1) * dx + (py - y1) * dy) / length_squared;
        if (projection < 0.0) projection = 0.0;
        if (projection > 1.0) projection = 1.0;
    }
    if (t) *t = projection;
    double nx = x1 + projection * dx;
    double ny = y1 + projection * dy;
    return hypot(px - nx, py - ny);
}

static bool point_in_polygon(double px, double py, const ww_shape *shape)
{
    int32_t count = shape_vertex_count(shape);
    if (count < 3) return false;
    bool inside = false;
    for (int32_t i = 0, j = count - 1; i < count; j = i++) {
        double xi = 0.0;
        double yi = 0.0;
        double xj = 0.0;
        double yj = 0.0;
        shape_vertex(shape, i, &xi, &yi);
        shape_vertex(shape, j, &xj, &yj);
        bool intersects = ((yi > py) != (yj > py)) &&
            (px < (xj - xi) * (py - yi) / (yj - yi) + xi);
        if (intersects) inside = !inside;
    }
    return inside;
}

ww_annotation_hit ww_annotation_hit_test(const ww_annotations *annotations,
                                         const ww_view *view,
                                         double screen_x, double screen_y,
                                         double tolerance_px)
{
    ww_annotation_hit result = { .shape_index = -1, .vertex_index = -1 };
    if (!annotations || !view) return result;

    int best_priority = -1;
    double best_distance = tolerance_px + 1.0;

    for (uint32_t i = 0; i < annotations->count; ++i) {
        const ww_shape *shape = &annotations->shapes[i];
        if (!shape->visible) continue;

        int32_t vertex_count = shape_vertex_count(shape);
        for (int32_t v = 0; v < vertex_count; ++v) {
            double ix = 0.0;
            double iy = 0.0;
            double sx = 0.0;
            double sy = 0.0;
            shape_vertex(shape, v, &ix, &iy);
            ww_view_image_to_screen(view, annotations->image_width,
                                    annotations->image_height, ix, iy, &sx,
                                    &sy);
            double distance = hypot(sx - screen_x, sy - screen_y);
            if (distance <= tolerance_px && distance < best_distance) {
                best_priority = 2;
                best_distance = distance;
                result.shape_index = (int32_t)i;
                result.vertex_index = v;
                result.on_vertex = true;
            }
        }

        if (shape->type == WW_SHAPE_POINT || vertex_count <= 0) continue;

        int edge_count = shape->type == WW_SHAPE_LINE
            ? 1
            : (shape->type == WW_SHAPE_CIRCLE ? 0 : vertex_count);
        for (int32_t e = 0; e < edge_count; ++e) {
            int32_t next = (e + 1) % vertex_count;
            double x1i = 0.0;
            double y1i = 0.0;
            double x2i = 0.0;
            double y2i = 0.0;
            double x1s = 0.0;
            double y1s = 0.0;
            double x2s = 0.0;
            double y2s = 0.0;
            shape_vertex(shape, e, &x1i, &y1i);
            shape_vertex(shape, next, &x2i, &y2i);
            ww_view_image_to_screen(view, annotations->image_width,
                                    annotations->image_height, x1i, y1i, &x1s,
                                    &y1s);
            ww_view_image_to_screen(view, annotations->image_width,
                                    annotations->image_height, x2i, y2i, &x2s,
                                    &y2s);
            double distance = distance_point_segment(screen_x, screen_y, x1s,
                                                     y1s, x2s, y2s, NULL);
            if (distance <= tolerance_px && best_priority < 1) {
                best_priority = 1;
                result.shape_index = (int32_t)i;
                result.vertex_index = -1;
                result.on_vertex = false;
            }
        }

        if (shape->type == WW_SHAPE_CIRCLE && shape->point_count >= 2) {
            double cxi = shape->points[0];
            double cyi = shape->points[1];
            double exi = shape->points[2];
            double eyi = shape->points[3];
            double cxs = 0.0;
            double cys = 0.0;
            double exs = 0.0;
            double eys = 0.0;
            ww_view_image_to_screen(view, annotations->image_width,
                                    annotations->image_height, cxi, cyi, &cxs,
                                    &cys);
            ww_view_image_to_screen(view, annotations->image_width,
                                    annotations->image_height, exi, eyi, &exs,
                                    &eys);
            double radius = hypot(exs - cxs, eys - cys);
            double distance = hypot(screen_x - cxs, screen_y - cys);
            if (fabs(distance - radius) <= tolerance_px && best_priority < 1) {
                best_priority = 1;
                result.shape_index = (int32_t)i;
                result.vertex_index = -1;
                result.on_vertex = false;
            } else if (distance <= radius && best_priority < 0) {
                best_priority = 0;
                result.shape_index = (int32_t)i;
                result.vertex_index = -1;
                result.on_vertex = false;
            }
            continue;
        }

        if (vertex_count >= 3 && best_priority < 0) {
            double ix = 0.0;
            double iy = 0.0;
            ww_view_screen_to_image(view, annotations->image_width,
                                    annotations->image_height, screen_x,
                                    screen_y, &ix, &iy);
            if (point_in_polygon(ix, iy, shape)) {
                best_priority = 0;
                result.shape_index = (int32_t)i;
                result.vertex_index = -1;
                result.on_vertex = false;
            }
        }
    }

    return result;
}

void ww_annotation_move(ww_annotations *annotations, int32_t index,
                        double dx, double dy)
{
    if (!annotations || index < 0 || (uint32_t)index >= annotations->count) {
        return;
    }
    ww_shape *shape = &annotations->shapes[index];
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
    shape_bounds(shape, &min_x, &min_y, &max_x, &max_y);

    if (min_x + dx < 0.0) dx = -min_x;
    if (min_y + dy < 0.0) dy = -min_y;
    if (max_x + dx > (double)annotations->image_width) {
        dx = (double)annotations->image_width - max_x;
    }
    if (max_y + dy > (double)annotations->image_height) {
        dy = (double)annotations->image_height - max_y;
    }

    for (uint32_t i = 0; i < shape->point_count; ++i) {
        shape->points[i * 2] += dx;
        shape->points[i * 2 + 1] += dy;
    }
    shape->points_modified = true;
    annotations->dirty = true;
}

void ww_annotation_move_vertex(ww_annotations *annotations, int32_t index,
                               int32_t vertex, double x, double y)
{
    if (!annotations || index < 0 || (uint32_t)index >= annotations->count) {
        return;
    }
    if (x < 0.0) x = 0.0;
    if (y < 0.0) y = 0.0;
    if (x > (double)annotations->image_width) {
        x = (double)annotations->image_width;
    }
    if (y > (double)annotations->image_height) {
        y = (double)annotations->image_height;
    }

    ww_shape *shape = &annotations->shapes[index];
    if (shape->type == WW_SHAPE_RECTANGLE && shape->point_count >= 2) {
        double opposite_x = 0.0;
        double opposite_y = 0.0;
        shape_vertex(shape, (vertex + 2) & 3, &opposite_x, &opposite_y);
        shape->points[0] = x;
        shape->points[1] = y;
        shape->points[2] = opposite_x;
        shape->points[3] = opposite_y;
    } else if (shape->type == WW_SHAPE_CIRCLE && shape->point_count >= 2) {
        if (vertex == 0) {
            double dx = x - shape->points[0];
            double dy = y - shape->points[1];
            shape->points[0] = x;
            shape->points[1] = y;
            shape->points[2] += dx;
            shape->points[3] += dy;
        } else {
            shape->points[2] = x;
            shape->points[3] = y;
        }
        if (shape->points[2] < 0.0) shape->points[2] = 0.0;
        if (shape->points[3] < 0.0) shape->points[3] = 0.0;
        if (shape->points[2] > (double)annotations->image_width) {
            shape->points[2] = (double)annotations->image_width;
        }
        if (shape->points[3] > (double)annotations->image_height) {
            shape->points[3] = (double)annotations->image_height;
        }
    } else if (vertex >= 0 && (uint32_t)vertex < shape->point_count) {
        shape->points[vertex * 2] = x;
        shape->points[vertex * 2 + 1] = y;
    }
    shape->points_modified = true;
    annotations->dirty = true;
}

bool ww_annotation_delete(ww_annotations *annotations, int32_t index)
{
    if (!annotations || index < 0 || (uint32_t)index >= annotations->count) {
        return false;
    }
    ww_annotation_push_undo(annotations);
    shape_free(&annotations->shapes[index]);
    if ((uint32_t)index + 1 < annotations->count) {
        memmove(&annotations->shapes[index], &annotations->shapes[index + 1],
                (annotations->count - (uint32_t)index - 1) * sizeof(ww_shape));
    }
    --annotations->count;
    annotations->selected_index = -1;
    annotations->dirty = true;
    return true;
}

void ww_annotation_set_label(ww_annotations *annotations, int32_t index,
                             const char *label)
{
    if (!annotations || index < 0 || (uint32_t)index >= annotations->count ||
        !label || label[0] == 0) {
        return;
    }
    ww_shape *shape = &annotations->shapes[index];
    char *copy = duplicate_string(label);
    if (!copy) return;
    ww_annotation_push_undo(annotations);
    free(shape->label);
    shape->label = copy;
    ww_annotations_color_for_label(shape->label, shape->color);
    annotations->dirty = true;
}

void ww_annotation_toggle_visible(ww_annotations *annotations, int32_t index)
{
    if (!annotations || index < 0 || (uint32_t)index >= annotations->count) {
        return;
    }
    annotations->shapes[index].visible = !annotations->shapes[index].visible;
}

void ww_annotations_color_for_label(const char *label, float color[4])
{
    static const float palette[][3] = {
        { 1.00f, 0.35f, 0.35f },
        { 0.35f, 0.85f, 1.00f },
        { 0.55f, 1.00f, 0.45f },
        { 1.00f, 0.85f, 0.30f },
        { 0.85f, 0.55f, 1.00f },
        { 1.00f, 0.55f, 0.85f },
        { 0.40f, 0.70f, 1.00f },
        { 0.70f, 1.00f, 0.85f },
    };
    uint32_t hash = 2166136261u;
    if (label) {
        for (const unsigned char *p = (const unsigned char *)label; *p; ++p) {
            hash ^= *p;
            hash *= 16777619u;
        }
    }
    const float *entry = palette[hash % (sizeof(palette) / sizeof(palette[0]))];
    color[0] = entry[0];
    color[1] = entry[1];
    color[2] = entry[2];
    color[3] = 1.0f;
}
