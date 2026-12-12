#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <ww/roi.h>

ww_rect ww_roi_normalize(ww_rect rect)
{
    if (rect.width < 0.0) {
        rect.x += rect.width;
        rect.width = -rect.width;
    }
    if (rect.height < 0.0) {
        rect.y += rect.height;
        rect.height = -rect.height;
    }
    return rect;
}

ww_rect ww_roi_clip(ww_rect rect, uint32_t width, uint32_t height)
{
    rect = ww_roi_normalize(rect);

    double x0 = floor(rect.x);
    double y0 = floor(rect.y);
    double x1 = ceil(rect.x + rect.width);
    double y1 = ceil(rect.y + rect.height);

    if (x0 < 0.0) x0 = 0.0;
    if (y0 < 0.0) y0 = 0.0;
    if (x1 > (double)width) x1 = (double)width;
    if (y1 > (double)height) y1 = (double)height;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;

    return (ww_rect){
        .x = x0,
        .y = y0,
        .width = x1 - x0,
        .height = y1 - y0,
    };
}

bool ww_roi_is_valid(ww_rect rect, uint32_t width, uint32_t height)
{
    rect = ww_roi_clip(rect, width, height);
    return rect.width >= 4.0 && rect.height >= 4.0;
}

bool ww_roi_compute_window(const uint16_t *pixels,
                           uint32_t width, uint32_t height,
                           ww_rect roi,
                           ww_value_exclusion exclusion,
                           uint32_t bits,
                           uint32_t hist[65536],
                           ww_window *out)
{
    if (!pixels || !hist || !out) return false;

    roi = ww_roi_clip(roi, width, height);
    if (roi.width < 4.0 || roi.height < 4.0) return false;

    int64_t x0 = (int64_t)roi.x;
    int64_t y0 = (int64_t)roi.y;
    int64_t roi_width = (int64_t)roi.width;
    int64_t roi_height = (int64_t)roi.height;

    const int64_t target_samples = 500000;
    int64_t stride = 1;
    while (((roi_width + stride - 1) / stride) *
               ((roi_height + stride - 1) / stride) >
           target_samples) {
        ++stride;
    }

    memset(hist, 0, 65536 * sizeof(uint32_t));
    int64_t included = 0;
    int64_t step_width = (roi_width + stride - 1) / stride;
    int64_t step_height = (roi_height + stride - 1) / stride;

    for (int64_t y = 0; y < step_height; ++y) {
        const uint16_t *row =
            pixels + (size_t)(y0 + y * stride) * width + (size_t)x0;
        for (int64_t x = 0; x < step_width; ++x) {
            uint16_t value = row[x * stride];
            if (exclusion.enabled && value >= exclusion.low &&
                value <= exclusion.high) {
                continue;
            }
            hist[value]++;
            included++;
        }
    }
    if (included == 0) return false;

    int64_t rank = included / 100;
    if (rank < 1) rank = 1;

    uint32_t p1 = 0;
    uint32_t p99 = 65535;
    bool found = false;
    int64_t accumulated = 0;

    for (uint32_t value = 0; value < 65536; ++value) {
        accumulated += hist[value];
        if (!found && accumulated >= rank) {
            p1 = value;
            found = true;
        }
    }
    accumulated = 0;
    for (int value = 65535; value >= 0; --value) {
        accumulated += hist[value];
        if (accumulated >= rank) {
            p99 = (uint32_t)value;
            break;
        }
    }
    if (p99 <= p1) p99 = p1 + 1;

    *out = (ww_window){
        .level = (p1 + p99) * 0.5,
        .width = fmax((double)(p99 - p1), ww_window_min_auto_width(bits)),
    };
    return true;
}

static char *duplicate_string(const char *text)
{
    if (!text) return NULL;
    size_t length = strlen(text);
    char *copy = malloc(length + 1);
    if (!copy) return NULL;
    memcpy(copy, text, length + 1);
    return copy;
}

bool ww_roi_record_copy(ww_roi_record *destination,
                        const ww_roi_record *source)
{
    if (!destination || !source) return false;
    *destination = *source;
    destination->image_name = duplicate_string(source->image_name);
    destination->image_path = duplicate_string(source->image_path);
    if ((source->image_name && !destination->image_name) ||
        (source->image_path && !destination->image_path)) {
        free(destination->image_name);
        free(destination->image_path);
        *destination = (ww_roi_record){0};
        return false;
    }
    return true;
}

void ww_roi_record_release(ww_roi_record *record)
{
    if (!record) return;
    free(record->image_name);
    free(record->image_path);
    record->image_name = NULL;
    record->image_path = NULL;
}

void ww_roi_records_release(ww_roi_record *records, size_t count)
{
    if (!records) return;
    for (size_t i = 0; i < count; ++i) {
        ww_roi_record_release(&records[i]);
    }
    free(records);
}
