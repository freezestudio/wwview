#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "file_dialog.h"

static const SDL_DialogFileFilter k_filters[] = {
    { "Medical images (*.dcm, *.dicom, *.tif, *.tiff)",
      "dcm;dicom;tif;tiff" },
    { "All files", "*" },
};

static const SDL_DialogFileFilter k_save_filters[] = {
    { "labelme JSON (*.json)", "json" },
    { "All files", "*" },
};

/* SDL 的对话框回调可能来自其他线程，结果通过互斥量交给主线程。 */
static SDL_Mutex      *g_lock;
static bool            g_busy;
static bool            g_ready;
static ww_dialog_kind  g_kind;
static char           *g_path;

static char *duplicate_string(const char *text)
{
    if (!text) return NULL;
    size_t length = strlen(text);
    char *copy = malloc(length + 1);
    if (!copy) return NULL;
    memcpy(copy, text, length + 1);
    return copy;
}

static bool ensure_lock(void)
{
    if (g_lock) return true;
    g_lock = SDL_CreateMutex();
    return g_lock != NULL;
}

/* 默认位置以路径分隔符结尾时被对话框视为目录。 */
static char *folder_location(const char *directory)
{
    if (!directory || !directory[0]) return NULL;
    size_t length = strlen(directory);
    char last = directory[length - 1];
    if (last == '/' || last == '\\') return duplicate_string(directory);
    char *location = malloc(length + 2);
    if (!location) return NULL;
    memcpy(location, directory, length);
    location[length] = '/';
    location[length + 1] = 0;
    return location;
}

static void SDLCALL dialog_callback(void *userdata, const char *const *filelist,
                                    int filter)
{
    (void)userdata;
    (void)filter;

    char *path = NULL;
    if (filelist && filelist[0] && filelist[0][0]) {
        path = duplicate_string(filelist[0]);
    }

    if (!g_lock) {
        free(path);
        return;
    }
    SDL_LockMutex(g_lock);
    free(g_path);
    g_path = path;
    g_ready = true;
    SDL_UnlockMutex(g_lock);
}

static bool start_dialog(ww_dialog_kind kind, SDL_Window *window,
                         const char *default_directory, bool folder)
{
    if (g_busy || !ensure_lock()) return false;

    char *location = folder_location(default_directory);
    SDL_LockMutex(g_lock);
    free(g_path);
    g_path = NULL;
    g_ready = false;
    g_kind = kind;
    SDL_UnlockMutex(g_lock);
    g_busy = true;

    if (folder) {
        SDL_ShowOpenFolderDialog(dialog_callback, NULL, window, location,
                                 false);
    } else {
        SDL_ShowOpenFileDialog(dialog_callback, NULL, window, k_filters,
                               (int)(sizeof(k_filters) / sizeof(k_filters[0])),
                               location, false);
    }
    free(location);
    return true;
}

bool ww_dialog_open_file(SDL_Window *window, const char *default_directory)
{
    return start_dialog(WW_DIALOG_OPEN_FILE, window, default_directory, false);
}

bool ww_dialog_open_folder(SDL_Window *window, const char *default_directory)
{
    return start_dialog(WW_DIALOG_OPEN_FOLDER, window, default_directory, true);
}

bool ww_dialog_save_file(SDL_Window *window, const char *default_location)
{
    if (g_busy || !ensure_lock()) return false;

    char *location = duplicate_string(default_location);
    SDL_LockMutex(g_lock);
    free(g_path);
    g_path = NULL;
    g_ready = false;
    g_kind = WW_DIALOG_SAVE_FILE;
    SDL_UnlockMutex(g_lock);
    g_busy = true;

    SDL_ShowSaveFileDialog(dialog_callback, NULL, window, k_save_filters,
                           (int)(sizeof(k_save_filters) /
                                 sizeof(k_save_filters[0])),
                           location);
    free(location);
    return true;
}

bool ww_dialog_busy(void)
{
    return g_busy;
}

bool ww_dialog_poll(ww_dialog_kind *kind, char **path)
{
    if (!g_busy || !g_lock) return false;

    SDL_LockMutex(g_lock);
    if (!g_ready) {
        SDL_UnlockMutex(g_lock);
        return false;
    }
    if (kind) *kind = g_kind;
    if (path) {
        *path = g_path;
        g_path = NULL;
    } else {
        free(g_path);
        g_path = NULL;
    }
    g_ready = false;
    SDL_UnlockMutex(g_lock);

    g_busy = false;
    g_kind = WW_DIALOG_NONE;
    return true;
}

void ww_dialog_shutdown(void)
{
    if (g_busy || !g_lock) return;
    SDL_DestroyMutex(g_lock);
    g_lock = NULL;
    free(g_path);
    g_path = NULL;
    g_ready = false;
}
