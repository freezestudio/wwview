#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../src/core/cache.h"

static int g_failures;

static void check(bool condition, const char *what)
{
    printf("  [%s] %s\n", condition ? "OK" : "FAIL", what);
    if (!condition) ++g_failures;
}

static ww_image *make_image(uint32_t width, uint32_t height)
{
    ww_image *image = calloc(1, sizeof(*image));
    if (!image) return NULL;
    image->pixels = calloc((size_t)width * height, sizeof(uint16_t));
    if (!image->pixels) {
        free(image);
        return NULL;
    }
    image->width = width;
    image->height = height;
    image->frames = 1;
    image->bits_stored = 16;
    image->owned = true;
    return image;
}

int main(void)
{
    printf("1) create / capacity\n");
    ww_cache *cache = ww_cache_create(2, 0);
    check(cache != NULL, "cache created");
    check(ww_cache_capacity(cache) == 2, "capacity reported");
    check(ww_cache_count(cache) == 0, "empty after create");

    printf("2) put / take\n");
    ww_image *a = make_image(4, 4);
    ww_image *b = make_image(4, 4);
    check(a && b, "test images allocated");
    check(ww_cache_put(cache, "/a.dcm", a), "put a");
    check(ww_cache_put(cache, "/b.dcm", b), "put b");
    check(ww_cache_count(cache) == 2, "count is 2");
    check(ww_cache_contains(cache, "/a.dcm"), "contains a");
    check(!ww_cache_contains(cache, "/missing.dcm"), "missing not contained");

    ww_image *taken = ww_cache_take(cache, "/a.dcm");
    check(taken == a, "take returns same pointer");
    check(ww_cache_count(cache) == 1, "count drops after take");
    check(!ww_cache_contains(cache, "/a.dcm"), "taken entry removed");
    ww_image_free(taken);
    check(ww_cache_take(cache, "/a.dcm") == NULL, "second take misses");

    printf("3) LRU eviction\n");
    ww_image *c = make_image(4, 4);
    ww_image *d = make_image(4, 4);
    check(c && d, "more test images allocated");
    check(ww_cache_put(cache, "/c.dcm", c), "put c (evicts a? already taken)");
    /* b, c -> touch b by taking and putting back, then insert d evicts c */
    ww_image *b_again = ww_cache_take(cache, "/b.dcm");
    check(b_again == b, "take b for MRU touch");
    check(ww_cache_put(cache, "/b.dcm", b_again), "put b back as MRU");
    check(ww_cache_put(cache, "/d.dcm", d), "put d evicts LRU c");
    check(ww_cache_count(cache) == 2, "count stays at capacity");
    check(ww_cache_contains(cache, "/b.dcm"), "b survives (was touched)");
    check(ww_cache_contains(cache, "/d.dcm"), "d present");
    check(!ww_cache_contains(cache, "/c.dcm"), "c evicted");

    printf("4) replace same path\n");
    ww_image *new_b = make_image(8, 8);
    check(new_b != NULL, "replacement allocated");
    check(ww_cache_put(cache, "/b.dcm", new_b), "replace b");
    check(ww_cache_count(cache) == 2, "replace does not grow count");
    ww_image *from_cache = ww_cache_take(cache, "/b.dcm");
    check(from_cache == new_b, "replacement is visible, old freed");
    ww_image_free(from_cache);

    printf("5) capacity 0 and 1\n");
    ww_cache *tiny = ww_cache_create(0, 0);
    check(tiny != NULL, "zero-capacity cache created");
    ww_image *discarded = make_image(4, 4);
    check(ww_cache_put(tiny, "/x", discarded), "zero-capacity put succeeds");
    check(ww_cache_count(tiny) == 0, "zero-capacity cache keeps nothing");
    ww_cache_destroy(tiny);

    ww_cache *single = ww_cache_create(1, 0);
    ww_image *s1 = make_image(4, 4);
    ww_image *s2 = make_image(4, 4);
    check(ww_cache_put(single, "/s1", s1), "put s1");
    check(ww_cache_put(single, "/s2", s2), "put s2 evicts s1");
    check(ww_cache_count(single) == 1, "single entry remains");
    check(ww_cache_contains(single, "/s2"), "s2 kept");
    check(!ww_cache_contains(single, "/s1"), "s1 evicted");
    ww_cache_destroy(single);

    printf("6) byte budget\n");
    ww_cache *budget = ww_cache_create(10, 64); /* 4x4 图像各 32 字节 */
    ww_image *ba = make_image(4, 4);
    ww_image *bb = make_image(4, 4);
    ww_image *bc = make_image(4, 4);
    check(ba && bb && bc, "budget test images allocated");
    check(ww_cache_put(budget, "/ba", ba), "put ba");
    check(ww_cache_put(budget, "/bb", bb), "put bb");
    check(ww_cache_bytes(budget) == 64, "bytes tracked at 64");
    check(ww_cache_put(budget, "/bc", bc), "put bc exceeds byte budget");
    check(ww_cache_bytes(budget) <= 64, "bytes stay within budget");
    check(!ww_cache_contains(budget, "/ba"), "oldest evicted by bytes");
    check(ww_cache_contains(budget, "/bc"), "newest kept by bytes");
    ww_cache_destroy(budget);

    printf("7) null safety / clear\n");
    check(ww_cache_put(cache, NULL, NULL) == false, "put null rejected");
    check(ww_cache_take(NULL, "/a") == NULL, "take null cache");
    ww_cache_clear(cache);
    check(ww_cache_count(cache) == 0, "clear empties cache");
    ww_cache_destroy(cache);
    ww_cache_destroy(NULL);

    printf("\n%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL",
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
