#include "cache.h"

#include <stdlib.h>
#include <string.h>

typedef struct ww_cache_entry {
    char                  *path;
    ww_image              *image;
    size_t                 bytes;
    struct ww_cache_entry *newer;
    struct ww_cache_entry *older;
} ww_cache_entry;

struct ww_cache {
    size_t          capacity;
    size_t          max_bytes;
    size_t          count;
    size_t          bytes;
    ww_cache_entry *newest; /* MRU */
    ww_cache_entry *oldest; /* LRU */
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

/* 与分配时保持一致：每个像素 2 字节，多帧累加。 */
static size_t image_bytes(const ww_image *image)
{
    if (!image) return 0;
    size_t pixels = (size_t)image->width * image->height;
    size_t frames = image->frames ? image->frames : 1;
    return pixels * frames * sizeof(uint16_t);
}

static void unlink_entry(ww_cache *cache, ww_cache_entry *entry)
{
    if (entry->newer) entry->newer->older = entry->older;
    else cache->newest = entry->older;
    if (entry->older) entry->older->newer = entry->newer;
    else cache->oldest = entry->newer;
    entry->newer = NULL;
    entry->older = NULL;
    --cache->count;
    cache->bytes -= entry->bytes;
}

static void link_newest(ww_cache *cache, ww_cache_entry *entry)
{
    entry->newer = NULL;
    entry->older = cache->newest;
    if (cache->newest) cache->newest->newer = entry;
    cache->newest = entry;
    if (!cache->oldest) cache->oldest = entry;
    ++cache->count;
    cache->bytes += entry->bytes;
}

static void free_entry(ww_cache *cache, ww_cache_entry *entry)
{
    unlink_entry(cache, entry);
    ww_image_free(entry->image);
    free(entry->path);
    free(entry);
}

static ww_cache_entry *find_entry(const ww_cache *cache, const char *path)
{
    if (!cache || !path) return NULL;
    for (ww_cache_entry *entry = cache->newest; entry; entry = entry->older) {
        if (!strcmp(entry->path, path)) return entry;
    }
    return NULL;
}

static bool over_limits(const ww_cache *cache)
{
    if (cache->count > cache->capacity) return true;
    return cache->max_bytes != 0 && cache->bytes > cache->max_bytes;
}

ww_cache *ww_cache_create(size_t capacity, size_t max_bytes)
{
    ww_cache *cache = calloc(1, sizeof(*cache));
    if (!cache) return NULL;
    cache->capacity = capacity;
    cache->max_bytes = max_bytes;
    return cache;
}

void ww_cache_destroy(ww_cache *cache)
{
    if (!cache) return;
    ww_cache_clear(cache);
    free(cache);
}

void ww_cache_clear(ww_cache *cache)
{
    if (!cache) return;
    while (cache->oldest) free_entry(cache, cache->oldest);
    cache->newest = NULL;
    cache->oldest = NULL;
    cache->count = 0;
    cache->bytes = 0;
}

ww_image *ww_cache_take(ww_cache *cache, const char *path)
{
    ww_cache_entry *entry = find_entry(cache, path);
    if (!entry) return NULL;
    ww_image *image = entry->image;
    unlink_entry(cache, entry);
    free(entry->path);
    free(entry);
    return image;
}

bool ww_cache_put(ww_cache *cache, const char *path, ww_image *image)
{
    if (!cache || !path || !image) {
        ww_image_free(image);
        return false;
    }

    ww_cache_entry *existing = find_entry(cache, path);
    if (existing) {
        unlink_entry(cache, existing);
        ww_image_free(existing->image);
        existing->image = image;
        existing->bytes = image_bytes(image);
        link_newest(cache, existing);
    } else {
        ww_cache_entry *entry = calloc(1, sizeof(*entry));
        char *copy = entry ? duplicate_string(path) : NULL;
        if (!entry || !copy) {
            free(entry);
            free(copy);
            ww_image_free(image);
            return false;
        }
        entry->path = copy;
        entry->image = image;
        entry->bytes = image_bytes(image);
        link_newest(cache, entry);
    }

    /* 当前图像由调用方持有，不在缓存中，因此淘汰不会影响显示。 */
    while (over_limits(cache) && cache->oldest) {
        free_entry(cache, cache->oldest);
    }
    return true;
}

bool ww_cache_contains(const ww_cache *cache, const char *path)
{
    return find_entry(cache, path) != NULL;
}

size_t ww_cache_count(const ww_cache *cache)
{
    return cache ? cache->count : 0;
}

size_t ww_cache_capacity(const ww_cache *cache)
{
    return cache ? cache->capacity : 0;
}

size_t ww_cache_bytes(const ww_cache *cache)
{
    return cache ? cache->bytes : 0;
}
