#include <ww/error.h>

const char *ww_error_string(ww_error error)
{
    switch (error) {
    case WW_OK:
        return "ok";
    case WW_ERR_IO:
        return "I/O error";
    case WW_ERR_UNSUPPORTED:
        return "unsupported";
    case WW_ERR_CORRUPT:
        return "corrupt data";
    case WW_ERR_OOM:
        return "out of memory";
    case WW_ERR_MISMATCH:
        return "image size mismatch";
    default:
        return "unknown error";
    }
}
