#ifndef WW_ANNOTATIONS_H
#define WW_ANNOTATIONS_H

#include <stdbool.h>
#include <stdint.h>

#include <ww/error.h>
#include <ww/view.h>

typedef enum {
    WW_SHAPE_POLYGON = 0,
    WW_SHAPE_RECTANGLE,
    WW_SHAPE_CIRCLE,
    WW_SHAPE_LINE,
    WW_SHAPE_POINT
} ww_shape_type;

typedef struct {
    ww_shape_type type;
    char         *label;
    char         *source_shape_type; /* 原始 JSON shape_type；NULL 表示新形状 */
    uint32_t      point_count;
    double       *points;       /* x0,y0,x1,y1,... 原图坐标 */
    float         color[4];
    bool          visible;      /* 运行时状态，不写 JSON */
    int32_t       source_index; /* 原始 JSON 中的索引；-1 表示新形状 */
    bool          points_modified;
} ww_shape;

typedef struct ww_annotation_history ww_annotation_history;

typedef struct {
    uint32_t                count;
    uint32_t                capacity;
    ww_shape               *shapes;
    uint32_t                image_width;
    uint32_t                image_height;
    char                   *image_path;
    char                   *source_path;
    int32_t                 selected_index;
    bool                    edit_mode;
    bool                    dirty;
    bool                    source_size_mismatch; /* JSON 尺寸与图像不一致，拒绝覆盖 */
    ww_annotation_history  *history;
} ww_annotations;

typedef struct {
    int32_t shape_index;   /* -1 表示未命中 */
    int32_t vertex_index;  /* -1 表示命中的是形状内部/边 */
    bool    on_vertex;
} ww_annotation_hit;

void ww_annotations_init(ww_annotations *annotations);
void ww_annotations_free(ww_annotations *annotations);

ww_error ww_annotations_load(ww_annotations *annotations,
                             const char *image_path);
ww_error ww_annotations_save(ww_annotations *annotations);
ww_error ww_annotations_save_as(ww_annotations *annotations,
                                const char *target_path);

void ww_annotation_select(ww_annotations *annotations, int32_t index);
ww_annotation_hit ww_annotation_hit_test(const ww_annotations *annotations,
                                         const ww_view *view,
                                         double screen_x, double screen_y,
                                         double tolerance_px);

void ww_annotation_move(ww_annotations *annotations, int32_t index,
                        double dx, double dy);
void ww_annotation_move_vertex(ww_annotations *annotations, int32_t index,
                               int32_t vertex, double x, double y);
bool ww_annotation_delete(ww_annotations *annotations, int32_t index);
void ww_annotation_set_label(ww_annotations *annotations, int32_t index,
                             const char *label);
void ww_annotation_toggle_visible(ww_annotations *annotations, int32_t index);

void ww_annotation_push_undo(ww_annotations *annotations);
bool ww_annotation_undo(ww_annotations *annotations);
bool ww_annotation_redo(ww_annotations *annotations);

void ww_annotations_color_for_label(const char *label, float color[4]);

#endif
