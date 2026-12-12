/*
 * dicom_reader_poc.c — 纯 C DICOM Part 10 只读解析 PoC
 *
 * 目的：验证不依赖 DCMTK，仅用 C + libc 读取实际 DICOM 元数据与未压缩像素。
 *
 * 支持：
 *   - Part 10（128 字节前导 + "DICM"）
 *   - 文件元信息组 0002（Explicit VR LE）
 *   - Implicit VR LE、Explicit VR LE、Explicit VR BE
 *   - 未压缩 PixelData（16 位）
 *   - 跳过 defined/undefined-length 序列（含嵌套）
 *   - 检测 Deflated / 封装（RLE/JPEG）传输语法，但 PoC 不解码
 *
 * PoC 边界（正式实现需补齐）：
 *   - 只做原始 16 位统计，未做 BitsStored 掩码 / 符号扩展
 *   - 未读取 PixelPaddingRangeLimit、VOILUTFunction、多值窗、功能组
 *   - 使用 atof/atol，正式实现必须使用与 locale 无关的 DS/IS 解析
 *   - 正式压缩范围仅未压缩 + RLE；Deflated/JPEG/J2K/JPEG-LS 返回不支持
 *
 * 构建：
 *   cc -O2 -Wall -Wextra -o dicom_reader_poc poc/dicom_reader_poc.c
 * 运行：
 *   ./dicom_reader_poc ~/data/SRb1/20250630_144048.dcm
 *
 * 实测：55 个 Implicit VR LE 文件全部解析成功；explicit LE/BE 转换样本
 *       的像素统计与 DCMTK 一致（min=0 max=65515 mean=7327.17）。
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const uint8_t *buffer;
    size_t size;
    size_t position;
    int explicit_vr;          /* 1 = explicit VR, 0 = implicit */
    int big_endian;           /* 1 = big endian */

    char transfer_syntax[80];

    uint16_t rows, columns, bits_allocated, bits_stored, high_bit;
    uint16_t pixel_representation, samples_per_pixel;
    uint32_t frames;
    char photometric[32];

    int has_window_center, has_window_width;
    double window_center, window_width;
    double rescale_slope, rescale_intercept;

    int has_padding;
    int32_t padding_value;

    size_t pixel_offset, pixel_length;
    int pixel_encapsulated;

    int unsupported;          /* Deflated 等 */
} ww_dicom_poc;

static uint16_t read_uint16(const uint8_t *data, int big_endian)
{
    return big_endian
        ? (uint16_t)(((uint16_t)data[0] << 8) | data[1])
        : (uint16_t)(((uint16_t)data[1] << 8) | data[0]);
}

static uint32_t read_uint32(const uint8_t *data, int big_endian)
{
    return big_endian
        ? ((uint32_t)data[0] << 24 | (uint32_t)data[1] << 16 |
           (uint32_t)data[2] << 8 | (uint32_t)data[3])
        : ((uint32_t)data[3] << 24 | (uint32_t)data[2] << 16 |
           (uint32_t)data[1] << 8 | (uint32_t)data[0]);
}

static int vr_has_32bit_length(const char *vr)
{
    return !strcmp(vr, "OB") || !strcmp(vr, "OW") || !strcmp(vr, "OF") ||
           !strcmp(vr, "SQ") || !strcmp(vr, "UT") || !strcmp(vr, "UN") ||
           !strcmp(vr, "OD") || !strcmp(vr, "OL") || !strcmp(vr, "OV") ||
           !strcmp(vr, "SV") || !strcmp(vr, "UV") || !strcmp(vr, "UC") ||
           !strcmp(vr, "UR");
}

/* 只覆盖本项目需要的隐式 VR 标签；未知标签按 UN 处理（按长度跳过即可） */
static const struct { uint32_t tag; const char *vr; } k_vr_dictionary[] = {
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

static const char *vr_lookup(uint32_t tag)
{
    for (size_t i = 0; i < sizeof(k_vr_dictionary) /
                            sizeof(k_vr_dictionary[0]); ++i) {
        if (k_vr_dictionary[i].tag == tag) return k_vr_dictionary[i].vr;
    }
    return "UN";
}

static int read_header(ww_dicom_poc *dicom, uint32_t *tag, char vr[3],
                       uint32_t *length, int *undefined)
{
    if (dicom->position + 8 > dicom->size) return 0;

    uint16_t group = read_uint16(dicom->buffer + dicom->position,
                                 dicom->big_endian);
    uint16_t element = read_uint16(dicom->buffer + dicom->position + 2,
                                   dicom->big_endian);
    *tag = ((uint32_t)group << 16) | element;
    dicom->position += 4;

    /* Item / Delimiter 标签固定用 4 字节长度，且没有 VR */
    if (group == 0xFFFE) {
        *length = read_uint32(dicom->buffer + dicom->position,
                              dicom->big_endian);
        dicom->position += 4;
        vr[0] = ' ';
        vr[1] = ' ';
        vr[2] = 0;
        *undefined = (*length == 0xFFFFFFFFu);
        return 1;
    }

    if (dicom->explicit_vr) {
        if (dicom->position + 2 > dicom->size) return 0;
        vr[0] = (char)dicom->buffer[dicom->position];
        vr[1] = (char)dicom->buffer[dicom->position + 1];
        vr[2] = 0;
        dicom->position += 2;

        if (vr_has_32bit_length(vr)) {
            if (dicom->position + 6 > dicom->size) return 0;
            dicom->position += 2;            /* reserved */
            *length = read_uint32(dicom->buffer + dicom->position,
                                  dicom->big_endian);
            dicom->position += 4;
        } else {
            if (dicom->position + 2 > dicom->size) return 0;
            *length = read_uint16(dicom->buffer + dicom->position,
                                  dicom->big_endian);
            dicom->position += 2;
        }
    } else {
        const char *known_vr = vr_lookup(*tag);
        vr[0] = known_vr[0];
        vr[1] = known_vr[1];
        vr[2] = 0;
        if (dicom->position + 4 > dicom->size) return 0;
        *length = read_uint32(dicom->buffer + dicom->position,
                              dicom->big_endian);
        dicom->position += 4;
    }

    *undefined = (*length == 0xFFFFFFFFu);
    return 1;
}

static int skip_elements(ww_dicom_poc *dicom, int stop_at_item_delimiter,
                         int depth);
static int skip_sequence(ww_dicom_poc *dicom, int depth);

static int skip_sequence(ww_dicom_poc *dicom, int depth)
{
    if (depth > 64) return 0;

    while (dicom->position + 8 <= dicom->size) {
        uint16_t group = read_uint16(dicom->buffer + dicom->position,
                                     dicom->big_endian);
        uint16_t element = read_uint16(dicom->buffer + dicom->position + 2,
                                       dicom->big_endian);
        uint32_t length = read_uint32(dicom->buffer + dicom->position + 4,
                                      dicom->big_endian);

        if (group != 0xFFFE) return 0;
        dicom->position += 8;

        if (element == 0xE0DD) return 1;     /* Sequence Delimitation */

        if (element == 0xE000) {             /* Item */
            if (length == 0xFFFFFFFFu) {
                if (!skip_elements(dicom, 1, depth + 1)) return 0;
            } else {
                if (dicom->position + length > dicom->size) return 0;
                dicom->position += length;
            }
        } else {
            return 0;
        }
    }
    return 0;
}

static int skip_elements(ww_dicom_poc *dicom, int stop_at_item_delimiter,
                         int depth)
{
    if (depth > 64) return 0;

    while (dicom->position + 8 <= dicom->size) {
        uint16_t group = read_uint16(dicom->buffer + dicom->position,
                                     dicom->big_endian);
        uint16_t element = read_uint16(dicom->buffer + dicom->position + 2,
                                       dicom->big_endian);

        if (group == 0xFFFE) {
            uint32_t length = read_uint32(dicom->buffer + dicom->position + 4,
                                          dicom->big_endian);
            dicom->position += 8;
            if (element == 0xE00D) return 1; /* Item Delimitation */
            if (element == 0xE0DD) return 1; /* Sequence Delimitation */
            if (element == 0xE000) {
                if (length == 0xFFFFFFFFu) {
                    if (!skip_elements(dicom, 1, depth + 1)) return 0;
                } else {
                    if (dicom->position + length > dicom->size) return 0;
                    dicom->position += length;
                }
            }
        } else {
            uint32_t tag, length;
            char vr[3];
            int undefined;
            if (!read_header(dicom, &tag, vr, &length, &undefined)) return 0;
            if (undefined) {
                if (!skip_sequence(dicom, depth + 1)) return 0;
            } else {
                if (dicom->position + length > dicom->size) return 0;
                dicom->position += length;
            }
        }
    }

    (void)stop_at_item_delimiter;
    return 0;
}

static void copy_trimmed(char *destination, size_t capacity,
                         const uint8_t *source, uint32_t length)
{
    size_t n = length < capacity - 1 ? length : capacity - 1;
    memcpy(destination, source, n);
    destination[n] = 0;
    while (n > 0 && (destination[n - 1] == ' ' || destination[n - 1] == '\0')) {
        destination[--n] = 0;
    }
    char *separator = strchr(destination, '\\'); /* 多值时取第一个 */
    if (separator) *separator = 0;
}

static double first_decimal_string(const uint8_t *data, uint32_t length)
{
    char temporary[64];
    copy_trimmed(temporary, sizeof(temporary), data, length);
    return atof(temporary);
}

static long first_integer_string(const uint8_t *data, uint32_t length)
{
    char temporary[64];
    copy_trimmed(temporary, sizeof(temporary), data, length);
    return atol(temporary);
}

static int parse_dataset(ww_dicom_poc *dicom)
{
    while (dicom->position + 8 <= dicom->size) {
        uint32_t tag, length;
        char vr[3];
        int undefined;

        if (!read_header(dicom, &tag, vr, &length, &undefined)) return 0;

        size_t value_position = dicom->position;

        if (tag == 0x7FE00010u) {
            dicom->pixel_offset = value_position;
            dicom->pixel_length = length;
            dicom->pixel_encapsulated = undefined;
            return 1;
        }

        if (undefined) {
            if (!skip_sequence(dicom, 0)) return 0;
            continue;
        }

        if (value_position + length > dicom->size) return 0;

        switch (tag) {
        case 0x00280010:
            dicom->rows = read_uint16(dicom->buffer + value_position,
                                      dicom->big_endian);
            break;
        case 0x00280011:
            dicom->columns = read_uint16(dicom->buffer + value_position,
                                         dicom->big_endian);
            break;
        case 0x00280002:
            dicom->samples_per_pixel =
                read_uint16(dicom->buffer + value_position, dicom->big_endian);
            break;
        case 0x00280100:
            dicom->bits_allocated =
                read_uint16(dicom->buffer + value_position, dicom->big_endian);
            break;
        case 0x00280101:
            dicom->bits_stored =
                read_uint16(dicom->buffer + value_position, dicom->big_endian);
            break;
        case 0x00280102:
            dicom->high_bit =
                read_uint16(dicom->buffer + value_position, dicom->big_endian);
            break;
        case 0x00280103:
            dicom->pixel_representation =
                read_uint16(dicom->buffer + value_position, dicom->big_endian);
            break;
        case 0x00280008:
            dicom->frames = (uint32_t)first_integer_string(
                dicom->buffer + value_position, length);
            break;
        case 0x00280004:
            copy_trimmed(dicom->photometric, sizeof(dicom->photometric),
                         dicom->buffer + value_position, length);
            break;
        case 0x00281050:
            dicom->window_center =
                first_decimal_string(dicom->buffer + value_position, length);
            dicom->has_window_center = 1;
            break;
        case 0x00281051:
            dicom->window_width =
                first_decimal_string(dicom->buffer + value_position, length);
            dicom->has_window_width = 1;
            break;
        case 0x00281052:
            dicom->rescale_intercept =
                first_decimal_string(dicom->buffer + value_position, length);
            break;
        case 0x00281053:
            dicom->rescale_slope =
                first_decimal_string(dicom->buffer + value_position, length);
            break;
        case 0x00280120:
            dicom->padding_value = dicom->pixel_representation
                ? (int32_t)(int16_t)read_uint16(dicom->buffer + value_position,
                                                dicom->big_endian)
                : (int32_t)read_uint16(dicom->buffer + value_position,
                                       dicom->big_endian);
            dicom->has_padding = 1;
            break;
        default:
            break;
        }

        dicom->position = value_position + length;
    }
    return 0;
}

static int load_dicom_file(const char *path, ww_dicom_poc *dicom)
{
    memset(dicom, 0, sizeof(*dicom));
    dicom->rescale_slope = 1.0;

    FILE *file = fopen(path, "rb");
    if (!file) return 0;

    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return 0;
    }
    long file_size = ftell(file);
    if (file_size < 132) {
        fclose(file);
        return 0;
    }
    rewind(file);

    uint8_t *buffer = malloc((size_t)file_size);
    if (!buffer) {
        fclose(file);
        return 0;
    }
    if (fread(buffer, 1, (size_t)file_size, file) != (size_t)file_size) {
        fclose(file);
        free(buffer);
        return 0;
    }
    fclose(file);

    dicom->buffer = buffer;
    dicom->size = (size_t)file_size;
    dicom->position = 132;
    dicom->explicit_vr = 1;
    dicom->big_endian = 0;

    if (memcmp(buffer + 128, "DICM", 4) != 0) {
        free(buffer);
        return 0;
    }

    /* 文件元信息组 0002：始终 Explicit VR Little Endian */
    while (dicom->position + 8 <= dicom->size) {
        size_t saved_position = dicom->position;
        uint32_t tag, length;
        char vr[3];
        int undefined;
        if (!read_header(dicom, &tag, vr, &length, &undefined)) break;
        if (((tag >> 16) & 0xFFFFu) != 0x0002u) {
            dicom->position = saved_position;
            break;
        }
        size_t value_position = dicom->position;
        if (value_position + length > dicom->size) {
            free(buffer);
            return 0;
        }
        if (tag == 0x00020010u) {
            copy_trimmed(dicom->transfer_syntax,
                         sizeof(dicom->transfer_syntax),
                         dicom->buffer + value_position, length);
        }
        dicom->position = value_position + length;
    }

    int implicit = !strcmp(dicom->transfer_syntax, "1.2.840.10008.1.2");
    int big_endian =
        !strcmp(dicom->transfer_syntax, "1.2.840.10008.1.2.2");
    int deflated =
        !strcmp(dicom->transfer_syntax, "1.2.840.10008.1.2.1.99");

    if (deflated) {
        dicom->unsupported = 1;
        return 1;
    }

    dicom->explicit_vr = !implicit;
    dicom->big_endian = big_endian;
    parse_dataset(dicom);
    return 1;
}

static void print_dicom(const ww_dicom_poc *dicom, const char *path)
{
    uint32_t frame_count = dicom->frames ? dicom->frames : 1;

    printf("%s\n", path);
    printf("  transfer_syntax=%s rows=%u columns=%u bits_allocated=%u "
           "bits_stored=%u high_bit=%u pixel_representation=%u "
           "samples_per_pixel=%u frames=%u photometric=%s\n",
           dicom->transfer_syntax, dicom->rows, dicom->columns,
           dicom->bits_allocated, dicom->bits_stored, dicom->high_bit,
           dicom->pixel_representation, dicom->samples_per_pixel,
           frame_count, dicom->photometric);

    if (dicom->has_window_center && dicom->has_window_width) {
        printf("  window=%.0f/%.0f", dicom->window_center,
               dicom->window_width);
    } else {
        printf("  window=none");
    }
    printf(" rescale=%.0f/%.0f", dicom->rescale_slope,
           dicom->rescale_intercept);
    if (dicom->has_padding) printf(" padding=%d", dicom->padding_value);
    printf("\n");

    size_t expected = (size_t)dicom->rows * dicom->columns *
                      dicom->samples_per_pixel *
                      (dicom->bits_allocated / 8) * frame_count;

    printf("  pixel: offset=%zu length=%zu expected=%zu encapsulated=%d\n",
           dicom->pixel_offset, dicom->pixel_length, expected,
           dicom->pixel_encapsulated);

    if (dicom->pixel_encapsulated || dicom->unsupported) return;
    if (dicom->pixel_offset + dicom->pixel_length > dicom->size) return;
    if (dicom->bits_allocated != 16 || dicom->samples_per_pixel != 1) return;

    size_t pixel_count = (size_t)dicom->rows * dicom->columns * frame_count;
    const uint8_t *pixel_data = dicom->buffer + dicom->pixel_offset;
    uint16_t min_value = 65535, max_value = 0;
    unsigned long long sum = 0;

    for (size_t i = 0; i < pixel_count; ++i) {
        uint16_t value =
            read_uint16(pixel_data + i * 2, dicom->big_endian);
        if (value < min_value) min_value = value;
        if (value > max_value) max_value = value;
        sum += value;
    }

    printf("  stats: min=%u max=%u mean=%.2f\n", min_value, max_value,
           pixel_count ? (double)sum / (double)pixel_count : 0.0);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s file.dcm...\n", argv[0]);
        return 2;
    }

    int failures = 0;
    for (int i = 1; i < argc; ++i) {
        ww_dicom_poc dicom;
        if (!load_dicom_file(argv[i], &dicom)) {
            printf("FAIL %s\n", argv[i]);
            ++failures;
            continue;
        }
        if (dicom.unsupported) {
            printf("UNSUPPORTED %s (deflated)\n", argv[i]);
        } else {
            print_dicom(&dicom, argv[i]);
        }
        free((void *)dicom.buffer);
    }
    return failures ? 1 : 0;
}
