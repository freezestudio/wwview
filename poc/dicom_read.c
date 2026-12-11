/*
 * dicom_read.c — 纯 C DICOM Part 10 只读解析 PoC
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
 * 构建：
 *   cc -O2 -Wall -Wextra -o dicom_read poc/dicom_read.c
 * 运行：
 *   ./dicom_read ~/data/SRb1/20250630_144048.dcm
 *
 * 实测：55 个 Implicit VR LE 文件全部解析成功；explicit LE/BE 转换样本
 *       的像素统计与 DCMTK 一致（min=0 max=65515 mean=7327.17）。
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const uint8_t *b;
    size_t n;
    size_t p;
    int expl;          /* 1 = explicit VR, 0 = implicit */
    int be;            /* 1 = big endian */

    char ts[80];

    uint16_t rows, cols, bits_allocated, bits_stored, high_bit;
    uint16_t pixel_representation, samples_per_pixel;
    uint32_t frames;
    char photometric[32];

    int has_wc, has_ww;
    double wc, ww;
    double rescale_slope, rescale_intercept;

    int has_padding;
    int32_t padding_value;

    size_t pixel_offset, pixel_length;
    int pixel_encapsulated;

    int unsupported;   /* Deflated 等 */
} Dcm;

static uint16_t rd16(const uint8_t *p, int be)
{
    return be ? (uint16_t)(((uint16_t)p[0] << 8) | p[1])
              : (uint16_t)(((uint16_t)p[1] << 8) | p[0]);
}

static uint32_t rd32(const uint8_t *p, int be)
{
    return be ? ((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
                 (uint32_t)p[2] << 8 | (uint32_t)p[3])
              : ((uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 |
                 (uint32_t)p[1] << 8 | (uint32_t)p[0]);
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
static const struct { uint32_t tag; const char *vr; } k_dict[] = {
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
    for (size_t i = 0; i < sizeof(k_dict) / sizeof(k_dict[0]); ++i) {
        if (k_dict[i].tag == tag) return k_dict[i].vr;
    }
    return "UN";
}

static int read_header(Dcm *d, uint32_t *tag, char vr[3],
                       uint32_t *len, int *undefined)
{
    if (d->p + 8 > d->n) return 0;

    uint16_t group = rd16(d->b + d->p, d->be);
    uint16_t elem = rd16(d->b + d->p + 2, d->be);
    *tag = ((uint32_t)group << 16) | elem;
    d->p += 4;

    /* Item / Delimiter 标签固定用 4 字节长度，且没有 VR */
    if (group == 0xFFFE) {
        *len = rd32(d->b + d->p, d->be);
        d->p += 4;
        vr[0] = ' '; vr[1] = ' '; vr[2] = 0;
        *undefined = (*len == 0xFFFFFFFFu);
        return 1;
    }

    if (d->expl) {
        if (d->p + 2 > d->n) return 0;
        vr[0] = (char)d->b[d->p];
        vr[1] = (char)d->b[d->p + 1];
        vr[2] = 0;
        d->p += 2;

        if (vr_has_32bit_length(vr)) {
            if (d->p + 6 > d->n) return 0;
            d->p += 2; /* reserved */
            *len = rd32(d->b + d->p, d->be);
            d->p += 4;
        } else {
            if (d->p + 2 > d->n) return 0;
            *len = rd16(d->b + d->p, d->be);
            d->p += 2;
        }
    } else {
        const char *v = vr_lookup(*tag);
        vr[0] = v[0]; vr[1] = v[1]; vr[2] = 0;
        if (d->p + 4 > d->n) return 0;
        *len = rd32(d->b + d->p, d->be);
        d->p += 4;
    }

    *undefined = (*len == 0xFFFFFFFFu);
    return 1;
}

static int skip_elements(Dcm *d, int stop_at_item_delimiter, int depth);
static int skip_sequence(Dcm *d, int depth);

static int skip_sequence(Dcm *d, int depth)
{
    if (depth > 64) return 0;

    while (d->p + 8 <= d->n) {
        uint16_t group = rd16(d->b + d->p, d->be);
        uint16_t elem = rd16(d->b + d->p + 2, d->be);
        uint32_t len = rd32(d->b + d->p + 4, d->be);

        if (group != 0xFFFE) return 0;
        d->p += 8;

        if (elem == 0xE0DD) return 1; /* Sequence Delimitation */

        if (elem == 0xE000) {         /* Item */
            if (len == 0xFFFFFFFFu) {
                if (!skip_elements(d, 1, depth + 1)) return 0;
            } else {
                if (d->p + len > d->n) return 0;
                d->p += len;
            }
        } else {
            return 0;
        }
    }
    return 0;
}

static int skip_elements(Dcm *d, int stop_at_item_delimiter, int depth)
{
    if (depth > 64) return 0;

    while (d->p + 8 <= d->n) {
        uint16_t group = rd16(d->b + d->p, d->be);
        uint16_t elem = rd16(d->b + d->p + 2, d->be);

        if (group == 0xFFFE) {
            uint32_t len = rd32(d->b + d->p + 4, d->be);
            d->p += 8;
            if (elem == 0xE00D) return 1;            /* Item Delimitation */
            if (elem == 0xE0DD) return 1;            /* Sequence Delimitation */
            if (elem == 0xE000) {
                if (len == 0xFFFFFFFFu) {
                    if (!skip_elements(d, 1, depth + 1)) return 0;
                } else {
                    if (d->p + len > d->n) return 0;
                    d->p += len;
                }
            }
        } else {
            uint32_t tag, len;
            char vr[3];
            int undefined;
            if (!read_header(d, &tag, vr, &len, &undefined)) return 0;
            if (undefined) {
                if (!skip_sequence(d, depth + 1)) return 0;
            } else {
                if (d->p + len > d->n) return 0;
                d->p += len;
            }
        }
    }

    (void)stop_at_item_delimiter;
    return 0;
}

static void copy_trim(char *dst, size_t cap, const uint8_t *src, uint32_t len)
{
    size_t n = len < cap - 1 ? len : cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
    while (n > 0 && (dst[n - 1] == ' ' || dst[n - 1] == '\0')) {
        dst[--n] = 0;
    }
    char *slash = strchr(dst, '\\'); /* 多值时取第一个 */
    if (slash) *slash = 0;
}

static double first_ds(const uint8_t *p, uint32_t len)
{
    char tmp[64];
    copy_trim(tmp, sizeof(tmp), p, len);
    return atof(tmp);
}

static long first_is(const uint8_t *p, uint32_t len)
{
    char tmp[64];
    copy_trim(tmp, sizeof(tmp), p, len);
    return atol(tmp);
}

static int parse_dataset(Dcm *d)
{
    while (d->p + 8 <= d->n) {
        uint32_t tag, len;
        char vr[3];
        int undefined;

        if (!read_header(d, &tag, vr, &len, &undefined)) return 0;

        size_t value = d->p;

        if (tag == 0x7FE00010u) {
            d->pixel_offset = value;
            d->pixel_length = len;
            d->pixel_encapsulated = undefined;
            return 1;
        }

        if (undefined) {
            if (!skip_sequence(d, 0)) return 0;
            continue;
        }

        if (value + len > d->n) return 0;

        switch (tag) {
        case 0x00280010: d->rows = rd16(d->b + value, d->be); break;
        case 0x00280011: d->cols = rd16(d->b + value, d->be); break;
        case 0x00280002: d->samples_per_pixel = rd16(d->b + value, d->be); break;
        case 0x00280100: d->bits_allocated = rd16(d->b + value, d->be); break;
        case 0x00280101: d->bits_stored = rd16(d->b + value, d->be); break;
        case 0x00280102: d->high_bit = rd16(d->b + value, d->be); break;
        case 0x00280103: d->pixel_representation = rd16(d->b + value, d->be); break;
        case 0x00280008: d->frames = (uint32_t)first_is(d->b + value, len); break;
        case 0x00280004: copy_trim(d->photometric, sizeof(d->photometric), d->b + value, len); break;
        case 0x00281050: d->wc = first_ds(d->b + value, len); d->has_wc = 1; break;
        case 0x00281051: d->ww = first_ds(d->b + value, len); d->has_ww = 1; break;
        case 0x00281052: d->rescale_intercept = first_ds(d->b + value, len); break;
        case 0x00281053: d->rescale_slope = first_ds(d->b + value, len); break;
        case 0x00280120:
            d->padding_value = d->pixel_representation
                ? (int32_t)(int16_t)rd16(d->b + value, d->be)
                : (int32_t)rd16(d->b + value, d->be);
            d->has_padding = 1;
            break;
        default:
            break;
        }

        d->p = value + len;
    }
    return 0;
}

static int load_file(const char *path, Dcm *d)
{
    memset(d, 0, sizeof(*d));
    d->rescale_slope = 1.0;

    FILE *f = fopen(path, "rb");
    if (!f) return 0;

    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    long sz = ftell(f);
    if (sz < 132) { fclose(f); return 0; }
    rewind(f);

    uint8_t *buf = malloc((size_t)sz);
    if (!buf) { fclose(f); return 0; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f); free(buf); return 0;
    }
    fclose(f);

    d->b = buf;
    d->n = (size_t)sz;
    d->p = 132;
    d->expl = 1;
    d->be = 0;

    if (memcmp(buf + 128, "DICM", 4) != 0) { free(buf); return 0; }

    /* 文件元信息组 0002：始终 Explicit VR Little Endian */
    while (d->p + 8 <= d->n) {
        size_t save = d->p;
        uint32_t tag, len;
        char vr[3];
        int undefined;
        if (!read_header(d, &tag, vr, &len, &undefined)) break;
        if (((tag >> 16) & 0xFFFFu) != 0x0002u) {
            d->p = save;
            break;
        }
        size_t value = d->p;
        if (value + len > d->n) { free(buf); return 0; }
        if (tag == 0x00020010u) {
            copy_trim(d->ts, sizeof(d->ts), d->b + value, len);
        }
        d->p = value + len;
    }

    int implicit = !strcmp(d->ts, "1.2.840.10008.1.2");
    int big_endian = !strcmp(d->ts, "1.2.840.10008.1.2.2");
    int deflated = !strcmp(d->ts, "1.2.840.10008.1.2.1.99");

    if (deflated) {
        d->unsupported = 1;
        return 1;
    }

    d->expl = !implicit;
    d->be = big_endian;
    parse_dataset(d);
    return 1;
}

static void print_image(const Dcm *d, const char *path)
{
    uint32_t frames = d->frames ? d->frames : 1;

    printf("%s\n", path);
    printf("  ts=%s rows=%u cols=%u ba=%u bs=%u hb=%u pr=%u spp=%u frames=%u photo=%s\n",
           d->ts, d->rows, d->cols, d->bits_allocated, d->bits_stored,
           d->high_bit, d->pixel_representation, d->samples_per_pixel,
           frames, d->photometric);

    if (d->has_wc && d->has_ww) {
        printf("  window=%.0f/%.0f", d->wc, d->ww);
    } else {
        printf("  window=none");
    }
    printf(" rescale=%.0f/%.0f", d->rescale_slope, d->rescale_intercept);
    if (d->has_padding) printf(" padding=%d", d->padding_value);
    printf("\n");

    size_t expected = (size_t)d->rows * d->cols * d->samples_per_pixel *
                      (d->bits_allocated / 8) * frames;

    printf("  pixel: offset=%zu length=%zu expected=%zu encapsulated=%d\n",
           d->pixel_offset, d->pixel_length, expected, d->pixel_encapsulated);

    if (d->pixel_encapsulated || d->unsupported) return;
    if (d->pixel_offset + d->pixel_length > d->n) return;
    if (d->bits_allocated != 16 || d->samples_per_pixel != 1) return;

    size_t count = (size_t)d->rows * d->cols * frames;
    const uint8_t *p = d->b + d->pixel_offset;
    uint16_t mn = 65535, mx = 0;
    unsigned long long sum = 0;

    for (size_t i = 0; i < count; ++i) {
        uint16_t v = rd16(p + i * 2, d->be);
        if (v < mn) mn = v;
        if (v > mx) mx = v;
        sum += v;
    }

    printf("  stats: min=%u max=%u mean=%.2f\n",
           mn, mx, count ? (double)sum / (double)count : 0.0);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s file.dcm...\n", argv[0]);
        return 2;
    }

    int failures = 0;
    for (int i = 1; i < argc; ++i) {
        Dcm d;
        if (!load_file(argv[i], &d)) {
            printf("FAIL %s\n", argv[i]);
            ++failures;
            continue;
        }
        if (d.unsupported) {
            printf("UNSUPPORTED %s (deflated)\n", argv[i]);
        } else {
            print_image(&d, argv[i]);
        }
        free((void *)d.b);
    }
    return failures ? 1 : 0;
}
