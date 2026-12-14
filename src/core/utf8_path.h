#ifndef WW_UTF8_PATH_H
#define WW_UTF8_PATH_H

/* Windows 上 fopen/remove/rename 按 ANSI 代码页解释路径，而应用内部统一
 * 使用 UTF-8。这里提供一组 UTF-8 路径包装，保证中文目录/文件名可用。 */

#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <io.h>

static inline wchar_t *ww_utf8_to_wide(const char *utf8)
{
    if (!utf8) return NULL;
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1,
                                     NULL, 0);
    if (length <= 0) return NULL;
    wchar_t *wide = malloc((size_t)length * sizeof(wchar_t));
    if (!wide) return NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, wide,
                            length) <= 0) {
        free(wide);
        return NULL;
    }
    return wide;
}

/* 命令行参数由 CRT 按 ANSI 代码页转换，这里还原为 UTF-8。 */
static inline char *ww_ansi_to_utf8(const char *ansi)
{
    if (!ansi) return NULL;
    int length = MultiByteToWideChar(CP_ACP, 0, ansi, -1, NULL, 0);
    if (length <= 0) return NULL;
    wchar_t *wide = malloc((size_t)length * sizeof(wchar_t));
    if (!wide) return NULL;
    if (MultiByteToWideChar(CP_ACP, 0, ansi, -1, wide, length) <= 0) {
        free(wide);
        return NULL;
    }
    int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
    char *utf8 = bytes > 0 ? malloc((size_t)bytes) : NULL;
    if (utf8) {
        WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8, bytes, NULL, NULL);
    }
    free(wide);
    return utf8;
}

static inline FILE *ww_fopen_utf8(const char *path, const char *mode)
{
    wchar_t *wide_path = ww_utf8_to_wide(path);
    if (!wide_path) return NULL;
    wchar_t wide_mode[8];
    size_t i = 0;
    for (; mode && mode[i] && i + 1 < sizeof(wide_mode) / sizeof(wchar_t);
         ++i) {
        wide_mode[i] = (wchar_t)(unsigned char)mode[i];
    }
    wide_mode[i] = 0;
    FILE *file = _wfopen(wide_path, wide_mode);
    free(wide_path);
    return file;
}

static inline int ww_remove_utf8(const char *path)
{
    wchar_t *wide = ww_utf8_to_wide(path);
    if (!wide) return -1;
    int result = _wremove(wide);
    free(wide);
    return result;
}

/* 覆盖目标文件（Windows 的 rename 在目标存在时会失败）。 */
static inline int ww_rename_utf8(const char *from, const char *to)
{
    wchar_t *wide_from = ww_utf8_to_wide(from);
    wchar_t *wide_to = ww_utf8_to_wide(to);
    int result = -1;
    if (wide_from && wide_to) {
        result = MoveFileExW(wide_from, wide_to, MOVEFILE_REPLACE_EXISTING)
            ? 0
            : -1;
    }
    free(wide_from);
    free(wide_to);
    return result;
}

#else

#define ww_fopen_utf8  fopen
#define ww_remove_utf8 remove
#define ww_rename_utf8 rename

#endif

#endif
