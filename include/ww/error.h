#ifndef WW_ERROR_H
#define WW_ERROR_H

typedef enum {
    WW_OK = 0,
    WW_ERR_IO,
    WW_ERR_UNSUPPORTED,
    WW_ERR_CORRUPT,
    WW_ERR_OOM,
    WW_ERR_MISMATCH
} ww_error;

const char *ww_error_string(ww_error error);

#endif
