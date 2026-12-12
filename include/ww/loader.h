#ifndef WW_LOADER_H
#define WW_LOADER_H

#include <ww/error.h>
#include <ww/image.h>

/* 按扩展名/文件头分派到 DICOM 或 TIFF。成功后 *out 由调用方用
 * ww_image_free() 释放。 */
ww_error ww_image_load(const char *utf8_path, ww_image **out);

/* 模块级加载函数，通常由 ww_image_load 调用。 */
ww_error ww_dicom_load_image(const char *utf8_path, ww_image **out);
ww_error ww_tiff_load_image(const char *utf8_path, ww_image **out);

#endif
