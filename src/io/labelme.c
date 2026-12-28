#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../core/utf8_path.h"

#ifdef _WIN32
#define ww_fileno _fileno
#define ww_fsync  _commit
#else
#include <unistd.h>
#define ww_fileno fileno
#define ww_fsync  fsync
#endif

#include "cJSON.h"

#include <ww/annotations.h>

static char *duplicate_string(const char *text)
{
    if (!text) return NULL;
    size_t length = strlen(text);
    char *copy = malloc(length + 1);
    if (!copy) return NULL;
    memcpy(copy, text, length + 1);
    return copy;
}

static ww_error read_file(const char *path, char **out, size_t *out_size)
{
    *out = NULL;
    *out_size = 0;

    FILE *file = ww_fopen_utf8(path, "rb");
    if (!file) return WW_ERR_IO;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return WW_ERR_IO;
    }
    long size = ftell(file);
    if (size < 0) {
        fclose(file);
        return WW_ERR_IO;
    }
    rewind(file);

    char *buffer = malloc((size_t)size + 1);
    if (!buffer) {
        fclose(file);
        return WW_ERR_OOM;
    }
    if (fread(buffer, 1, (size_t)size, file) != (size_t)size) {
        fclose(file);
        free(buffer);
        return WW_ERR_IO;
    }
    fclose(file);
    buffer[size] = 0;
    *out = buffer;
    *out_size = (size_t)size;
    return WW_OK;
}

static ww_error write_atomic(const char *path, const char *text)
{
    size_t length = strlen(path);
    char *temporary = malloc(length + 5);
    if (!temporary) return WW_ERR_OOM;
    snprintf(temporary, length + 5, "%s.tmp", path);

    FILE *file = ww_fopen_utf8(temporary, "wb");
    if (!file) {
        free(temporary);
        return WW_ERR_IO;
    }

    bool ok = fwrite(text, 1, strlen(text), file) == strlen(text);
    if (ok) ok = fflush(file) == 0;
    if (ok) {
        int descriptor = ww_fileno(file);
        if (descriptor >= 0) ok = ww_fsync(descriptor) == 0;
    }
    if (fclose(file) != 0) ok = false;

    if (!ok) {
        ww_remove_utf8(temporary);
        free(temporary);
        return WW_ERR_IO;
    }
    if (ww_rename_utf8(temporary, path) != 0) {
        ww_remove_utf8(temporary);
        free(temporary);
        return WW_ERR_IO;
    }
    free(temporary);
    return WW_OK;
}

static bool file_exists(const char *path)
{
    FILE *file = ww_fopen_utf8(path, "rb");
    if (!file) return false;
    fclose(file);
    return true;
}

static char *json_path_for_image(const char *image_path)
{
    size_t length = strlen(image_path);
    char *path = malloc(length + 6);
    if (!path) return NULL;
    snprintf(path, length + 6, "%s.json", image_path);
    if (file_exists(path)) return path;
    free(path);

    const char *slash = strrchr(image_path, '/');
    const char *dot = strrchr(image_path, '.');
    if (!dot || (slash && dot < slash)) return NULL;

    size_t base_length = (size_t)(dot - image_path);
    path = malloc(base_length + 6);
    if (!path) return NULL;
    memcpy(path, image_path, base_length);
    memcpy(path + base_length, ".json", 6);
    if (file_exists(path)) return path;
    free(path);
    return NULL;
}

static ww_shape_type shape_type_from_string(const char *type)
{
    if (!type) return WW_SHAPE_POLYGON;
    if (!strcmp(type, "rectangle")) return WW_SHAPE_RECTANGLE;
    if (!strcmp(type, "circle")) return WW_SHAPE_CIRCLE;
    if (!strcmp(type, "line")) return WW_SHAPE_LINE;
    if (!strcmp(type, "point")) return WW_SHAPE_POINT;
    return WW_SHAPE_POLYGON;
}

static const char *shape_type_to_string(ww_shape_type type)
{
    switch (type) {
    case WW_SHAPE_RECTANGLE: return "rectangle";
    case WW_SHAPE_CIRCLE: return "circle";
    case WW_SHAPE_LINE: return "line";
    case WW_SHAPE_POINT: return "point";
    default: return "polygon";
    }
}

static bool parse_shape(const cJSON *object, ww_shape *shape, int32_t index)
{
    if (!cJSON_IsObject(object)) return false;
    *shape = (ww_shape){ .visible = true, .source_index = index };

    const cJSON *label = cJSON_GetObjectItemCaseSensitive(object, "label");
    shape->label = duplicate_string(cJSON_IsString(label) ? label->valuestring
                                                          : "");
    if (!shape->label) return false;

    const cJSON *type = cJSON_GetObjectItemCaseSensitive(object, "shape_type");
    if (cJSON_IsString(type)) {
        shape->source_shape_type = duplicate_string(type->valuestring);
        if (!shape->source_shape_type) {
            free(shape->label);
            *shape = (ww_shape){0};
            return false;
        }
    }
    shape->type = shape_type_from_string(cJSON_IsString(type)
                                             ? type->valuestring
                                             : "polygon");
    ww_annotations_color_for_label(shape->label, shape->color);

    const cJSON *points = cJSON_GetObjectItemCaseSensitive(object, "points");
    if (!cJSON_IsArray(points)) {
        /* 保留无法解析的形状，保存时原样写回，避免丢失原始数据。 */
        return true;
    }

    int point_count = cJSON_GetArraySize(points);
    if (point_count <= 0 || point_count > 100000) return true;

    shape->points = malloc((size_t)point_count * 2 * sizeof(double));
    if (!shape->points) {
        free(shape->label);
        free(shape->source_shape_type);
        *shape = (ww_shape){0};
        return false;
    }

    int written = 0;
    const cJSON *point = NULL;
    cJSON_ArrayForEach(point, points) {
        if (!cJSON_IsArray(point) || cJSON_GetArraySize(point) < 2) continue;
        const cJSON *x = cJSON_GetArrayItem(point, 0);
        const cJSON *y = cJSON_GetArrayItem(point, 1);
        if (!cJSON_IsNumber(x) || !cJSON_IsNumber(y)) continue;
        if (!isfinite(x->valuedouble) || !isfinite(y->valuedouble)) continue;
        shape->points[written * 2] = x->valuedouble;
        shape->points[written * 2 + 1] = y->valuedouble;
        ++written;
    }

    if (written == 0) {
        free(shape->points);
        shape->points = NULL;
        return true;
    }

    shape->point_count = (uint32_t)written;
    return true;
}

ww_error ww_annotations_load(ww_annotations *annotations,
                             const char *image_path)
{
    if (!annotations || !image_path) return WW_ERR_IO;
    ww_annotations_free(annotations);
    ww_annotations_init(annotations);

    char *source_path = json_path_for_image(image_path);
    if (!source_path) return WW_ERR_IO;

    char *text = NULL;
    size_t text_size = 0;
    ww_error error = read_file(source_path, &text, &text_size);
    if (error != WW_OK) {
        free(source_path);
        return error;
    }

    cJSON *root = cJSON_ParseWithLength(text, text_size);
    free(text);
    if (!root) {
        free(source_path);
        return WW_ERR_CORRUPT;
    }

    const cJSON *shapes = cJSON_GetObjectItemCaseSensitive(root, "shapes");
    if (!cJSON_IsArray(shapes)) {
        cJSON_Delete(root);
        free(source_path);
        return WW_ERR_CORRUPT;
    }

    int count = cJSON_GetArraySize(shapes);
    if (count < 0 || count > 10000) {
        cJSON_Delete(root);
        free(source_path);
        return WW_ERR_CORRUPT;
    }

    annotations->shapes = count > 0
        ? calloc((size_t)count, sizeof(ww_shape))
        : NULL;
    if (count > 0 && !annotations->shapes) {
        cJSON_Delete(root);
        free(source_path);
        return WW_ERR_OOM;
    }
    annotations->capacity = count > 0 ? (uint32_t)count : 0;

    const cJSON *width = cJSON_GetObjectItemCaseSensitive(root, "imageWidth");
    const cJSON *height = cJSON_GetObjectItemCaseSensitive(root, "imageHeight");
    if (cJSON_IsNumber(width) && isfinite(width->valuedouble) &&
        width->valuedouble > 0.0 && width->valuedouble <= 4294967295.0) {
        annotations->image_width = (uint32_t)width->valuedouble;
    }
    if (cJSON_IsNumber(height) && isfinite(height->valuedouble) &&
        height->valuedouble > 0.0 && height->valuedouble <= 4294967295.0) {
        annotations->image_height = (uint32_t)height->valuedouble;
    }

    int index = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, shapes) {
        if (parse_shape(item, &annotations->shapes[annotations->count],
                        index)) {
            ++annotations->count;
        }
        ++index;
    }

    cJSON_Delete(root);
    annotations->image_path = duplicate_string(image_path);
    annotations->source_path = source_path;
    if (!annotations->image_path) {
        ww_annotations_free(annotations);
        return WW_ERR_OOM;
    }
    annotations->selected_index = -1;
    annotations->dirty = false;
    annotations->source_size_mismatch = false;
    return WW_OK;
}

static cJSON *points_array(const ww_shape *shape)
{
    cJSON *array = cJSON_CreateArray();
    if (!array) return NULL;
    for (uint32_t i = 0; i < shape->point_count; ++i) {
        cJSON *point = cJSON_CreateArray();
        if (!point) continue;
        cJSON_AddItemToArray(point, cJSON_CreateNumber(shape->points[i * 2]));
        cJSON_AddItemToArray(point,
                             cJSON_CreateNumber(shape->points[i * 2 + 1]));
        cJSON_AddItemToArray(array, point);
    }
    return array;
}

static cJSON *shape_object(const ww_shape *shape, cJSON *original)
{
    cJSON *object = original ? cJSON_Duplicate(original, 1)
                             : cJSON_CreateObject();
    if (!object) return NULL;

    const cJSON *original_label = original
        ? cJSON_GetObjectItemCaseSensitive(original, "label")
        : NULL;
    bool label_changed = !original || !cJSON_IsString(original_label) ||
                         !shape->label ||
                         strcmp(original_label->valuestring, shape->label) != 0;
    if (label_changed) {
        cJSON_DeleteItemFromObjectCaseSensitive(object, "label");
        cJSON_AddStringToObject(object, "label",
                                shape->label ? shape->label : "");
    }

    const char *type_name = shape->source_shape_type
        ? shape->source_shape_type : shape_type_to_string(shape->type);
    const cJSON *original_type = original
        ? cJSON_GetObjectItemCaseSensitive(original, "shape_type")
        : NULL;
    bool type_changed = !original || !cJSON_IsString(original_type) ||
                        strcmp(original_type->valuestring, type_name) != 0;
    if (type_changed) {
        cJSON_DeleteItemFromObjectCaseSensitive(object, "shape_type");
        cJSON_AddStringToObject(object, "shape_type", type_name);
    }

    if (!original || shape->points_modified) {
        cJSON *points = points_array(shape);
        if (points) {
            cJSON_DeleteItemFromObjectCaseSensitive(object, "points");
            cJSON_AddItemToObject(object, "points", points);
        }
    }

    if (shape->points_modified) {
        cJSON_DeleteItemFromObjectCaseSensitive(object, "mask");
    }
    return object;
}

static ww_error write_annotations_to(ww_annotations *annotations,
                                     const char *target_path,
                                     const char *template_path)
{
    cJSON *root = NULL;
    if (template_path && file_exists(template_path)) {
        char *text = NULL;
        size_t text_size = 0;
        ww_error error = read_file(template_path, &text, &text_size);
        if (error != WW_OK) return error;
        root = cJSON_ParseWithLength(text, text_size);
        free(text);
        if (!root) return WW_ERR_CORRUPT;
    } else {
        root = cJSON_CreateObject();
        if (!root) return WW_ERR_OOM;
        cJSON_AddStringToObject(root, "version", "wwview");
        cJSON_AddItemToObject(root, "flags", cJSON_CreateObject());
        cJSON_AddStringToObject(root, "imagePath",
                                annotations->image_path
                                    ? annotations->image_path
                                    : "");
        cJSON_AddItemToObject(root, "imageData", cJSON_CreateNull());
    }

    cJSON *original_shapes =
        cJSON_GetObjectItemCaseSensitive(root, "shapes");
    int original_count = cJSON_IsArray(original_shapes)
        ? cJSON_GetArraySize(original_shapes)
        : 0;

    cJSON *new_shapes = cJSON_CreateArray();
    if (!new_shapes) {
        cJSON_Delete(root);
        return WW_ERR_OOM;
    }

    for (uint32_t i = 0; i < annotations->count; ++i) {
        const ww_shape *shape = &annotations->shapes[i];
        cJSON *original = NULL;
        if (shape->source_index >= 0 && shape->source_index < original_count) {
            original = cJSON_GetArrayItem(original_shapes, shape->source_index);
        }
        if (shape->points_modified && original &&
            cJSON_GetObjectItemCaseSensitive(original, "mask")) {
            fprintf(stderr,
                    "shape %u: mask removed because points were edited\n",
                    shape->source_index);
        }
        cJSON *object = shape_object(shape, original);
        if (object) cJSON_AddItemToArray(new_shapes, object);
    }

    cJSON_DeleteItemFromObjectCaseSensitive(root, "shapes");
    cJSON_AddItemToObject(root, "shapes", new_shapes);

    if (annotations->image_width > 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(root, "imageWidth");
        cJSON_AddNumberToObject(root, "imageWidth",
                                (double)annotations->image_width);
    }
    if (annotations->image_height > 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(root, "imageHeight");
        cJSON_AddNumberToObject(root, "imageHeight",
                                (double)annotations->image_height);
    }

    char *text = cJSON_Print(root);
    cJSON_Delete(root);
    if (!text) return WW_ERR_OOM;

    ww_error error = write_atomic(target_path, text);
    cJSON_free(text);
    if (error == WW_OK) {
        annotations->dirty = false;
        for (uint32_t i = 0; i < annotations->count; ++i) {
            annotations->shapes[i].points_modified = false;
        }
    }
    return error;
}

ww_error ww_annotations_save(ww_annotations *annotations)
{
    if (!annotations) return WW_ERR_IO;
    if (annotations->source_size_mismatch) return WW_ERR_MISMATCH;

    char *source_path = annotations->source_path;
    bool owned_source = false;
    if (!source_path && annotations->image_path) {
        source_path = json_path_for_image(annotations->image_path);
        owned_source = true;
        if (!source_path) {
            size_t length = strlen(annotations->image_path);
            source_path = malloc(length + 6);
            if (!source_path) return WW_ERR_OOM;
            snprintf(source_path, length + 6, "%s.json",
                     annotations->image_path);
        }
    }
    if (!source_path) return WW_ERR_IO;

    ww_error error = write_annotations_to(annotations, source_path,
                                          source_path);
    if (error == WW_OK && !annotations->source_path) {
        annotations->source_path = duplicate_string(source_path);
    }
    if (owned_source) free(source_path);
    return error;
}

ww_error ww_annotations_save_as(ww_annotations *annotations,
                                const char *target_path)
{
    if (!annotations || !target_path || target_path[0] == 0) {
        return WW_ERR_IO;
    }
    if (annotations->source_size_mismatch) return WW_ERR_MISMATCH;

    char *new_source = duplicate_string(target_path);
    if (!new_source) return WW_ERR_OOM;

    const char *template_path = annotations->source_path;
    if (!template_path || !file_exists(template_path)) {
        template_path = target_path;
    }
    ww_error error = write_annotations_to(annotations, target_path,
                                          template_path);
    if (error != WW_OK) {
        free(new_source);
        return error;
    }
    free(annotations->source_path);
    annotations->source_path = new_source;
    return WW_OK;
}
