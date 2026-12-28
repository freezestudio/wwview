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

#include <ww/roi.h>

#define WW_ROI_RECORD_LIMIT 10000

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

static cJSON *window_object(double level, double width)
{
    cJSON *object = cJSON_CreateObject();
    if (!object) return NULL;
    cJSON_AddNumberToObject(object, "level", level);
    cJSON_AddNumberToObject(object, "width", width);
    return object;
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

ww_error ww_roi_records_save(const char *path, const ww_roi_record *records,
                             size_t count)
{
    if (!path || (!records && count > 0)) return WW_ERR_IO;

    cJSON *root = cJSON_CreateObject();
    cJSON *array = cJSON_CreateArray();
    if (!root || !array) {
        cJSON_Delete(root);
        cJSON_Delete(array);
        return WW_ERR_OOM;
    }

    cJSON_AddNumberToObject(root, "version", 1);
    cJSON_AddItemToObject(root, "records", array);

    for (size_t i = 0; i < count; ++i) {
        const ww_roi_record *record = &records[i];
        cJSON *object = cJSON_CreateObject();
        if (!object) continue;

        cJSON_AddNumberToObject(object, "id", (double)record->id);
        cJSON_AddNumberToObject(object, "frame", (double)record->frame);
        cJSON_AddStringToObject(object, "image_name",
                                record->image_name ? record->image_name : "");
        cJSON_AddStringToObject(object, "image_path",
                                record->image_path ? record->image_path : "");

        cJSON *rect = cJSON_CreateObject();
        cJSON_AddNumberToObject(rect, "x", record->rect.x);
        cJSON_AddNumberToObject(rect, "y", record->rect.y);
        cJSON_AddNumberToObject(rect, "width", record->rect.width);
        cJSON_AddNumberToObject(rect, "height", record->rect.height);
        cJSON_AddItemToObject(object, "rect", rect);

        cJSON_AddItemToObject(object, "window_storage",
                              window_object(record->window.level,
                                            record->window.width));
        cJSON_AddItemToObject(object, "window_modality",
                              window_object(record->window_modality.level,
                                            record->window_modality.width));

        cJSON *scale = cJSON_CreateObject();
        cJSON_AddNumberToObject(scale, "slope", record->scale.slope);
        cJSON_AddNumberToObject(scale, "intercept", record->scale.intercept);
        cJSON_AddNumberToObject(scale, "storage_offset",
                                record->scale.storage_offset);
        cJSON_AddItemToObject(object, "scale", scale);

        cJSON_AddStringToObject(object, "modality_unit",
                                record->modality_unit);
        cJSON_AddItemToArray(array, object);
    }

    char *text = cJSON_Print(root);
    cJSON_Delete(root);
    if (!text) return WW_ERR_OOM;

    ww_error error = write_atomic(path, text);
    cJSON_free(text);
    return error;
}

static bool json_number(const cJSON *object, const char *name, double *out)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!cJSON_IsNumber(item)) return false;
    double value = item->valuedouble;
    if (!isfinite(value)) return false;
    *out = value;
    return true;
}

static bool json_window(const cJSON *object, const char *name,
                        ww_window *out)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!cJSON_IsObject(item)) return false;
    double level = 0.0;
    double width = 0.0;
    if (!json_number(item, "level", &level) ||
        !json_number(item, "width", &width) || width < 1.0) {
        return false;
    }
    out->level = level;
    out->width = width;
    return true;
}

static bool parse_record(const cJSON *object, ww_roi_record *record)
{
    if (!cJSON_IsObject(object)) return false;
    *record = (ww_roi_record){0};

    double id = 0.0;
    if (json_number(object, "id", &id) && id >= 0.0 &&
        id <= 4294967295.0) {
        record->id = (uint32_t)id;
    }
    double frame = 0.0;
    if (json_number(object, "frame", &frame) && frame >= 0.0 &&
        frame <= 4294967295.0) {
        record->frame = (uint32_t)frame;
    }

    const cJSON *name = cJSON_GetObjectItemCaseSensitive(object, "image_name");
    const cJSON *path = cJSON_GetObjectItemCaseSensitive(object, "image_path");
    if (!cJSON_IsString(name) || !cJSON_IsString(path)) return false;
    record->image_name = duplicate_string(name->valuestring);
    record->image_path = duplicate_string(path->valuestring);
    if (!record->image_name || !record->image_path) {
        ww_roi_record_release(record);
        return false;
    }

    const cJSON *rect = cJSON_GetObjectItemCaseSensitive(object, "rect");
    if (!cJSON_IsObject(rect)) {
        ww_roi_record_release(record);
        return false;
    }
    if (!json_number(rect, "x", &record->rect.x) ||
        !json_number(rect, "y", &record->rect.y) ||
        !json_number(rect, "width", &record->rect.width) ||
        !json_number(rect, "height", &record->rect.height) ||
        record->rect.width < 0.0 || record->rect.height < 0.0) {
        ww_roi_record_release(record);
        return false;
    }

    record->scale.slope = 1.0;
    record->scale.intercept = 0.0;
    record->scale.storage_offset = 0.0;
    const cJSON *scale = cJSON_GetObjectItemCaseSensitive(object, "scale");
    if (cJSON_IsObject(scale)) {
        json_number(scale, "slope", &record->scale.slope);
        json_number(scale, "intercept", &record->scale.intercept);
        json_number(scale, "storage_offset", &record->scale.storage_offset);
        if (record->scale.slope == 0.0) record->scale.slope = 1.0;
    }

    if (!json_window(object, "window_storage", &record->window) ||
        !json_window(object, "window_modality", &record->window_modality)) {
        ww_roi_record_release(record);
        return false;
    }

    const cJSON *unit = cJSON_GetObjectItemCaseSensitive(object,
                                                        "modality_unit");
    if (cJSON_IsString(unit)) {
        snprintf(record->modality_unit, sizeof(record->modality_unit), "%s",
                 unit->valuestring);
    }
    return true;
}

ww_error ww_roi_records_load(const char *path, ww_roi_record **records,
                             size_t *count)
{
    if (!path || !records || !count) return WW_ERR_IO;
    *records = NULL;
    *count = 0;

    char *text = NULL;
    size_t text_size = 0;
    ww_error error = read_file(path, &text, &text_size);
    if (error != WW_OK) return error;

    cJSON *root = cJSON_ParseWithLength(text, text_size);
    free(text);
    if (!root) return WW_ERR_CORRUPT;

    const cJSON *version = cJSON_GetObjectItemCaseSensitive(root, "version");
    const cJSON *array = cJSON_GetObjectItemCaseSensitive(root, "records");
    if (!cJSON_IsNumber(version) || version->valueint != 1 ||
        !cJSON_IsArray(array)) {
        cJSON_Delete(root);
        return WW_ERR_CORRUPT;
    }

    int array_size = cJSON_GetArraySize(array);
    if (array_size < 0 || array_size > WW_ROI_RECORD_LIMIT) {
        cJSON_Delete(root);
        return WW_ERR_CORRUPT;
    }

    ww_roi_record *loaded = array_size > 0
        ? calloc((size_t)array_size, sizeof(ww_roi_record))
        : NULL;
    if (array_size > 0 && !loaded) {
        cJSON_Delete(root);
        return WW_ERR_OOM;
    }

    size_t valid_count = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, array) {
        if (parse_record(item, &loaded[valid_count])) {
            ++valid_count;
        }
    }

    cJSON_Delete(root);
    *records = loaded;
    *count = valid_count;
    return WW_OK;
}
