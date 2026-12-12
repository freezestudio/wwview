#ifndef WW_CACHE_H
#define WW_CACHE_H

#include <stdbool.h>
#include <stddef.h>

#include <ww/image.h>

/* 图像 LRU 缓存（内部接口，不对外暴露）。
 *
 * 所有权约定：缓存持有放入图像的强引用，put 成功后由缓存负责释放；
 * take 把图像所有权交还给调用方。因此当前显示的图像始终由调用方
 * （ww_app_state.image）持有，不会被后台淘汰。 */

typedef struct ww_cache ww_cache;

/* capacity 为可缓存图像数量，max_bytes 为缓存图像像素总字节上限
 * （0 表示不限）。任一上限超出的最旧图像会被淘汰。
 * capacity 为 0 时 put 立即释放图像。 */
ww_cache *ww_cache_create(size_t capacity, size_t max_bytes);
void      ww_cache_destroy(ww_cache *cache);

/* 取出并移除缓存项，命中时所有权转移给调用方，未命中返回 NULL。
 * 取出会同时把它从 LRU 链表中摘除。 */
ww_image *ww_cache_take(ww_cache *cache, const char *path);

/* 放入/替换缓存项，成功或失败都会接管 image 的所有权。
 * 复用同一 path 时替换旧图像并标记为最近使用。
 * 返回 false 表示内部内存不足（图像已释放）。 */
bool ww_cache_put(ww_cache *cache, const char *path, ww_image *image);

bool   ww_cache_contains(const ww_cache *cache, const char *path);
size_t ww_cache_count(const ww_cache *cache);
size_t ww_cache_capacity(const ww_cache *cache);
size_t ww_cache_bytes(const ww_cache *cache);

/* 清空所有缓存项并释放图像。 */
void ww_cache_clear(ww_cache *cache);

#endif
