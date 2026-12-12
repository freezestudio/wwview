#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ww/roi.h>

static int g_failures;

static void check(bool condition, const char *what)
{
    printf("  [%s] %s\n", condition ? "OK" : "FAIL", what);
    if (!condition) ++g_failures;
}

static bool near(double a, double b)
{
    return fabs(a - b) <= 1e-9;
}

int main(void)
{
    char path[256];
    snprintf(path, sizeof(path), "/tmp/wwview_roi_%ld.json", (long)getpid());

    ww_roi_record records[2] = {0};
    records[0].id = 1;
    records[0].image_name = strdup("a.dcm");
    records[0].image_path = strdup("/data/a.dcm");
    records[0].rect = (ww_rect){ 12.0, 34.0, 56.0, 78.0 };
    records[0].frame = 2;
    records[0].window = (ww_window){ 100.0, 200.0 };
    records[0].window_modality = (ww_window){ -1024.0, 400.0 };
    records[0].scale = (ww_value_scale){ 1.0, -1024.0, 32768.0, false };
    snprintf(records[0].modality_unit, sizeof(records[0].modality_unit), "HU");

    records[1].id = 2;
    records[1].image_name = strdup("b.tif");
    records[1].image_path = strdup("/data/b.tif");
    records[1].rect = (ww_rect){ 1.0, 2.0, 300.0, 400.0 };
    records[1].window = (ww_window){ 30000.0, 5000.0 };
    records[1].window_modality = (ww_window){ 30000.0, 5000.0 };
    records[1].scale = (ww_value_scale){ 1.0, 0.0, 0.0, false };

    printf("1) save / load roundtrip\n");
    check(ww_roi_records_save(path, records, 2) == WW_OK, "save ok");
    ww_roi_record *loaded = NULL;
    size_t count = 0;
    check(ww_roi_records_load(path, &loaded, &count) == WW_OK, "load ok");
    check(count == 2, "record count");
    check(loaded && !strcmp(loaded[0].image_name, "a.dcm") &&
              !strcmp(loaded[0].image_path, "/data/a.dcm"),
          "strings preserved");
    check(near(loaded[0].rect.x, 12.0) && near(loaded[0].rect.height, 78.0),
          "rect preserved");
    check(loaded[0].frame == 2, "frame preserved");
    check(near(loaded[0].window.level, 100.0) &&
              near(loaded[0].window_modality.width, 400.0),
          "window preserved");
    check(near(loaded[0].scale.intercept, -1024.0) &&
              near(loaded[0].scale.storage_offset, 32768.0),
          "scale preserved");
    check(!strcmp(loaded[0].modality_unit, "HU"), "unit preserved");
    ww_roi_records_release(loaded, count);

    printf("2) invalid version rejected\n");
    FILE *file = fopen(path, "wb");
    if (file) {
        fputs("{\"version\":2,\"records\":[]}", file);
        fclose(file);
    }
    loaded = NULL;
    count = 0;
    check(ww_roi_records_load(path, &loaded, &count) == WW_ERR_CORRUPT,
          "version 2 rejected");
    ww_roi_records_release(loaded, count);

    printf("3) invalid record skipped\n");
    file = fopen(path, "wb");
    if (file) {
        fputs("{\"version\":1,\"records\":["
              "{\"id\":1,\"image_name\":\"a\",\"image_path\":\"/a\","
              "\"rect\":{\"x\":1,\"y\":2,\"width\":10,\"height\":20},"
              "\"window_storage\":{\"level\":5,\"width\":6},"
              "\"window_modality\":{\"level\":5,\"width\":6},"
              "\"scale\":{\"slope\":1,\"intercept\":0,\"storage_offset\":0}},"
              "{\"id\":2,\"image_name\":\"b\",\"image_path\":\"/b\"}"
              "]}", file);
        fclose(file);
    }
    loaded = NULL;
    count = 0;
    check(ww_roi_records_load(path, &loaded, &count) == WW_OK && count == 1,
          "one valid record loaded");
    ww_roi_records_release(loaded, count);

    unlink(path);
    for (size_t i = 0; i < 2; ++i) ww_roi_record_release(&records[i]);

    printf("\n%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL",
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
