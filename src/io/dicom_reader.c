#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ww/dicom.h>
#include <ww/image.h>

#include "../core/utf8_path.h"

struct ww_dicom {
    uint8_t       *buffer;
    size_t         size;
    size_t         position;
    bool           explicit_vr;
    bool           big_endian;
    bool           encapsulated;
    bool           is_rle;
    bool           has_pixel_data;
    bool           has_high_bit;
    size_t         pixel_offset;
    size_t         pixel_length;
    ww_dicom_meta  meta;
};

#define WW_DICOM_MAX_FRAMES 100000u
#define WW_DICOM_MAX_TOTAL_PIXELS ((size_t)1 << 30)

static const struct {
    uint32_t    tag;
    const char *vr;
} k_vr_dictionary[] = {
    { 0x00080016, "UI" }, { 0x00080018, "UI" }, { 0x00080020, "DA" },
    { 0x00080030, "TM" }, { 0x00080060, "CS" }, { 0x00080070, "LO" },
    { 0x00080080, "LO" }, { 0x0008103E, "LO" },
    { 0x00100010, "PN" }, { 0x00100020, "LO" },
    { 0x0020000D, "UI" }, { 0x0020000E, "UI" }, { 0x00200011, "IS" },
    { 0x00200013, "IS" }, { 0x00200032, "DS" }, { 0x00200037, "DS" },
    { 0x00280002, "US" }, { 0x00280004, "CS" }, { 0x00280006, "US" },
    { 0x00280008, "IS" }, { 0x00280010, "US" }, { 0x00280011, "US" },
    { 0x00280030, "DS" },
    { 0x00280100, "US" }, { 0x00280101, "US" }, { 0x00280102, "US" },
    { 0x00280103, "US" }, { 0x00280106, "US" }, { 0x00280107, "US" },
    { 0x00280120, "US" }, { 0x00280121, "US" },
    { 0x00281050, "DS" }, { 0x00281051, "DS" }, { 0x00281052, "DS" },
    { 0x00281053, "DS" }, { 0x00281054, "LO" }, { 0x00281055, "LO" },
    { 0x00281056, "CS" },
    { 0x00282110, "CS" }, { 0x00282112, "DS" },
    { 0x00283010, "SQ" }, { 0x00283002, "US" }, { 0x00283003, "LO" },
    { 0x00283006, "OW" },
    { 0x20500020, "CS" },
    { 0x52009229, "SQ" }, { 0x52009230, "SQ" },
    { 0x00289132, "SQ" }, { 0x00289145, "SQ" },
    { 0x7FE00010, "OW" }, { 0x7FE00008, "OF" }, { 0x7FE00009, "OD" },
};

static uint16_t read_uint16(const uint8_t *data, bool big_endian)
{
    return big_endian
        ? (uint16_t)(((uint16_t)data[0] << 8) | data[1])
        : (uint16_t)(((uint16_t)data[1] << 8) | data[0]);
}

static uint32_t read_uint32(const uint8_t *data, bool big_endian)
{
    return big_endian
        ? ((uint32_t)data[0] << 24 | (uint32_t)data[1] << 16 |
           (uint32_t)data[2] << 8 | (uint32_t)data[3])
        : ((uint32_t)data[3] << 24 | (uint32_t)data[2] << 16 |
           (uint32_t)data[1] << 8 | (uint32_t)data[0]);
}

static bool read_us_value(const uint8_t *data, size_t length, bool big_endian,
                          uint16_t *out)
{
    if (!data || !out || length < 2) return false;
    *out = read_uint16(data, big_endian);
    return true;
}

static bool vr_has_32bit_length(const char *vr)
{
    return !strcmp(vr, "OB") || !strcmp(vr, "OW") || !strcmp(vr, "OF") ||
           !strcmp(vr, "SQ") || !strcmp(vr, "UT") || !strcmp(vr, "UN") ||
           !strcmp(vr, "OD") || !strcmp(vr, "OL") || !strcmp(vr, "OV") ||
           !strcmp(vr, "SV") || !strcmp(vr, "UV") || !strcmp(vr, "UC") ||
           !strcmp(vr, "UR");
}

static const char *vr_lookup(uint32_t tag)
{
    for (size_t i = 0; i < sizeof(k_vr_dictionary) / sizeof(k_vr_dictionary[0]);
         ++i) {
        if (k_vr_dictionary[i].tag == tag) return k_vr_dictionary[i].vr;
    }
    return "UN";
}

static void copy_trimmed(char *destination, size_t capacity,
                         const uint8_t *source, size_t length)
{
    if (capacity == 0) return;
    size_t n = length < capacity - 1 ? length : capacity - 1;
    memcpy(destination, source, n);
    destination[n] = 0;
    while (n > 0 && (destination[n - 1] == ' ' || destination[n - 1] == '\0')) {
        destination[--n] = 0;
    }
    char *separator = strchr(destination, '\\');
    if (separator) *separator = 0;
}

static double parse_decimal(const char *text)
{
    const char *p = text;
    while (isspace((unsigned char)*p)) ++p;

    int sign = 1;
    if (*p == '+' || *p == '-') {
        if (*p == '-') sign = -1;
        ++p;
    }

    double value = 0.0;
    bool any = false;
    while (isdigit((unsigned char)*p)) {
        value = value * 10.0 + (double)(*p - '0');
        any = true;
        ++p;
    }

    if (*p == '.') {
        ++p;
        double place = 0.1;
        while (isdigit((unsigned char)*p)) {
            value += (double)(*p - '0') * place;
            place *= 0.1;
            any = true;
            ++p;
        }
    }

    if (any && (*p == 'e' || *p == 'E')) {
        ++p;
        int exponent_sign = 1;
        if (*p == '+' || *p == '-') {
            if (*p == '-') exponent_sign = -1;
            ++p;
        }
        int exponent = 0;
        while (isdigit((unsigned char)*p)) {
            /* 限制指数累积，避免恶意 DS 值触发整数溢出。 */
            if (exponent < 1000) exponent = exponent * 10 + (*p - '0');
            ++p;
        }
        value *= pow(10.0, (double)(exponent_sign * exponent));
    }

    if (!isfinite(value)) return 0.0;
    return sign * value;
}

static int parse_ds_values(const uint8_t *data, size_t length,
                           double *out, int maximum)
{
    char buffer[512];
    size_t n = length < sizeof(buffer) - 1 ? length : sizeof(buffer) - 1;
    memcpy(buffer, data, n);
    buffer[n] = 0;

    int count = 0;
    char *cursor = buffer;
    while (count < maximum && *cursor) {
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        if (*cursor == 0) break;

        char *end = strchr(cursor, '\\');
        if (end) *end = 0;

        out[count++] = parse_decimal(cursor);
        if (!end) break;
        cursor = end + 1;
    }
    return count;
}

static int parse_is_value(const uint8_t *data, size_t length)
{
    char buffer[64];
    copy_trimmed(buffer, sizeof(buffer), data, length);
    double value = parse_decimal(buffer);
    if (!isfinite(value)) return 0;
    if (value > (double)INT_MAX) return INT_MAX;
    if (value < (double)INT_MIN) return INT_MIN;
    return (int)value;
}

static bool read_header(ww_dicom *dicom, uint32_t *tag, char vr[3],
                        uint32_t *length, bool *undefined)
{
    if (dicom->position + 8 > dicom->size) return false;

    uint16_t group = read_uint16(dicom->buffer + dicom->position,
                                 dicom->big_endian);
    uint16_t element = read_uint16(dicom->buffer + dicom->position + 2,
                                   dicom->big_endian);
    *tag = ((uint32_t)group << 16) | element;
    dicom->position += 4;

    if (group == 0xFFFE) {
        *length = read_uint32(dicom->buffer + dicom->position,
                              dicom->big_endian);
        dicom->position += 4;
        vr[0] = ' ';
        vr[1] = ' ';
        vr[2] = 0;
        *undefined = (*length == 0xFFFFFFFFu);
        return true;
    }

    if (dicom->explicit_vr) {
        if (dicom->position + 2 > dicom->size) return false;
        vr[0] = (char)dicom->buffer[dicom->position];
        vr[1] = (char)dicom->buffer[dicom->position + 1];
        vr[2] = 0;
        dicom->position += 2;

        if (vr_has_32bit_length(vr)) {
            if (dicom->position + 6 > dicom->size) return false;
            dicom->position += 2;
            *length = read_uint32(dicom->buffer + dicom->position,
                                  dicom->big_endian);
            dicom->position += 4;
        } else {
            if (dicom->position + 2 > dicom->size) return false;
            *length = read_uint16(dicom->buffer + dicom->position,
                                  dicom->big_endian);
            dicom->position += 2;
        }
    } else {
        const char *known_vr = vr_lookup(*tag);
        vr[0] = known_vr[0];
        vr[1] = known_vr[1];
        vr[2] = 0;
        if (dicom->position + 4 > dicom->size) return false;
        *length = read_uint32(dicom->buffer + dicom->position,
                              dicom->big_endian);
        dicom->position += 4;
    }

    *undefined = (*length == 0xFFFFFFFFu);
    return true;
}

static bool skip_elements(ww_dicom *dicom, int depth);
static bool skip_sequence(ww_dicom *dicom, int depth);

static bool skip_sequence(ww_dicom *dicom, int depth)
{
    if (depth > 64) return false;

    while (dicom->position + 8 <= dicom->size) {
        uint16_t group = read_uint16(dicom->buffer + dicom->position,
                                     dicom->big_endian);
        uint16_t element = read_uint16(dicom->buffer + dicom->position + 2,
                                       dicom->big_endian);
        uint32_t length = read_uint32(dicom->buffer + dicom->position + 4,
                                      dicom->big_endian);

        if (group != 0xFFFE) return false;
        dicom->position += 8;

        if (element == 0xE0DD) return true;

        if (element == 0xE000) {
            if (length == 0xFFFFFFFFu) {
                if (!skip_elements(dicom, depth + 1)) return false;
            } else {
                if (dicom->position > dicom->size ||
                    length > dicom->size - dicom->position) {
                    return false;
                }
                dicom->position += length;
            }
        } else {
            return false;
        }
    }
    return false;
}

static bool skip_elements(ww_dicom *dicom, int depth)
{
    if (depth > 64) return false;

    while (dicom->position + 8 <= dicom->size) {
        uint16_t group = read_uint16(dicom->buffer + dicom->position,
                                     dicom->big_endian);
        uint16_t element = read_uint16(dicom->buffer + dicom->position + 2,
                                       dicom->big_endian);

        if (group == 0xFFFE) {
            uint32_t length = read_uint32(dicom->buffer + dicom->position + 4,
                                          dicom->big_endian);
            dicom->position += 8;
            if (element == 0xE00D || element == 0xE0DD) return true;
            if (element == 0xE000) {
                if (length == 0xFFFFFFFFu) {
                    if (!skip_elements(dicom, depth + 1)) return false;
                } else {
                    if (dicom->position > dicom->size ||
                        length > dicom->size - dicom->position) {
                        return false;
                    }
                    dicom->position += length;
                }
            }
        } else {
            uint32_t tag;
            uint32_t length;
            char vr[3];
            bool undefined;
            if (!read_header(dicom, &tag, vr, &length, &undefined)) return false;
            if (undefined) {
                if (!skip_sequence(dicom, depth + 1)) return false;
            } else {
                if (dicom->position > dicom->size ||
                    length > dicom->size - dicom->position) {
                    return false;
                }
                dicom->position += length;
            }
        }
    }
    return false;
}

static bool parse_dataset(ww_dicom *dicom)
{
    int center_count = 0;
    int width_count = 0;

    while (dicom->position + 8 <= dicom->size) {
        uint32_t tag;
        uint32_t length;
        char vr[3];
        bool undefined;

        if (!read_header(dicom, &tag, vr, &length, &undefined)) return false;

        size_t value_position = dicom->position;

        if (tag == 0x7FE00010u) {
            dicom->has_pixel_data = true;
            dicom->pixel_offset = value_position;
            dicom->pixel_length = length;
            if (undefined) dicom->encapsulated = true;
            break;
        }

        if (undefined) {
            if (!skip_sequence(dicom, 0)) return false;
            continue;
        }

        if (value_position > dicom->size ||
            length > dicom->size - value_position) {
            return false;
        }

        const uint8_t *value = dicom->buffer + value_position;
        uint16_t raw = 0;
        switch (tag) {
        case 0x00080060:
            copy_trimmed(dicom->meta.modality, sizeof(dicom->meta.modality),
                         value, length);
            break;
        case 0x00080020:
            copy_trimmed(dicom->meta.study_date,
                         sizeof(dicom->meta.study_date), value, length);
            break;
        case 0x0020000D:
            copy_trimmed(dicom->meta.series_uid,
                         sizeof(dicom->meta.series_uid), value, length);
            break;
        case 0x00080018:
            copy_trimmed(dicom->meta.sop_instance_uid,
                         sizeof(dicom->meta.sop_instance_uid), value, length);
            break;
        case 0x00280010:
            if (!read_us_value(value, length, dicom->big_endian, &raw)) {
                return false;
            }
            dicom->meta.height = raw;
            break;
        case 0x00280011:
            if (!read_us_value(value, length, dicom->big_endian, &raw)) {
                return false;
            }
            dicom->meta.width = raw;
            break;
        case 0x00280002:
            if (!read_us_value(value, length, dicom->big_endian, &raw)) {
                return false;
            }
            dicom->meta.samples_per_pixel = (uint8_t)raw;
            break;
        case 0x00280100:
            if (!read_us_value(value, length, dicom->big_endian, &raw)) {
                return false;
            }
            dicom->meta.bits_allocated = raw;
            break;
        case 0x00280101:
            if (!read_us_value(value, length, dicom->big_endian, &raw)) {
                return false;
            }
            dicom->meta.bits_stored = raw;
            break;
        case 0x00280102:
            if (!read_us_value(value, length, dicom->big_endian, &raw)) {
                return false;
            }
            dicom->meta.high_bit = raw;
            dicom->has_high_bit = true;
            break;
        case 0x00280103:
            if (!read_us_value(value, length, dicom->big_endian, &raw)) {
                return false;
            }
            dicom->meta.pixel_representation = (uint8_t)raw;
            break;
        case 0x00280008: {
            int frames = parse_is_value(value, length);
            if (frames > 0) {
                if ((uint32_t)frames > WW_DICOM_MAX_FRAMES) return false;
                dicom->meta.frames = (uint32_t)frames;
            } else if (frames < 0) {
                return false;
            }
            break;
        }
        case 0x00280004:
            copy_trimmed(dicom->meta.photometric,
                         sizeof(dicom->meta.photometric), value, length);
            break;
        case 0x00281050:
            center_count = parse_ds_values(
                value, length, dicom->meta.window_centers,
                WW_MAX_WINDOW_PRESETS);
            break;
        case 0x00281051:
            width_count = parse_ds_values(
                value, length, dicom->meta.window_widths,
                WW_MAX_WINDOW_PRESETS);
            break;
        case 0x00281052: {
            char temporary[64];
            copy_trimmed(temporary, sizeof(temporary), value, length);
            dicom->meta.rescale_intercept = parse_decimal(temporary);
            break;
        }
        case 0x00281053: {
            char temporary[64];
            copy_trimmed(temporary, sizeof(temporary), value, length);
            dicom->meta.rescale_slope = parse_decimal(temporary);
            break;
        }
        case 0x00281056:
            copy_trimmed(dicom->meta.voi_lut_function,
                         sizeof(dicom->meta.voi_lut_function), value, length);
            break;
        case 0x00280120: {
            if (!read_us_value(value, length, dicom->big_endian, &raw)) {
                return false;
            }
            dicom->meta.padding_value = dicom->meta.pixel_representation
                ? (int32_t)(int16_t)raw
                : (int32_t)raw;
            dicom->meta.has_padding = 1;
            break;
        }
        case 0x00280121: {
            if (!read_us_value(value, length, dicom->big_endian, &raw)) {
                return false;
            }
            dicom->meta.padding_range_limit = dicom->meta.pixel_representation
                ? (int32_t)(int16_t)raw
                : (int32_t)raw;
            dicom->meta.has_padding_range = 1;
            break;
        }
        default:
            break;
        }

        dicom->position = value_position + length;
    }

    if (center_count > 0 && width_count > 0) {
        int count = center_count < width_count ? center_count : width_count;
        if (count > WW_MAX_WINDOW_PRESETS) count = WW_MAX_WINDOW_PRESETS;
        dicom->meta.window_count = count;
        dicom->meta.has_window = 1;
        dicom->meta.window_center = dicom->meta.window_centers[0];
        dicom->meta.window_width = dicom->meta.window_widths[0];
    }

    if (dicom->meta.frames == 0) dicom->meta.frames = 1;
    if (dicom->meta.rescale_slope == 0.0) dicom->meta.rescale_slope = 1.0;
    if (!dicom->has_high_bit) {
        dicom->meta.high_bit =
            dicom->meta.bits_stored > 0 ? dicom->meta.bits_stored - 1 : 0;
    }
    return true;
}

ww_error ww_dicom_open(const char *utf8_path, ww_dicom **out)
{
    if (!utf8_path || !out) return WW_ERR_IO;
    *out = NULL;

    FILE *file = ww_fopen_utf8(utf8_path, "rb");
    if (!file) return WW_ERR_IO;

    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return WW_ERR_IO;
    }
    long file_size = ftell(file);
    if (file_size < 132) {
        fclose(file);
        return WW_ERR_CORRUPT;
    }
    rewind(file);

    uint8_t *buffer = malloc((size_t)file_size);
    if (!buffer) {
        fclose(file);
        return WW_ERR_OOM;
    }
    if (fread(buffer, 1, (size_t)file_size, file) != (size_t)file_size) {
        fclose(file);
        free(buffer);
        return WW_ERR_IO;
    }
    fclose(file);

    if (memcmp(buffer + 128, "DICM", 4) != 0) {
        free(buffer);
        return WW_ERR_CORRUPT;
    }

    ww_dicom *dicom = calloc(1, sizeof(*dicom));
    if (!dicom) {
        free(buffer);
        return WW_ERR_OOM;
    }
    dicom->buffer = buffer;
    dicom->size = (size_t)file_size;
    dicom->position = 132;
    dicom->explicit_vr = true;
    dicom->big_endian = false;
    dicom->meta.rescale_slope = 1.0;
    dicom->meta.frames = 1;
    dicom->meta.samples_per_pixel = 1;

    while (dicom->position + 8 <= dicom->size) {
        size_t saved_position = dicom->position;
        uint32_t tag;
        uint32_t length;
        char vr[3];
        bool undefined;
        if (!read_header(dicom, &tag, vr, &length, &undefined)) break;
        if (((tag >> 16) & 0xFFFFu) != 0x0002u) {
            dicom->position = saved_position;
            break;
        }
        size_t value_position = dicom->position;
        if (value_position > dicom->size ||
            length > dicom->size - value_position) {
            ww_dicom_close(dicom);
            return WW_ERR_CORRUPT;
        }
        if (tag == 0x00020010u) {
            copy_trimmed(dicom->meta.transfer_syntax_uid,
                         sizeof(dicom->meta.transfer_syntax_uid),
                         dicom->buffer + value_position, length);
        }
        dicom->position = value_position + length;
    }

    const char *syntax = dicom->meta.transfer_syntax_uid;
    if (syntax[0] == 0) {
        ww_dicom_close(dicom);
        return WW_ERR_CORRUPT;
    }

    bool implicit = !strcmp(syntax, "1.2.840.10008.1.2");
    bool explicit_le = !strcmp(syntax, "1.2.840.10008.1.2.1");
    bool explicit_be = !strcmp(syntax, "1.2.840.10008.1.2.2");
    bool deflated = !strcmp(syntax, "1.2.840.10008.1.2.1.99");
    bool rle = !strcmp(syntax, "1.2.840.10008.1.2.5");
    bool jpeg_family = !strncmp(syntax, "1.2.840.10008.1.2.4.",
                                sizeof("1.2.840.10008.1.2.4.") - 1);

    if (deflated || (!implicit && !explicit_le && !explicit_be && !rle &&
                     !jpeg_family)) {
        ww_dicom_close(dicom);
        return WW_ERR_UNSUPPORTED;
    }

    dicom->explicit_vr = !implicit;
    dicom->big_endian = explicit_be;
    dicom->encapsulated = rle || jpeg_family;
    dicom->is_rle = rle;
    if (!parse_dataset(dicom)) {
        ww_dicom_close(dicom);
        return WW_ERR_CORRUPT;
    }

    *out = dicom;
    return WW_OK;
}

ww_error ww_dicom_get_meta(ww_dicom *dicom, ww_dicom_meta *out)
{
    if (!dicom || !out) return WW_ERR_CORRUPT;
    *out = dicom->meta;
    return WW_OK;
}

typedef struct {
    const uint8_t *data;
    size_t         length;
    size_t         item_offset;
} ww_fragment;

typedef struct {
    ww_fragment *items;
    size_t       count;
    size_t       capacity;
    uint32_t    *bot;
    size_t       bot_count;
    size_t       first_item_offset;
    size_t       end_offset;
} ww_fragment_list;

static void fragment_list_free(ww_fragment_list *list)
{
    free(list->items);
    free(list->bot);
    *list = (ww_fragment_list){0};
}

static ww_error collect_fragments(ww_dicom *dicom, ww_fragment_list *list)
{
    *list = (ww_fragment_list){0};

    size_t position = dicom->pixel_offset;
    if (position > dicom->size || dicom->size - position < 8) {
        return WW_ERR_CORRUPT;
    }

    uint16_t group = read_uint16(dicom->buffer + position, false);
    uint16_t element = read_uint16(dicom->buffer + position + 2, false);
    uint32_t length = read_uint32(dicom->buffer + position + 4, false);
    if (group != 0xFFFE || element != 0xE000) return WW_ERR_CORRUPT;
    position += 8;
    if (position > dicom->size || length > dicom->size - position) {
        return WW_ERR_CORRUPT;
    }

    if (length > 0) {
        if (length % 4 != 0) return WW_ERR_CORRUPT;
        list->bot_count = length / 4;
        list->bot = malloc(list->bot_count * sizeof(uint32_t));
        if (!list->bot) return WW_ERR_OOM;
        for (size_t i = 0; i < list->bot_count; ++i) {
            list->bot[i] =
                read_uint32(dicom->buffer + position + i * 4, false);
        }
    }
    position += length; /* Basic Offset Table */
    list->first_item_offset = position;

    while (position <= dicom->size && dicom->size - position >= 8) {
        size_t item_offset = position;
        group = read_uint16(dicom->buffer + position, false);
        element = read_uint16(dicom->buffer + position + 2, false);
        length = read_uint32(dicom->buffer + position + 4, false);
        if (group != 0xFFFE) break;
        position += 8;

        if (element == 0xE0DD) break;
        if (element != 0xE000 || length == 0xFFFFFFFFu) {
            fragment_list_free(list);
            return WW_ERR_CORRUPT;
        }
        if (position > dicom->size || length > dicom->size - position) {
            fragment_list_free(list);
            return WW_ERR_CORRUPT;
        }

        if (list->count == list->capacity) {
            size_t next = list->capacity ? list->capacity * 2 : 8;
            ww_fragment *resized =
                realloc(list->items, next * sizeof(ww_fragment));
            if (!resized) {
                fragment_list_free(list);
                return WW_ERR_OOM;
            }
            list->items = resized;
            list->capacity = next;
        }
        list->items[list->count].data = dicom->buffer + position;
        list->items[list->count].length = length;
        list->items[list->count].item_offset = item_offset;
        ++list->count;
        list->end_offset = position + length;
        position += length;
    }

    if (list->count == 0) {
        fragment_list_free(list);
        return WW_ERR_CORRUPT;
    }
    return WW_OK;
}

static ww_error build_frame_buffer(const ww_fragment_list *list,
                                   size_t start_offset, size_t end_offset,
                                   uint8_t **out, size_t *out_size)
{
    *out = NULL;
    *out_size = 0;

    size_t start_index = SIZE_MAX;
    size_t start_skip = 0;
    for (size_t i = 0; i < list->count; ++i) {
        const ww_fragment *fragment = &list->items[i];
        size_t data_offset = fragment->item_offset + 8;
        if (start_offset == fragment->item_offset) {
            start_index = i;
            start_skip = 0;
            break;
        }
        if (start_offset >= data_offset &&
            start_offset < data_offset + fragment->length) {
            start_index = i;
            start_skip = start_offset - data_offset;
            break;
        }
        if (start_offset < fragment->item_offset) {
            start_index = i;
            start_skip = 0;
            break;
        }
    }
    if (start_index == SIZE_MAX) return WW_ERR_CORRUPT;

    size_t total = 0;
    for (size_t i = start_index; i < list->count; ++i) {
        if (list->items[i].item_offset >= end_offset) break;
        size_t length = list->items[i].length;
        if (i == start_index) {
            if (start_skip >= length) continue;
            length -= start_skip;
        }
        if (length > SIZE_MAX - total) return WW_ERR_CORRUPT;
        total += length;
    }
    if (total == 0) return WW_ERR_CORRUPT;

    uint8_t *buffer = malloc(total);
    if (!buffer) return WW_ERR_OOM;

    size_t written = 0;
    for (size_t i = start_index; i < list->count; ++i) {
        if (list->items[i].item_offset >= end_offset) break;
        size_t skip = i == start_index ? start_skip : 0;
        if (skip >= list->items[i].length) continue;
        size_t length = list->items[i].length - skip;
        memcpy(buffer + written, list->items[i].data + skip, length);
        written += length;
    }

    if (written == 0) {
        free(buffer);
        return WW_ERR_CORRUPT;
    }
    *out = buffer;
    *out_size = written;
    return WW_OK;
}

static bool packbits_decode(const uint8_t *source, size_t source_size,
                            uint8_t *destination, size_t destination_size)
{
    size_t source_position = 0;
    size_t destination_position = 0;

    while (source_position < source_size &&
           destination_position < destination_size) {
        int8_t control = (int8_t)source[source_position++];
        if (control >= 0) {
            size_t count = (size_t)control + 1;
            if (source_position + count > source_size ||
                destination_position + count > destination_size) {
                return false;
            }
            memcpy(destination + destination_position,
                   source + source_position, count);
            source_position += count;
            destination_position += count;
        } else if (control != -128) {
            size_t count = (size_t)(1 - control);
            if (source_position >= source_size ||
                destination_position + count > destination_size) {
                return false;
            }
            memset(destination + destination_position,
                   source[source_position++], count);
            destination_position += count;
        }
    }

    return destination_position == destination_size;
}

static bool decode_rle_frame(const uint8_t *frame, size_t frame_size,
                             uint16_t bits_allocated, uint16_t bits_stored,
                             uint32_t bit_shift, uint8_t pixel_representation,
                             uint16_t *out, size_t pixel_count)
{
    if (frame_size < 64) return false;

    uint32_t segment_count = read_uint32(frame, false);
    if (segment_count < 1 || segment_count > 15) return false;

    uint32_t offsets[16] = {0};
    for (int i = 0; i < 15; ++i) {
        offsets[i] = read_uint32(frame + 4 + (size_t)i * 4, false);
    }
    offsets[15] = frame_size > UINT32_MAX ? UINT32_MAX : (uint32_t)frame_size;

    uint32_t expected_segments = bits_allocated == 16 ? 2 : 1;
    if (segment_count < expected_segments) return false;
    if (pixel_count > SIZE_MAX / expected_segments) return false;

    uint8_t *planes = malloc((size_t)expected_segments * pixel_count);
    if (!planes) return false;

    for (uint32_t segment = 0; segment < expected_segments; ++segment) {
        size_t start = offsets[segment];
        size_t end = segment + 1 < segment_count ? offsets[segment + 1]
                                                 : frame_size;
        if (start >= end || end > frame_size) {
            free(planes);
            return false;
        }
        if (!packbits_decode(frame + start, end - start,
                             planes + (size_t)segment * pixel_count,
                             pixel_count)) {
            free(planes);
            return false;
        }
    }

    uint32_t effective_bits = bits_stored;
    uint32_t mask = effective_bits >= 16 ? 0xFFFFu
                                         : ((1u << effective_bits) - 1u);
    uint32_t offset = pixel_representation
        ? (1u << (effective_bits - 1))
        : 0u;

    for (size_t i = 0; i < pixel_count; ++i) {
        uint32_t raw = bits_allocated == 16
            ? ((uint32_t)planes[i] << 8) |
                  (uint32_t)planes[pixel_count + i]
            : planes[i];
        raw = (raw >> bit_shift) & mask;

        uint16_t storage;
        if (pixel_representation) {
            int32_t signed_value = (int32_t)raw;
            if (raw & (1u << (effective_bits - 1))) {
                signed_value -= (int32_t)(1u << effective_bits);
            }
            storage = (uint16_t)(signed_value + (int32_t)offset);
        } else {
            storage = (uint16_t)raw;
        }
        out[i] = storage;
    }

    free(planes);
    return true;
}

ww_error ww_dicom_read_pixels(ww_dicom *dicom, uint16_t **pixels, size_t *count,
                              int *owned)
{
    if (!dicom || !pixels || !count || !owned) return WW_ERR_CORRUPT;

    const ww_dicom_meta *meta = &dicom->meta;
    if (!dicom->has_pixel_data) return WW_ERR_CORRUPT;
    if (meta->width == 0 || meta->height == 0) return WW_ERR_CORRUPT;
    if (meta->samples_per_pixel != 1) return WW_ERR_UNSUPPORTED;
    if (meta->photometric[0] &&
        strcmp(meta->photometric, "MONOCHROME1") != 0 &&
        strcmp(meta->photometric, "MONOCHROME2") != 0) {
        return WW_ERR_UNSUPPORTED;
    }
    if (meta->bits_allocated != 8 && meta->bits_allocated != 16) {
        return WW_ERR_UNSUPPORTED;
    }
    if (meta->bits_stored == 0 || meta->bits_stored > meta->bits_allocated) {
        return WW_ERR_CORRUPT;
    }
    if (meta->high_bit < meta->bits_stored - 1 ||
        meta->high_bit >= meta->bits_allocated) {
        return WW_ERR_CORRUPT;
    }

    uint32_t frames = meta->frames ? meta->frames : 1;
    if (frames > WW_DICOM_MAX_FRAMES) return WW_ERR_CORRUPT;
    size_t bytes_per_sample = meta->bits_allocated / 8;
    if ((size_t)meta->width > SIZE_MAX / meta->height) return WW_ERR_CORRUPT;
    size_t pixel_count = (size_t)meta->width * meta->height;
    if (pixel_count > SIZE_MAX / frames) return WW_ERR_CORRUPT;
    size_t total_pixels = pixel_count * frames;
    if (total_pixels > WW_DICOM_MAX_TOTAL_PIXELS ||
        total_pixels > SIZE_MAX / sizeof(uint16_t) ||
        total_pixels > SIZE_MAX / bytes_per_sample) {
        return WW_ERR_CORRUPT;
    }

    uint32_t effective_bits = meta->bits_stored;
    uint32_t bit_shift = meta->high_bit + 1 - meta->bits_stored;
    uint32_t mask = effective_bits >= 16 ? 0xFFFFu
                                         : ((1u << effective_bits) - 1u);
    uint32_t offset = meta->pixel_representation
        ? (1u << (effective_bits - 1))
        : 0u;

    if (dicom->encapsulated) {
        if (!dicom->is_rle) return WW_ERR_UNSUPPORTED;

        ww_fragment_list fragments;
        ww_error error = collect_fragments(dicom, &fragments);
        if (error != WW_OK) return error;

        uint16_t *result = malloc(total_pixels * sizeof(uint16_t));
        if (!result) {
            fragment_list_free(&fragments);
            return WW_ERR_OOM;
        }

        bool decoded = true;
        if (frames == 1) {
            uint8_t *frame = NULL;
            size_t frame_size = 0;
            error = build_frame_buffer(&fragments, fragments.first_item_offset,
                                       fragments.end_offset, &frame,
                                       &frame_size);
            if (error != WW_OK) {
                decoded = false;
            } else {
                decoded = decode_rle_frame(
                    frame, frame_size, meta->bits_allocated,
                    meta->bits_stored, bit_shift, meta->pixel_representation,
                    result, pixel_count);
                free(frame);
            }
        } else if (fragments.bot_count >= frames) {
            for (uint32_t i = 0; i < frames && decoded; ++i) {
                size_t start =
                    fragments.first_item_offset + fragments.bot[i];
                size_t end = i + 1 < frames
                    ? fragments.first_item_offset + fragments.bot[i + 1]
                    : fragments.end_offset;
                uint8_t *frame = NULL;
                size_t frame_size = 0;
                error = build_frame_buffer(&fragments, start, end, &frame,
                                           &frame_size);
                if (error != WW_OK) {
                    decoded = false;
                    break;
                }
                decoded = decode_rle_frame(
                    frame, frame_size, meta->bits_allocated,
                    meta->bits_stored, bit_shift,
                    meta->pixel_representation,
                    result + (size_t)i * pixel_count, pixel_count);
                free(frame);
            }
        } else if (fragments.count == frames) {
            for (uint32_t i = 0; i < frames && decoded; ++i) {
                size_t start = fragments.items[i].item_offset;
                size_t end = i + 1 < fragments.count
                    ? fragments.items[i + 1].item_offset
                    : fragments.end_offset;
                uint8_t *frame = NULL;
                size_t frame_size = 0;
                error = build_frame_buffer(&fragments, start, end, &frame,
                                           &frame_size);
                if (error != WW_OK) {
                    decoded = false;
                    break;
                }
                decoded = decode_rle_frame(
                    frame, frame_size, meta->bits_allocated,
                    meta->bits_stored, bit_shift,
                    meta->pixel_representation,
                    result + (size_t)i * pixel_count, pixel_count);
                free(frame);
            }
        } else {
            decoded = false;
        }

        fragment_list_free(&fragments);
        if (!decoded) {
            free(result);
            return WW_ERR_CORRUPT;
        }

        *pixels = result;
        *count = total_pixels;
        *owned = 1;
        return WW_OK;
    }

    size_t byte_count = total_pixels * bytes_per_sample;
    if (byte_count > dicom->pixel_length ||
        dicom->pixel_offset > dicom->size ||
        byte_count > dicom->size - dicom->pixel_offset) {
        return WW_ERR_CORRUPT;
    }

    uint16_t *result = malloc(total_pixels * sizeof(uint16_t));
    if (!result) return WW_ERR_OOM;

    const uint8_t *data = dicom->buffer + dicom->pixel_offset;

    for (size_t i = 0; i < total_pixels; ++i) {
        uint32_t raw = meta->bits_allocated == 16
            ? read_uint16(data + i * 2, dicom->big_endian)
            : data[i];
        raw = (raw >> bit_shift) & mask;

        uint16_t storage;
        if (meta->pixel_representation) {
            int32_t signed_value = (int32_t)raw;
            if (raw & (1u << (effective_bits - 1))) {
                signed_value -= (int32_t)(1u << effective_bits);
            }
            storage = (uint16_t)(signed_value + (int32_t)offset);
        } else {
            storage = (uint16_t)raw;
        }
        result[i] = storage;
    }

    *pixels = result;
    *count = total_pixels;
    *owned = 1;
    return WW_OK;
}

void ww_dicom_close(ww_dicom *dicom)
{
    if (!dicom) return;
    free(dicom->buffer);
    free(dicom);
}
