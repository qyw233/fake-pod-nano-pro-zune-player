#include "cover_png.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "miniz.h"
#else
#include <zlib.h>
#endif

namespace {

void *png_alloc(size_t bytes)
{
#ifdef ESP_PLATFORM
    return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return std::malloc(bytes);
#endif
}

void png_free(void *ptr)
{
#ifdef ESP_PLATFORM
    heap_caps_free(ptr);
#else
    std::free(ptr);
#endif
}

uint32_t read_be32(const uint8_t *p)
{
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

uint16_t read_be16(const uint8_t *p)
{
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint16_t pack_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return static_cast<uint16_t>(((static_cast<uint16_t>(r) & 0xF8U) << 8) |
                                 ((static_cast<uint16_t>(g) & 0xFCU) << 3) |
                                 (static_cast<uint16_t>(b) >> 3));
}

uint8_t paeth_predictor(uint8_t a, uint8_t b, uint8_t c)
{
    const int p = static_cast<int>(a) + static_cast<int>(b) - static_cast<int>(c);
    const int pa = p >= a ? p - a : a - p;
    const int pb = p >= b ? p - b : b - p;
    const int pc = p >= c ? p - c : c - p;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

void unfilter_row(uint8_t filter, uint8_t *curr, const uint8_t *prev, size_t row_bytes, size_t bpp)
{
    switch (filter) {
    case 0:
        break;
    case 1:
        for (size_t i = bpp; i < row_bytes; ++i) {
            curr[i] = static_cast<uint8_t>(curr[i] + curr[i - bpp]);
        }
        break;
    case 2:
        for (size_t i = 0; i < row_bytes; ++i) {
            curr[i] = static_cast<uint8_t>(curr[i] + prev[i]);
        }
        break;
    case 3:
        for (size_t i = 0; i < row_bytes; ++i) {
            const uint8_t a = i >= bpp ? curr[i - bpp] : 0U;
            const uint8_t b = prev[i];
            curr[i] = static_cast<uint8_t>(curr[i] + ((static_cast<unsigned>(a) + b) >> 1));
        }
        break;
    case 4:
        for (size_t i = 0; i < row_bytes; ++i) {
            const uint8_t a = i >= bpp ? curr[i - bpp] : 0U;
            const uint8_t b = prev[i];
            const uint8_t c = i >= bpp ? prev[i - bpp] : 0U;
            curr[i] = static_cast<uint8_t>(curr[i] + paeth_predictor(a, b, c));
        }
        break;
    default:
        break;
    }
}

struct PngInfo {
    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t bit_depth = 0;
    uint8_t color_type = 0;
    uint8_t interlace = 0;
    uint8_t channels = 0;
    size_t bpp_filter = 1;

    uint8_t palette[256 * 3] = {};
    uint16_t palette_entries = 0;
    uint8_t trns_alpha[256] = {};
    uint16_t trns_alpha_count = 0;
    bool has_trns_key = false;
    uint16_t trns_r = 0, trns_g = 0, trns_b = 0;
};

struct Rgb { uint8_t r, g, b; };

Rgb sample_pixel(const PngInfo &info, const uint8_t *row, uint32_t x)
{
    uint8_t r = 0, g = 0, b = 0, a = 255;

    if (info.color_type == 2U) {
        if (info.bit_depth == 8U) {
            const uint8_t *p = row + static_cast<size_t>(x) * 3U;
            r = p[0]; g = p[1]; b = p[2];
            if (info.has_trns_key && r == info.trns_r && g == info.trns_g && b == info.trns_b) a = 0;
        } else {
            const uint8_t *p = row + static_cast<size_t>(x) * 6U;
            const uint16_t r16 = read_be16(p);
            const uint16_t g16 = read_be16(p + 2);
            const uint16_t b16 = read_be16(p + 4);
            r = static_cast<uint8_t>(r16 >> 8);
            g = static_cast<uint8_t>(g16 >> 8);
            b = static_cast<uint8_t>(b16 >> 8);
            if (info.has_trns_key && r16 == info.trns_r && g16 == info.trns_g && b16 == info.trns_b) a = 0;
        }
    } else if (info.color_type == 6U) {
        if (info.bit_depth == 8U) {
            const uint8_t *p = row + static_cast<size_t>(x) * 4U;
            r = p[0]; g = p[1]; b = p[2]; a = p[3];
        } else {
            const uint8_t *p = row + static_cast<size_t>(x) * 8U;
            r = p[0]; g = p[2]; b = p[4]; a = p[6];
        }
    } else if (info.color_type == 3U) {
        uint8_t idx = 0;
        if (info.bit_depth == 8U) {
            idx = row[x];
        } else {
            const unsigned ppb = 8U / info.bit_depth;
            const unsigned shift = (ppb - 1U - (x % ppb)) * info.bit_depth;
            const unsigned mask = (1U << info.bit_depth) - 1U;
            idx = static_cast<uint8_t>((row[x / ppb] >> shift) & mask);
        }
        if (idx < info.palette_entries) {
            r = info.palette[idx * 3U + 0U];
            g = info.palette[idx * 3U + 1U];
            b = info.palette[idx * 3U + 2U];
        }
        if (idx < info.trns_alpha_count) {
            a = info.trns_alpha[idx];
        }
    } else if (info.color_type == 0U) {
        uint16_t v16 = 0;
        uint8_t v = 0;
        if (info.bit_depth == 8U) {
            v = row[x];
            v16 = v;
        } else if (info.bit_depth == 16U) {
            v16 = read_be16(row + static_cast<size_t>(x) * 2U);
            v = static_cast<uint8_t>(v16 >> 8);
        } else {
            const unsigned ppb = 8U / info.bit_depth;
            const unsigned shift = (ppb - 1U - (x % ppb)) * info.bit_depth;
            const unsigned mask = (1U << info.bit_depth) - 1U;
            const unsigned raw = (row[x / ppb] >> shift) & mask;
            v16 = static_cast<uint16_t>(raw);
            v = static_cast<uint8_t>((raw * 255U) / mask);
        }
        r = g = b = v;
        if (info.has_trns_key && v16 == info.trns_r) a = 0;
    } else if (info.color_type == 4U) {
        if (info.bit_depth == 8U) {
            const uint8_t *p = row + static_cast<size_t>(x) * 2U;
            r = g = b = p[0];
            a = p[1];
        } else {
            const uint8_t *p = row + static_cast<size_t>(x) * 4U;
            r = g = b = p[0];
            a = p[2];
        }
    }

    if (a != 255U) {
        r = static_cast<uint8_t>((static_cast<unsigned>(r) * a + 127U) / 255U);
        g = static_cast<uint8_t>((static_cast<unsigned>(g) * a + 127U) / 255U);
        b = static_cast<uint8_t>((static_cast<unsigned>(b) * a + 127U) / 255U);
    }
    return {r, g, b};
}

struct IdatCursor {
    const uint8_t *data = nullptr;
    size_t size = 0;
    size_t pos = 8;
    const uint8_t *cur_ptr = nullptr;
    size_t cur_rem = 0;
    bool finished = false;

    bool next_chunk()
    {
        cur_ptr = nullptr;
        cur_rem = 0;
        while (pos + 12U <= size) {
            const uint32_t len = read_be32(data + pos);
            const uint8_t *type = data + pos + 4U;
            if (len > size - pos - 12U) {
                finished = true;
                return false;
            }
            const size_t payload_off = pos + 8U;
            pos += 12U + static_cast<size_t>(len);
            if (std::memcmp(type, "IDAT", 4) == 0) {
                if (len == 0U) continue;
                cur_ptr = data + payload_off;
                cur_rem = len;
                return true;
            }
            if (std::memcmp(type, "IEND", 4) == 0) {
                finished = true;
                return false;
            }
        }
        finished = true;
        return false;
    }

    bool has_more_after_current() const
    {
        size_t scan = pos;
        while (scan + 12U <= size) {
            const uint32_t len = read_be32(data + scan);
            const uint8_t *type = data + scan + 4U;
            if (len > size - scan - 12U) return false;
            scan += 12U + static_cast<size_t>(len);
            if (std::memcmp(type, "IDAT", 4) == 0 && len > 0U) return true;
            if (std::memcmp(type, "IEND", 4) == 0) return false;
        }
        return false;
    }
};

struct RowConsumer {
    const PngInfo *info = nullptr;
    uint8_t *prev_row = nullptr;
    uint8_t *curr_row = nullptr;
    uint8_t *out_pixels = nullptr;
    cover_pixel_format_t format = COVER_RGB565;

    uint32_t out_side = 0;
    uint32_t crop_side = 0;
    uint32_t crop_left = 0;
    uint32_t crop_top = 0;
    uint32_t next_out_y = 0;

    // Interlace / scanline state
    int pass = 0;
    uint32_t pass_w = 0;
    uint32_t pass_h = 0;
    size_t pass_row_bytes = 0;
    uint32_t y = 0;
    bool have_filter = false;
    uint8_t filter = 0;
    size_t row_pos = 0;
    bool failed = false;
    bool done = false;

    static constexpr uint8_t kA7X0[7] = {0, 4, 0, 2, 0, 1, 0};
    static constexpr uint8_t kA7Y0[7] = {0, 0, 4, 0, 2, 0, 1};
    static constexpr uint8_t kA7DX[7] = {8, 8, 4, 4, 2, 2, 1};
    static constexpr uint8_t kA7DY[7] = {8, 8, 8, 4, 4, 2, 2};

    void setup_pass(int p)
    {
        pass = p;
        y = 0;
        have_filter = false;
        row_pos = 0;
        if (info->interlace == 0U) {
            if (p > 0) {
                done = true;
                return;
            }
            pass_w = info->width;
            pass_h = info->height;
        } else {
            while (pass < 7) {
                pass_w = info->width > kA7X0[pass]
                    ? (info->width - kA7X0[pass] + kA7DX[pass] - 1U) / kA7DX[pass] : 0U;
                pass_h = info->height > kA7Y0[pass]
                    ? (info->height - kA7Y0[pass] + kA7DY[pass] - 1U) / kA7DY[pass] : 0U;
                if (pass_w > 0U && pass_h > 0U) break;
                ++pass;
            }
            if (pass >= 7) {
                done = true;
                return;
            }
        }
        pass_row_bytes = (static_cast<size_t>(pass_w) * info->channels * info->bit_depth + 7U) / 8U;
        std::memset(prev_row, 0, pass_row_bytes);
    }

    void write_pixel(uint8_t *dst, uint32_t x) const
    {
        const Rgb rgb = sample_pixel(*info, curr_row, x);
        if (format == COVER_RGB888) {
            dst[0] = rgb.r;
            dst[1] = rgb.g;
            dst[2] = rgb.b;
        } else {
            const uint16_t packed = pack_rgb565(rgb.r, rgb.g, rgb.b);
            std::memcpy(dst, &packed, sizeof(packed));
        }
    }

    void finish_scanline()
    {
        if (filter > 4U) {
            failed = true;
            return;
        }
        unfilter_row(filter, curr_row, prev_row, pass_row_bytes, info->bpp_filter);

        if (info->interlace == 0U) {
            while (next_out_y < out_side) {
                const uint32_t target_y = crop_top + (next_out_y * crop_side) / out_side;
                if (target_y != y) break;
                uint8_t *dst = out_pixels + static_cast<size_t>(next_out_y) * out_side * format;
                for (uint32_t ox = 0; ox < out_side; ++ox) {
                    const uint32_t sx = crop_left + (ox * crop_side) / out_side;
                    write_pixel(dst + ox * format, sx);
                }
                ++next_out_y;
            }
        } else {
            // Adam7 visits every source pixel once. Store only samples in the final crop.
            const uint32_t sy = kA7Y0[pass] + y * kA7DY[pass];
            if (sy >= crop_top && sy < crop_top + crop_side) {
                const uint32_t oy = ((sy - crop_top) * out_side + crop_side - 1U) / crop_side;
                if (oy < out_side && crop_top + oy * crop_side / out_side == sy) {
                    uint8_t *dst = out_pixels + static_cast<size_t>(oy) * out_side * format;
                    const uint32_t start = kA7X0[pass], step = kA7DX[pass];
                    for (uint32_t ox = 0; ox < out_side; ++ox) {
                        const uint32_t sx = crop_left + ox * crop_side / out_side;
                        if (sx >= start && (sx - start) % step == 0U) {
                            write_pixel(dst + ox * format, (sx - start) / step);
                        }
                    }
                }
            }
        }

        std::memcpy(prev_row, curr_row, pass_row_bytes);
        ++y;
        have_filter = false;
        row_pos = 0;
        if (y >= pass_h) {
            setup_pass(pass + 1);
        }
    }

    void feed(const uint8_t *buf, size_t len)
    {
        size_t i = 0;
        while (i < len && !failed && !done) {
            if (!have_filter) {
                filter = buf[i++];
                have_filter = true;
                row_pos = 0;
                if (pass_row_bytes == 0U) finish_scanline();
                continue;
            }
            const size_t take = std::min(len - i, pass_row_bytes - row_pos);
            std::memcpy(curr_row + row_pos, buf + i, take);
            row_pos += take;
            i += take;
            if (row_pos == pass_row_bytes) {
                finish_scanline();
            }
        }
    }
};

bool inflate_idat(IdatCursor &idat, RowConsumer &consumer)
{
    if (!idat.next_chunk()) return false;

#ifdef ESP_PLATFORM
    auto *decomp = static_cast<tinfl_decompressor *>(png_alloc(sizeof(tinfl_decompressor)));
    auto *dict = static_cast<uint8_t *>(png_alloc(TINFL_LZ_DICT_SIZE));
    if (!decomp || !dict) {
        png_free(decomp);
        png_free(dict);
        return false;
    }
    tinfl_init(decomp);
    size_t dict_ofs = 0;
    bool ok = false;

    for (;;) {
        if (idat.cur_rem == 0U && !idat.finished) {
            idat.next_chunk();
        }
        static constexpr uint8_t kEmpty = 0;
        const uint8_t *in_ptr = idat.cur_ptr ? idat.cur_ptr : &kEmpty;
        size_t in_bytes = idat.cur_rem;
        size_t out_bytes = TINFL_LZ_DICT_SIZE - dict_ofs;
        const bool more_in = idat.has_more_after_current();
        const mz_uint32 flags = static_cast<mz_uint32>(TINFL_FLAG_PARSE_ZLIB_HEADER) |
                                (more_in ? static_cast<mz_uint32>(TINFL_FLAG_HAS_MORE_INPUT) : 0U);
        const tinfl_status st = tinfl_decompress(
            decomp, in_ptr, &in_bytes, dict, dict + dict_ofs, &out_bytes, flags);

        if (in_bytes > 0U) {
            idat.cur_ptr += in_bytes;
            idat.cur_rem -= in_bytes;
        }
        if (out_bytes > 0U) {
            consumer.feed(dict + dict_ofs, out_bytes);
            dict_ofs = (dict_ofs + out_bytes) & (TINFL_LZ_DICT_SIZE - 1U);
        }
        if (consumer.failed) break;
        if (st == TINFL_STATUS_DONE || consumer.done) {
            ok = !consumer.failed && (consumer.done || consumer.next_out_y >= consumer.out_side);
            break;
        }
        if (st < 0) break;
        if (st == TINFL_STATUS_NEEDS_MORE_INPUT && idat.cur_rem == 0U && !more_in) break;
    }

    png_free(dict);
    png_free(decomp);
    return ok;
#else
    z_stream zs = {};
    if (inflateInit(&zs) != Z_OK) return false;
    uint8_t out_buf[16384];
    bool ok = false;

    for (;;) {
        if (idat.cur_rem == 0U) {
            if (!idat.next_chunk()) break;
        }
        zs.next_in = const_cast<Bytef *>(idat.cur_ptr);
        zs.avail_in = static_cast<uInt>(idat.cur_rem);
        while (zs.avail_in > 0U && !consumer.failed && !consumer.done) {
            zs.next_out = out_buf;
            zs.avail_out = sizeof(out_buf);
            const int ret = inflate(&zs, Z_NO_FLUSH);
            const size_t produced = sizeof(out_buf) - zs.avail_out;
            if (produced > 0U) consumer.feed(out_buf, produced);
            if (ret == Z_STREAM_END) {
                ok = !consumer.failed && (consumer.done || consumer.next_out_y >= consumer.out_side);
                inflateEnd(&zs);
                return ok;
            }
            if (ret != Z_OK && ret != Z_BUF_ERROR) {
                inflateEnd(&zs);
                return false;
            }
        }
        idat.cur_ptr += idat.cur_rem - zs.avail_in;
        idat.cur_rem = zs.avail_in;
        if (consumer.failed || consumer.done) {
            ok = !consumer.failed && consumer.done;
            break;
        }
    }
    inflateEnd(&zs);
    return ok;
#endif
}

} // namespace

uint8_t *cover_decode_png(const uint8_t *data, size_t size, int limit,
                          cover_pixel_format_t format, uint16_t *out_side)
{
    if (out_side) *out_side = 0;
    if (!data || size < 33U || limit <= 0 ||
        (format != COVER_RGB565 && format != COVER_RGB888)) return nullptr;
    static constexpr uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (std::memcmp(data, kPngSig, 8) != 0) return nullptr;

    PngInfo info = {};
    bool have_ihdr = false;
    size_t pos = 8U;
    while (pos + 12U <= size) {
        const uint32_t len = read_be32(data + pos);
        const uint8_t *type = data + pos + 4U;
        if (len > size - pos - 12U) break;
        const uint8_t *payload = data + pos + 8U;
        pos += 12U + static_cast<size_t>(len);

        if (std::memcmp(type, "IHDR", 4) == 0) {
            if (len != 13U) return nullptr;
            info.width = read_be32(payload);
            info.height = read_be32(payload + 4);
            info.bit_depth = payload[8];
            info.color_type = payload[9];
            const uint8_t comp = payload[10];
            const uint8_t filt = payload[11];
            info.interlace = payload[12];
            if (info.width == 0U || info.height == 0U || info.width > 8192U || info.height > 8192U ||
                comp != 0U || filt != 0U || info.interlace > 1U) {
                return nullptr;
            }
            bool valid_combo = false;
            switch (info.color_type) {
            case 0:
                info.channels = 1;
                valid_combo = info.bit_depth == 1 || info.bit_depth == 2 || info.bit_depth == 4 ||
                              info.bit_depth == 8 || info.bit_depth == 16;
                break;
            case 2:
                info.channels = 3;
                valid_combo = info.bit_depth == 8 || info.bit_depth == 16;
                break;
            case 3:
                info.channels = 1;
                valid_combo = info.bit_depth == 1 || info.bit_depth == 2 || info.bit_depth == 4 || info.bit_depth == 8;
                break;
            case 4:
                info.channels = 2;
                valid_combo = info.bit_depth == 8 || info.bit_depth == 16;
                break;
            case 6:
                info.channels = 4;
                valid_combo = info.bit_depth == 8 || info.bit_depth == 16;
                break;
            default:
                break;
            }
            if (!valid_combo) return nullptr;
            info.bpp_filter = std::max<size_t>(1U, (static_cast<size_t>(info.channels) * info.bit_depth + 7U) / 8U);
            have_ihdr = true;
        } else if (std::memcmp(type, "PLTE", 4) == 0) {
            const uint32_t entries = std::min<uint32_t>(len / 3U, 256U);
            std::memcpy(info.palette, payload, static_cast<size_t>(entries) * 3U);
            info.palette_entries = static_cast<uint16_t>(entries);
        } else if (std::memcmp(type, "tRNS", 4) == 0) {
            if (info.color_type == 3U) {
                const uint32_t count = std::min<uint32_t>(len, 256U);
                std::memcpy(info.trns_alpha, payload, count);
                info.trns_alpha_count = static_cast<uint16_t>(count);
            } else if (info.color_type == 0U && len >= 2U) {
                info.has_trns_key = true;
                info.trns_r = read_be16(payload);
            } else if (info.color_type == 2U && len >= 6U) {
                info.has_trns_key = true;
                info.trns_r = read_be16(payload);
                info.trns_g = read_be16(payload + 2);
                info.trns_b = read_be16(payload + 4);
            }
        } else if (std::memcmp(type, "IDAT", 4) == 0 || std::memcmp(type, "IEND", 4) == 0) {
            break;
        }
    }

    if (!have_ihdr || (info.color_type == 3U && info.palette_entries == 0U)) return nullptr;

    const uint32_t crop_side = std::min(info.width, info.height);
    const uint32_t side = std::min<uint32_t>(crop_side, static_cast<uint32_t>(limit));
    if (side == 0U || side > UINT16_MAX) return nullptr;
    if (info.interlace == 1U && static_cast<uint64_t>(info.width) * info.height > 2048ULL * 2048ULL)
        return nullptr;

    const size_t max_row_bytes = (static_cast<size_t>(info.width) * info.channels * info.bit_depth + 7U) / 8U;
    auto *prev_row = static_cast<uint8_t *>(png_alloc(max_row_bytes));
    auto *curr_row = static_cast<uint8_t *>(png_alloc(max_row_bytes));
    auto *out_pixels = static_cast<uint8_t *>(png_alloc(static_cast<size_t>(side) * side * format));
    if (!prev_row || !curr_row || !out_pixels) {
        png_free(prev_row);
        png_free(curr_row);
        png_free(out_pixels);
        return nullptr;
    }

    RowConsumer consumer = {};
    consumer.info = &info;
    consumer.prev_row = prev_row;
    consumer.curr_row = curr_row;
    consumer.out_pixels = out_pixels;
    consumer.format = format;
    consumer.out_side = side;
    consumer.crop_side = crop_side;
    consumer.crop_left = (info.width - crop_side) / 2U;
    consumer.crop_top = (info.height - crop_side) / 2U;
    consumer.setup_pass(0);

    IdatCursor idat = {data, size, 8U, nullptr, 0U, false};
    const bool ok = inflate_idat(idat, consumer);

    png_free(curr_row);
    png_free(prev_row);
    if (!ok) {
        png_free(out_pixels);
        return nullptr;
    }
    if (out_side) *out_side = static_cast<uint16_t>(side);
    return out_pixels;
}
