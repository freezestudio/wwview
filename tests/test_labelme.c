#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ww/annotations.h>

#include "../src/core/utf8_path.h"

#ifndef WW_TEST_TMP_DIR
#define WW_TEST_TMP_DIR "."
#endif

static int g_failures;

static void check(bool condition, const char *what)
{
    printf("  [%s] %s\n", condition ? "OK" : "FAIL", what);
    if (!condition) ++g_failures;
}

static char *read_text(const char *path)
{
    FILE *file = ww_fopen_utf8(path, "rb");
    if (!file) return NULL;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    rewind(file);
    char *text = malloc((size_t)size + 1);
    if (!text) {
        fclose(file);
        return NULL;
    }
    size_t read_count = fread(text, 1, (size_t)size, file);
    fclose(file);
    text[read_count] = 0;
    return text;
}

int main(void)
{
    char image_path[256];
    char json_path[300];
    /* 含中文的路径：验证 Windows 下 UTF-8 文件访问。 */
    snprintf(image_path, sizeof(image_path), "%s/wwview_labelme_测试.tif",
             WW_TEST_TMP_DIR);
    snprintf(json_path, sizeof(json_path), "%s.json", image_path);

    const char *json =
        "{"
        "\"version\":\"4.2.5\",\"flags\":{},\"custom\":42,"
        "\"imagePath\":\"case.tif\",\"imageData\":null,"
        "\"imageHeight\":100,\"imageWidth\":100,"
        "\"shapes\":["
        "{\"label\":\"lesion\",\"points\":[[10,10],[50,10],[50,50],[10,50]],"
        "\"group_id\":null,\"shape_type\":\"polygon\","
        "\"flags\":{\"x\":1},\"mask\":\"old\"},"
        "{\"label\":\"line\",\"points\":[[1,1],[2,2]],"
        "\"shape_type\":\"line\",\"custom_shape\":7},"
        "{\"label\":\"strip\",\"points\":[[0,0],[1,1],[2,0]],"
        "\"shape_type\":\"linestrip\",\"mask\":\"keep_mask\"},"
        "{\"label\":\"broken\",\"shape_type\":\"polygon\"}"
        "]"
        "}";

    FILE *file = ww_fopen_utf8(json_path, "wb");
    if (!file) return 1;
    fputs(json, file);
    fclose(file);

    ww_annotations annotations;
    ww_annotations_init(&annotations);

    printf("1) load\n");
    check(ww_annotations_load(&annotations, image_path) == WW_OK, "load ok");
    check(annotations.count == 4, "four shapes (including unparsed placeholder)");
    check(annotations.shapes[0].point_count == 4, "polygon points");
    check(!strcmp(annotations.shapes[0].label, "lesion"), "label");
    check(fabs(annotations.shapes[0].points[2] - 50.0) < 1e-9, "coordinate");
    check(annotations.shapes[2].source_shape_type &&
              !strcmp(annotations.shapes[2].source_shape_type, "linestrip"),
          "unknown shape_type remembered");
    check(annotations.shapes[3].point_count == 0, "invalid shape kept");

    printf("2) edit / save preserves unknown fields\n");
    ww_annotation_move_vertex(&annotations, 0, 1, 60, 10);
    check(ww_annotations_save(&annotations) == WW_OK, "save ok");
    check(!annotations.dirty, "dirty cleared");

    char *text = read_text(json_path);
    check(text && strstr(text, "4.2.5") != NULL, "version preserved");
    check(text && strstr(text, "\"custom\"") != NULL, "top-level unknown");
    check(text && strstr(text, "\"flags\"") != NULL, "shape unknown");
    check(text && strstr(text, "\"custom_shape\"") != NULL,
          "second shape unknown");
    check(text && strstr(text, "\"old\"") == NULL,
          "edited shape mask removed");
    check(text && strstr(text, "\"linestrip\"") != NULL,
          "unknown shape_type preserved");
    check(text && strstr(text, "\"keep_mask\"") != NULL,
          "unmodified shape mask preserved");
    check(text && strstr(text, "\"broken\"") != NULL,
          "unparsed shape preserved");
    free(text);

    printf("3) reload edited file\n");
    check(ww_annotations_load(&annotations, image_path) == WW_OK, "reload");
    check(annotations.count == 4, "all shapes persisted");
    check(fabs(annotations.shapes[0].points[2] - 60.0) < 1e-9,
          "edited coordinate persisted");

    printf("4) size mismatch refuses save\n");
    annotations.source_size_mismatch = true;
    check(ww_annotations_save(&annotations) == WW_ERR_MISMATCH,
          "mismatched dimensions refuse overwrite");
    annotations.source_size_mismatch = false;
    ww_annotations_load(&annotations, image_path);

    printf("5) delete / save\n");
    check(ww_annotation_delete(&annotations, 1), "delete shape");
    check(ww_annotations_save(&annotations) == WW_OK, "save after delete");
    check(ww_annotations_load(&annotations, image_path) == WW_OK, "reload");
    check(annotations.count == 3, "three shapes remain");

    printf("6) save as\n");
    char copy_path[360];
    snprintf(copy_path, sizeof(copy_path), "%s.copy.json", image_path);
    check(ww_annotations_save_as(&annotations, copy_path) == WW_OK,
          "save as ok");
    check(annotations.source_path &&
              !strcmp(annotations.source_path, copy_path),
          "source path updated to save-as target");
    check(!annotations.dirty, "dirty cleared after save as");
    char *copy_text = read_text(copy_path);
    check(copy_text && strstr(copy_text, "\"lesion\"") != NULL,
          "save-as content written");
    free(copy_text);
    ww_remove_utf8(copy_path);

    ww_annotations_free(&annotations);
    ww_remove_utf8(json_path);
    ww_remove_utf8(image_path);

    printf("\n%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL",
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
