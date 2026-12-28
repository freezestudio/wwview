#ifndef WW_FILE_DIALOG_H
#define WW_FILE_DIALOG_H

#include <stdbool.h>

#include <SDL3/SDL.h>

typedef enum {
    WW_DIALOG_NONE = 0,
    WW_DIALOG_OPEN_FILE,
    WW_DIALOG_OPEN_FOLDER,
    WW_DIALOG_SAVE_FILE
} ww_dialog_kind;

/* 打开原生文件/目录选择框；同一时间只允许一个。default_directory 为
 * UTF-8 路径，可为 NULL。 */
bool ww_dialog_open_file(SDL_Window *window, const char *default_directory);
bool ww_dialog_open_folder(SDL_Window *window, const char *default_directory);
/* 打开原生保存文件对话框。default_location 可为目录或建议文件名（UTF-8）。 */
bool ww_dialog_save_file(SDL_Window *window, const char *default_location);

bool ww_dialog_busy(void);

/* 主线程轮询。返回 true 表示对话框结束；*kind 为类型，*path 为选定路径
 * （调用方 free），取消/出错时为 NULL。 */
bool ww_dialog_poll(ww_dialog_kind *kind, char **path);

void ww_dialog_shutdown(void);

#endif
