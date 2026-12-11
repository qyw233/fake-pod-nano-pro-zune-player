#include "local_media.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

#include "esp_heap_caps.h"
#include "driver/jpeg_decode.h"
#if PLAYER_DEFAULT_PPA_COVER_SCALE
#include "driver/ppa.h"
#endif
#include "album_layout.h"
#include "esp_jpeg_dec.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "cover_png.h"
#include "display_accel.h"
#include "local_player.h"
#include "lyrics_parser.h"
#include "media_catalog_v2.h"
#include "media_groups_v2.h"
#include "sdcard.h"
#include "storage_io.h"

namespace {
constexpr char kTag[] = "sgl_media";
constexpr uint32_t kNoTrack = UINT32_MAX;
constexpr uint32_t kRemoteCoverFlag = 0x80000000U;
constexpr int kCoverSize = 460;
// A future playback artwork quality setting can select COVER_RGB565 here.
constexpr cover_pixel_format_t kPlaybackCoverFormat = COVER_RGB888;
constexpr int kTrackThumbSize = 64;
constexpr size_t kMaxCoverBytes = 4U * 1024U * 1024U;
constexpr size_t kMaxLyricBytes = 256U * 1024U;
constexpr size_t kReadChunk = 16384;

struct CoverRequest { uint32_t track; bool cover; bool lyrics; };
struct DirectoryRequest { uint32_t number; char path[LOCAL_PATH_LENGTH]; };
struct DirectoryCursor {
    uint32_t request = 0;
    DIR *entries = nullptr;

    void close() {
        if (!entries) return;
        StorageSdLockGuard lock;
        if (lock) closedir(entries);
        entries = nullptr;
    }
};
struct RemoteArt { uint32_t id; uint8_t *jpeg; size_t size; };
struct Cover {
    uint32_t track;
    uint16_t size;
    uint8_t *pixels;
    cover_pixel_format_t format = COVER_RGB565;
};
struct ThumbnailRequest {
    uint32_t key;
    uint32_t source_id;
    uint32_t album_id;
    uint32_t art_size;
    bool album;
};
struct ThumbnailResult {
    uint32_t key;
    uint32_t album_id;
    uint32_t art_size;
    uint16_t size;
    bool album;
    bool transient_fail;
    uint8_t *pixels;
};
struct ThumbSlot {
    uint32_t key = kNoTrack;
    uint32_t album_id = UINT32_MAX;
    uint32_t art_size = 0;
    uint32_t last_used = 0;
    uint16_t size = 0;
    uint8_t *pixels = nullptr;
};
constexpr unsigned kTrackThumbSlots = 24;
constexpr unsigned kAlbumThumbSlots = 12;
constexpr unsigned kThumbQueueDepth = 8;
ThumbSlot track_thumbs[kTrackThumbSlots];
ThumbSlot album_thumbs[kAlbumThumbSlots];
uint32_t thumb_inflight[kThumbQueueDepth];
unsigned thumb_inflight_count;
uint32_t thumb_lru_clock;
uint32_t thumbnail_revision;
QueueHandle_t thumbnail_requests;
QueueHandle_t thumbnail_results;
struct AlbumDetailRequest { int album; uint32_t generation; };
QueueHandle_t album_detail_requests;
QueueHandle_t album_detail_results;
bool album_detail_pending;

QueueHandle_t artwork_requests;
QueueHandle_t directory_requests;
QueueHandle_t directory_results;
QueueHandle_t cover_results;
QueueHandle_t lyrics_results;
QueueHandle_t remote_requests;
QueueHandle_t remote_results;
TaskHandle_t worker;
CoverRequest requested = {kNoTrack, false, false};
Cover current_cover = {kNoTrack, 0, nullptr};
Cover remote_cover = {kNoTrack, 0, nullptr};
std::atomic<uint32_t> decoded_remote_cover{kNoTrack};
std::atomic<bool> artwork_suspended{false};
#if PLAYER_DEFAULT_PPA_COVER_SCALE
ppa_client_handle_t cover_scaler;
#endif
jpeg_decoder_handle_t hw_jpeg;
bool hw_jpeg_unavailable;
ParsedLyrics *current_lyrics;

void *psram(size_t size) { return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

void free_lyrics_box(ParsedLyrics *lyrics)
{
    if (lyrics == nullptr) return;
    lyrics_parsed_free(lyrics);
    heap_caps_free(lyrics);
}

Cover crop_cover_soft(uint32_t track, const uint8_t *pixels, unsigned stride_w,
                      unsigned vis_w, unsigned vis_h, unsigned width, cover_pixel_format_t format)
{
    Cover none = {track, 0, nullptr};
    const unsigned side = std::min(vis_w, vis_h);
    if (!side || !width || stride_w < vis_w) return none;
    auto *square = static_cast<uint8_t *>(psram(static_cast<size_t>(width) * width * format));
    if (!square) return none;
    const unsigned left = (vis_w - side) / 2U;
    const unsigned top = (vis_h - side) / 2U;
    for (unsigned y = 0; y < width; ++y) {
        const auto *row = pixels + (static_cast<size_t>(top + y * side / width) * stride_w + left) * format;
        auto *dst = square + static_cast<size_t>(y) * width * format;
        if (side == width) {
            std::memcpy(dst, row, width * format);
        } else if (format == COVER_RGB888) {
            for (unsigned x = 0; x < width; ++x) {
                std::memcpy(dst + x * 3, row + (x * side / width) * 3, 3);
            }
        } else {
            const auto *src565 = reinterpret_cast<const uint16_t *>(row);
            auto *dst565 = reinterpret_cast<uint16_t *>(dst);
            for (unsigned x = 0; x < width; ++x) {
                dst565[x] = src565[x * side / width];
            }
        }
    }
    return {track, static_cast<uint16_t>(width), square, format};
}

#if PLAYER_DEFAULT_PPA_COVER_SCALE
Cover ppa_crop(uint32_t track, const uint8_t *pixels, unsigned pic_w, unsigned pic_h,
               unsigned left, unsigned top, unsigned crop, unsigned steps, cover_pixel_format_t format)
{
    Cover none = {track, 0, nullptr};
    const unsigned output = crop * steps / 16U;
    if (!output || steps >= 256U || left + crop > pic_w || top + crop > pic_h) return none;
    const size_t bytes = (static_cast<size_t>(output) * output * format + 127U) & ~size_t(127);
    if (!cover_scaler) {
        ppa_client_config_t config = {};
        config.oper_type = PPA_OPERATION_SRM;
        if (ppa_register_client(&config, &cover_scaler) != ESP_OK) return none;
    }
    auto *dest = static_cast<uint8_t *>(heap_caps_aligned_alloc(128, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!dest) return none;
    ppa_srm_oper_config_t work = {};
    work.in.buffer = pixels;
    work.in.pic_w = pic_w;
    work.in.pic_h = pic_h;
    work.in.block_w = work.in.block_h = crop;
    work.in.block_offset_x = left;
    work.in.block_offset_y = top;
    work.in.srm_cm = format == COVER_RGB888 ? PPA_SRM_COLOR_MODE_RGB888 : PPA_SRM_COLOR_MODE_RGB565;
    work.out.buffer = dest;
    work.out.buffer_size = bytes;
    work.out.pic_w = work.out.pic_h = output;
    work.out.srm_cm = work.in.srm_cm;
    work.scale_x = work.scale_y = steps / 16.0f;
    work.mode = PPA_TRANS_MODE_BLOCKING;
    if (ppa_do_scale_rotate_mirror(cover_scaler, &work) == ESP_OK) {
        return {track, static_cast<uint16_t>(output), dest, format};
    }
    heap_caps_free(dest);
    return none;
}

struct ScalePlan { unsigned crop, steps; };

ScalePlan cover_scale_plan(unsigned side, unsigned target)
{
    if (!side || !target) return {};
    const unsigned steps = (target * 16U + side - 1U) / side;
    const unsigned crop = (target * 16U + steps - 1U) / steps;
    if (steps >= 256U || crop > side) return {};
    // Preserve the square composition when quantized ratios would trim too much.
    const unsigned scaled_side = side * steps / 16U;
    if ((scaled_side - target) * 100U > scaled_side * 5U) return {};
    return {crop, steps};
}

Cover resize_cover_ppa(uint32_t track, const uint8_t *pixels, unsigned stride, unsigned width,
                       unsigned height, unsigned target, cover_pixel_format_t format)
{
    const unsigned side = std::min(width, height);
    const ScalePlan direct = cover_scale_plan(side, target);
    Cover result = {track, 0, nullptr};
    if (direct.steps) {
        result = ppa_crop(track, pixels, stride, height, (width - direct.crop) / 2U,
                          (height - direct.crop) / 2U, direct.crop, direct.steps, format);
    } else if (side > target) {
        // Two shrinking passes can approximate a finer ratio. Bound the
        // intermediate allocation and use the smallest suitable picture.
        for (unsigned steps = (target * 16U + side - 1U) / side; steps < 16U; ++steps) {
            const unsigned intermediate = side * steps / 16U;
            if (intermediate > target + target / 2U) break;
            const ScalePlan second = cover_scale_plan(intermediate, target);
            if (intermediate < target || !second.steps) continue;
            Cover first = ppa_crop(track, pixels, stride, height, (width - side) / 2U,
                                   (height - side) / 2U, side, steps, format);
            if (!first.pixels) break;
            const unsigned offset = (first.size - second.crop) / 2U;
            result = ppa_crop(track, first.pixels, first.size, first.size, offset, offset,
                              second.crop, second.steps, format);
            heap_caps_free(first.pixels);
            break;
        }
    }
    if (result.pixels && result.size != target) {
        const unsigned offset = (result.size - target) / 2U;
        const size_t row = static_cast<size_t>(target) * format;
        for (unsigned y = 0; y < target; ++y) {
            const auto *src = result.pixels + (static_cast<size_t>(y + offset) * result.size + offset) * format;
            std::memmove(result.pixels + y * row, src, row);
        }
        result.size = static_cast<uint16_t>(target);
    }
    return result;
}
#endif

Cover resize_cover(uint32_t track, const uint8_t *pixels, unsigned stride,
                   unsigned width, unsigned height, unsigned limit, cover_pixel_format_t format)
{
    const unsigned side = std::min(width, height);
    if (!side || stride < width) return {track, 0, nullptr};
    const unsigned target = limit == kCoverSize ? limit : std::min(limit, side);
#if PLAYER_DEFAULT_PPA_COVER_SCALE
    if (side != target && display_option(DISPLAY_PPA_COVER_SCALE)) {
        Cover accelerated = resize_cover_ppa(track, pixels, stride, width, height, target, format);
        if (accelerated.pixels) return accelerated;
    }
#endif
    return crop_cover_soft(track, pixels, stride, width, height, target, format);
}

uint8_t *read_file(const char *path, uint64_t offset, size_t size, bool terminate, bool *io_busy = nullptr)
{
    if (!path || !size || offset > LONG_MAX) return nullptr;
    auto *result = static_cast<uint8_t *>(psram(size + (terminate ? 1 : 0)));
    if (!result) return nullptr;
    FILE *file = nullptr;
    {
        StorageSdLockGuard lock(pdMS_TO_TICKS(250));
        if (!lock) {
            if (io_busy) *io_busy = true;
            heap_caps_free(result);
            return nullptr;
        }
        file = fopen(path, "rb");
        if (file && offset && fseek(file, static_cast<long>(offset), SEEK_SET) != 0) {
            fclose(file);
            file = nullptr;
        }
    }
    size_t used = 0;
    if (file) {
        while (used < size) {
            const size_t chunk = std::min(kReadChunk, size - used);
            {
                StorageSdLockGuard lock(pdMS_TO_TICKS(250));
                if (!lock) {
                    if (io_busy) *io_busy = true;
                    break;
                }
                if (fread(result + used, 1, chunk, file) != chunk) break;
            }
            used += chunk;
        }
        StorageSdLockGuard lock;
        fclose(file);
    }
    if (used != size) {
        heap_caps_free(result);
        return nullptr;
    }
    if (terminate) result[size] = 0;
    return result;
}

bool jpeg_parse_sof_dims(const uint8_t *data, size_t size, int *out_w, int *out_h, bool *out_baseline = nullptr)
{
    if (out_baseline) *out_baseline = false;
    if (!data || size < 4U || data[0] != 0xFFU || data[1] != 0xD8U) return false;
    size_t i = 2U;
    while (i + 4U <= size) {
        if (data[i] != 0xFFU) {
            ++i;
            continue;
        }
        while (i < size && data[i] == 0xFFU) ++i;
        if (i >= size) break;
        const uint8_t m = data[i++];
        if (m == 0xD8U || m == 0xD9U || m == 0x01U || (m >= 0xD0U && m <= 0xD7U)) continue;
        if (m == 0xDAU || i + 2U > size) break;
        const size_t seg = (static_cast<size_t>(data[i]) << 8) | data[i + 1U];
        if (seg < 2U || i + seg > size) break;
        const bool is_sof = (m >= 0xC0U && m <= 0xCFU) && m != 0xC4U && m != 0xC8U && m != 0xCCU;
        if (is_sof && seg >= 7U) {
            const int h = (static_cast<int>(data[i + 3U]) << 8) | data[i + 4U];
            const int w = (static_cast<int>(data[i + 5U]) << 8) | data[i + 6U];
            if (w > 0 && h > 0) {
                if (out_w) *out_w = w;
                if (out_h) *out_h = h;
                if (out_baseline) *out_baseline = (m == 0xC0U);
                return true;
            }
        }
        i += seg;
    }
    return false;
}

Cover decode_jpeg_hw(uint32_t track, uint8_t *compressed, size_t size, int limit,
                     cover_pixel_format_t format)
{
    Cover result = {track, 0, nullptr};
    if (hw_jpeg_unavailable || !compressed || size < 16U) return result;

    jpeg_decode_picture_info_t jinfo = {};
    if (jpeg_decoder_get_info(compressed, static_cast<uint32_t>(size), &jinfo) != ESP_OK ||
        jinfo.width == 0U || jinfo.height == 0U ||
        jinfo.sample_method == JPEG_DOWN_SAMPLING_GRAY) {
        return result;
    }

    const unsigned mcux = (jinfo.sample_method == JPEG_DOWN_SAMPLING_YUV420 ||
                           jinfo.sample_method == JPEG_DOWN_SAMPLING_YUV422) ? 16U : 8U;
    const unsigned mcuy = (jinfo.sample_method == JPEG_DOWN_SAMPLING_YUV420) ? 16U : 8U;
    const unsigned pad_w = (jinfo.width + mcux - 1U) & ~(mcux - 1U);
    const unsigned pad_h = (jinfo.height + mcuy - 1U) & ~(mcuy - 1U);
    const uint64_t out_bytes_u64 = static_cast<uint64_t>(pad_w) * pad_h * format;
    // Keep HW JPEG temporary full-res output <= 4 MB for the PSRAM budget;
    // larger images fall back cleanly to software 1/8-scaled decoding.
    if (out_bytes_u64 == 0ULL || out_bytes_u64 > 4ULL * 1024ULL * 1024ULL) {
        return result;
    }

    if (!hw_jpeg) {
        jpeg_decode_engine_cfg_t eng_cfg = {};
        eng_cfg.intr_priority = 0;
        eng_cfg.timeout_ms = 200;
        if (jpeg_new_decoder_engine(&eng_cfg, &hw_jpeg) != ESP_OK) {
            hw_jpeg_unavailable = true;
            return result;
        }
    }

    const jpeg_decode_memory_alloc_cfg_t out_mem_cfg = {
        .buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER,
    };
    size_t alloc_sz = 0;
    auto *outbuf = static_cast<uint8_t *>(
        jpeg_alloc_decoder_mem(static_cast<size_t>(out_bytes_u64), &out_mem_cfg, &alloc_sz));
    if (!outbuf) return result;

    jpeg_decode_cfg_t dcfg = {};
    const bool rgb888 = format == COVER_RGB888;
    dcfg.output_format = rgb888 ? JPEG_DECODE_OUT_FORMAT_RGB888 : JPEG_DECODE_OUT_FORMAT_RGB565;
    dcfg.rgb_order = rgb888 ? JPEG_DEC_RGB_ELEMENT_ORDER_RGB : JPEG_DEC_RGB_ELEMENT_ORDER_BGR;
    dcfg.conv_std = JPEG_YUV_RGB_CONV_STD_BT601;
    uint32_t actual_sz = 0;
    const esp_err_t ret = jpeg_decoder_process(
        hw_jpeg, &dcfg, compressed, static_cast<uint32_t>(size),
        outbuf, static_cast<uint32_t>(alloc_sz), &actual_sz);
    if (ret == ESP_OK && actual_sz == static_cast<uint32_t>(out_bytes_u64)) {
        result = resize_cover(track, outbuf, pad_w, jinfo.width, jinfo.height, limit, format);
    }
    heap_caps_free(outbuf);
    return result;
}

Cover decode_jpeg_once(uint32_t track, uint8_t *compressed, size_t size, int limit,
                       int scale_w, int scale_h, int max_decoded_bytes, cover_pixel_format_t format)
{
    Cover result = {track, 0, nullptr};
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = format == COVER_RGB888 ? JPEG_PIXEL_FORMAT_RGB888 : JPEG_PIXEL_FORMAT_RGB565_LE;
    if (scale_w > 0 && scale_h > 0) {
        cfg.scale.width = static_cast<uint16_t>(scale_w);
        cfg.scale.height = static_cast<uint16_t>(scale_h);
    }
    jpeg_dec_handle_t decoder = nullptr;
    jpeg_dec_io_t io = {};
    jpeg_dec_header_info_t info = {};
    int decoded_size = 0;
    io.inbuf = compressed;
    io.inbuf_len = static_cast<int>(size);
    if (jpeg_dec_open(&cfg, &decoder) != JPEG_ERR_OK) return result;
    if (jpeg_dec_parse_header(decoder, &io, &info) == JPEG_ERR_OK && info.width > 0 && info.height > 0 &&
        jpeg_dec_get_outbuf_len(decoder, &decoded_size) == JPEG_ERR_OK &&
        decoded_size > 0 && decoded_size <= max_decoded_bytes) {
        const auto buffer_size = (static_cast<size_t>(decoded_size) + 63) & ~size_t(63);
        io.outbuf = static_cast<uint8_t *>(heap_caps_aligned_alloc(64, buffer_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (io.outbuf && jpeg_dec_process(decoder, &io) == JPEG_ERR_OK) {
            const unsigned out_w = static_cast<unsigned>((scale_w > 0 && scale_h > 0) ? scale_w : info.width);
            const unsigned out_h = static_cast<unsigned>((scale_w > 0 && scale_h > 0) ? scale_h : info.height);
            const size_t packed_size = static_cast<size_t>(out_w) * out_h * format;
            if (static_cast<size_t>(decoded_size) >= packed_size) {
                result = resize_cover(track, io.outbuf, out_w, out_w, out_h, limit, format);
            }
        }
        heap_caps_free(io.outbuf);
    }
    jpeg_dec_close(decoder);
    return result;
}

Cover decode_jpeg(uint32_t track, uint8_t *compressed, size_t size, int limit,
                  cover_pixel_format_t format)
{
    int src_w = 0, src_h = 0;
    bool is_baseline = false;
    const bool have_sof = jpeg_parse_sof_dims(compressed, size, &src_w, &src_h, &is_baseline);
    if (have_sof && is_baseline) {
        Cover hw = decode_jpeg_hw(track, compressed, size, limit, format);
        if (hw.pixels) return hw;
    }
    if (have_sof) {
        const int min_dim = std::min(src_w, src_h);
        const bool is_thumb = limit <= ALBUM_GRID_SIDE;
        const bool need_scale = is_thumb
            ? (min_dim > limit + 16)
            : (min_dim > limit && (static_cast<int64_t>(src_w) * src_h * format > 4LL * 1024 * 1024 ||
                                  min_dim >= limit * 2));
        if (need_scale) {
            const int max_sw = src_w & ~7;
            const int max_sh = src_h & ~7;
            const int min_sw = ((src_w + 7) / 8 + 7) & ~7;
            const int min_sh = ((src_h + 7) / 8 + 7) & ~7;
            if (min_sw > 0 && min_sh > 0 && min_sw <= max_sw && min_sh <= max_sh) {
                int sw = ((static_cast<int64_t>(src_w) * limit) / min_dim + 7) & ~7;
                int sh = ((static_cast<int64_t>(src_h) * limit) / min_dim + 7) & ~7;
                sw = std::clamp(sw, min_sw, max_sw);
                sh = std::clamp(sh, min_sh, max_sh);
                if (sw < src_w && sh < src_h) {
                    Cover scaled = decode_jpeg_once(track, compressed, size, limit, sw, sh,
                                                    8 * 1024 * 1024, format);
                    if (scaled.pixels) return scaled;
                }
            }
        }
    }
    // Fallback full decode (kept within 16 MB PSRAM budget; larger JPEGs use scaled decode above).
    return decode_jpeg_once(track, compressed, size, limit, 0, 0, 10 * 1024 * 1024, format);
}

Cover complete_png_cover(Cover cover)
{
    if (!cover.pixels || cover.size >= kCoverSize) return cover;
    Cover result = resize_cover(cover.track, cover.pixels, cover.size, cover.size, cover.size,
                                kCoverSize, cover.format);
    if (!result.pixels) return cover;
    heap_caps_free(cover.pixels);
    return result;
}

Cover decode_image(uint32_t track, uint8_t *compressed, size_t size, int limit,
                   cover_pixel_format_t format)
{
    if (!compressed || size < 4U) return {track, 0, nullptr};
    static constexpr uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (size >= 8U && std::memcmp(compressed, kPngSig, 8) == 0) {
        uint16_t side = 0;
        uint8_t *pixels = cover_decode_png(compressed, size, limit, format, &side);
        if (pixels && side > 0U) {
            const Cover cover = {track, side, pixels, format};
            return limit == kCoverSize ? complete_png_cover(cover) : cover;
        }
        heap_caps_free(pixels);
        return {track, 0, nullptr};
    }
    if (compressed[0] == 0xFFU && compressed[1] == 0xD8U) {
        return decode_jpeg(track, compressed, size, limit, format);
    }
    return {track, 0, nullptr};
}

struct FoundArt {
    uint64_t offset = 0;
    uint32_t size = 0;
    uint8_t pic_type = 0;
    bool unsync = false;
};

bool try_scan_embedded_artwork(const char *audio_path, FoundArt *out, bool *io_busy)
{
    if (!audio_path || !audio_path[0] || !out) return false;
    *out = {};

    FILE *file = nullptr;
    uint64_t file_size = 0;
    {
        StorageSdLockGuard lock(pdMS_TO_TICKS(250));
        if (!lock) {
            if (io_busy) *io_busy = true;
            return false;
        }
        file = fopen(audio_path, "rb");
        if (!file) return false;
        if (fseek(file, 0, SEEK_END) == 0) {
            const long end = ftell(file);
            if (end > 0) file_size = static_cast<uint64_t>(end);
            fseek(file, 0, SEEK_SET);
        }
    }

    auto read_at = [&](uint64_t off, void *dst, size_t len) -> bool {
        if (off > LONG_MAX || off + len > file_size) return false;
        StorageSdLockGuard lock(pdMS_TO_TICKS(250));
        if (!lock) {
            if (io_busy) *io_busy = true;
            return false;
        }
        return fseek(file, static_cast<long>(off), SEEK_SET) == 0 &&
               fread(dst, 1, len, file) == len;
    };

    auto be24 = [](const uint8_t *p) -> uint32_t {
        return (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | p[2];
    };
    auto be32 = [](const uint8_t *p) -> uint32_t {
        return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
               (static_cast<uint32_t>(p[2]) << 8) | p[3];
    };
    auto ss28 = [](const uint8_t *p) -> uint32_t {
        return ((static_cast<uint32_t>(p[0]) & 0x7FU) << 21) |
               ((static_cast<uint32_t>(p[1]) & 0x7FU) << 14) |
               ((static_cast<uint32_t>(p[2]) & 0x7FU) << 7) |
               (static_cast<uint32_t>(p[3]) & 0x7FU);
    };

    FoundArt best = {};
    auto consider = [&](uint64_t off, uint32_t sz, uint8_t ptype, bool unsync) {
        if (sz == 0U || sz > kMaxCoverBytes || off + sz > file_size) return;
        if (best.size == 0U || (best.pic_type != 3U && ptype == 3U)) {
            best = {off, sz, ptype, unsync};
        }
    };

    uint8_t head[10] = {};
    uint64_t flac_off = 0;
    bool check_flac = false;
    if (file_size >= 10 && read_at(0, head, 10)) {
        if (std::memcmp(head, "ID3", 3) == 0 && ((head[6] | head[7] | head[8] | head[9]) & 0x80U) == 0U) {
            const uint8_t ver = head[3];
            const uint8_t flags = head[5];
            const uint32_t tag_sz = ss28(head + 6);
            const uint64_t tag_end = 10ULL + tag_sz;
            flac_off = tag_end + ((flags & 0x10U) != 0U ? 10ULL : 0ULL);
            check_flac = true;
            const bool tag_unsync = (flags & 0x80U) != 0U;
            if (ver >= 2U && ver <= 4U && tag_end <= file_size && !(tag_unsync && ver < 4U)) {
                uint64_t cur = 10ULL;
                if (ver >= 3U && (flags & 0x40U) != 0U && cur + 4ULL <= tag_end) {
                    uint8_t ext[4] = {};
                    if (read_at(cur, ext, 4)) {
                        const uint32_t esz = ver == 4U ? ss28(ext) : be32(ext);
                        cur += ver == 4U ? esz : static_cast<uint64_t>(esz) + 4ULL;
                    }
                }
                const size_t fhdr_sz = ver == 2U ? 6U : 10U;
                const size_t id_len = ver == 2U ? 3U : 4U;
                for (unsigned f = 0; f < 256U && cur + fhdr_sz <= tag_end; ++f) {
                    uint8_t fh[10] = {};
                    if (!read_at(cur, fh, fhdr_sz) || fh[0] == 0U) break;
                    uint32_t fsz = 0;
                    bool funsync = tag_unsync;
                    bool bad = false;
                    if (ver == 2U) {
                        fsz = be24(fh + 3);
                    } else if (ver == 3U) {
                        fsz = be32(fh + 4);
                        bad = (fh[9] & (0x80U | 0x40U | 0x20U)) != 0U;
                    } else {
                        if ((fh[4] | fh[5] | fh[6] | fh[7]) & 0x80U) break;
                        fsz = ss28(fh + 4);
                        bad = (fh[9] & (0x40U | 0x08U | 0x04U | 0x01U)) != 0U;
                        funsync = funsync || (fh[9] & 0x02U) != 0U;
                    }
                    const uint64_t poff = cur + fhdr_sz;
                    if (fsz == 0U || poff + fsz > tag_end) break;
                    char fid[5] = {};
                    std::memcpy(fid, fh, id_len);
                    if (!bad && (std::strcmp(fid, "APIC") == 0 || std::strcmp(fid, "PIC") == 0) && fsz >= 8U) {
                        uint8_t hdr[256] = {};
                        const size_t hlen = std::min<size_t>(fsz, sizeof(hdr));
                        if (read_at(poff, hdr, hlen)) {
                            const uint8_t enc = hdr[0];
                            size_t c = 1U;
                            if (ver == 2U) {
                                c += 3U;
                            } else {
                                while (c < hlen && hdr[c] != 0U) ++c;
                                if (c < hlen) ++c;
                            }
                            if (c < hlen) {
                                const uint8_t ptype = hdr[c++];
                                if (enc == 0U || enc == 3U) {
                                    while (c < hlen && hdr[c] != 0U) ++c;
                                    if (c < hlen) ++c;
                                } else {
                                    while (c + 1U < hlen && !(hdr[c] == 0U && hdr[c + 1U] == 0U)) c += 2U;
                                    if (c + 1U < hlen) c += 2U;
                                }
                                if (c < fsz) {
                                    consider(poff + c, fsz - static_cast<uint32_t>(c), ptype, funsync);
                                }
                            }
                        }
                    }
                    cur = poff + fsz;
                }
            }
        } else if (std::memcmp(head, "fLaC", 4) == 0) {
            flac_off = 0;
            check_flac = true;
        }
    }

    if (check_flac && best.size == 0U && flac_off + 8ULL <= file_size) {
        uint8_t sig[4] = {};
        if (read_at(flac_off, sig, 4) && std::memcmp(sig, "fLaC", 4) == 0) {
            uint64_t pos = flac_off + 4ULL;
            bool last = false;
            for (unsigned blk = 0; !last && blk < 64U && pos + 4ULL <= file_size; ++blk) {
                uint8_t bh[4] = {};
                if (!read_at(pos, bh, 4)) break;
                last = (bh[0] & 0x80U) != 0U;
                const uint8_t btype = bh[0] & 0x7FU;
                const uint32_t blen = be24(bh + 1);
                const uint64_t bstart = pos + 4ULL;
                const uint64_t bend = bstart + blen;
                if (bend > file_size) break;
                if (btype == 6U && blen >= 32U) {
                    uint8_t u32[4] = {};
                    uint64_t p = bstart;
                    if (read_at(p, u32, 4)) {
                        const uint32_t ptype = be32(u32);
                        p += 4ULL;
                        if (p + 4ULL <= bend && read_at(p, u32, 4)) {
                            p += 4ULL + be32(u32);
                            if (p + 4ULL <= bend && read_at(p, u32, 4)) {
                                p += 4ULL + be32(u32) + 16ULL;
                                if (p + 4ULL <= bend && read_at(p, u32, 4)) {
                                    const uint32_t isz = be32(u32);
                                    p += 4ULL;
                                    if (p + isz <= bend) {
                                        consider(p, isz, static_cast<uint8_t>(std::min<uint32_t>(ptype, 255U)), false);
                                    }
                                }
                            }
                        }
                    }
                }
                pos = bend;
            }
        }
    }

    {
        StorageSdLockGuard lock;
        fclose(file);
    }

    if (best.size == 0U) return false;
    *out = best;
    return true;
}

Cover read_cover(uint32_t track, int limit, bool *io_busy, cover_pixel_format_t format = COVER_RGB565)
{
    Cover result = {track, 0, nullptr};
    MediaArtworkViewV2 artwork;
    MediaTrackViewV2 view;
    const bool have_track = media_catalog_v2_get_track_view(track, &view);
    const bool have_art = have_track && media_catalog_v2_get_artwork_view(track, &artwork) && artwork.ref;

    if (have_art) {
        const auto &ref = *artwork.ref;
        const bool supported_fmt = ref.format == MediaArtworkFormatV2::Jpeg ||
                                   ref.format == MediaArtworkFormatV2::Png;
        if (supported_fmt && ref.source != MediaArtworkSourceV2::OpusPicture &&
            ref.data_size > 0U && ref.data_size <= kMaxCoverBytes) {
            const bool external = ref.source == MediaArtworkSourceV2::ExternalFile;
            auto *bytes = read_file(external ? artwork.external_path : view.path,
                                    external ? 0 : ref.data_offset, ref.data_size, false, io_busy);
            if (bytes) {
                size_t size = ref.data_size;
                if (ref.flags & MEDIA_ARTWORK_REF_NEEDS_ID3_UNSYNC_V2) {
                    size = 0;
                    for (uint32_t i = 0; i < ref.data_size; ++i) {
                        const uint8_t byte = bytes[i];
                        bytes[size++] = byte;
                        if (byte == 0xFF && i + 1 < ref.data_size && bytes[i + 1] == 0) ++i;
                    }
                }
                result = decode_image(track, bytes, size, limit, format);
                heap_caps_free(bytes);
                if (result.pixels) return result;
            } else if (io_busy && *io_busy) {
                return result;
            }
        }
    }

    // Fallback: scan audio file header directly for embedded APIC / FLAC PICTURE (supports JPEG & PNG
    // up to 4 MB, even if cached catalog omitted artwork_ref or capped size at 2 MB).
    if (have_track && view.path) {
        FoundArt found = {};
        if (try_scan_embedded_artwork(view.path, &found, io_busy)) {
            auto *bytes = read_file(view.path, found.offset, found.size, false, io_busy);
            if (bytes) {
                size_t size = found.size;
                if (found.unsync) {
                    size = 0;
                    for (uint32_t i = 0; i < found.size; ++i) {
                        const uint8_t byte = bytes[i];
                        bytes[size++] = byte;
                        if (byte == 0xFF && i + 1 < found.size && bytes[i + 1] == 0) ++i;
                    }
                }
                result = decode_image(track, bytes, size, limit, format);
                heap_caps_free(bytes);
            }
        }
    }
    return result;
}

Cover read_thumbnail_cover(uint32_t track, int side, bool *io_busy)
{
    Cover cover = read_cover(track, side, io_busy);
    if (!cover.pixels && *io_busy && !artwork_suspended.load()) {
        vTaskDelay(pdMS_TO_TICKS(30));
        *io_busy = false;
        cover = read_cover(track, side, io_busy);
    }
    return cover;
}

Cover read_album_thumbnail(uint32_t id, int side, bool *io_busy)
{
    MediaAlbumGroupViewV2 album;
    if (!media_groups_v2_get_album(id, &album)) return {id, 0, nullptr};
    uint32_t indexed = kNoTrack;
    for (unsigned i = 0; i < album.track_count; ++i) {
        MediaArtworkViewV2 art;
        if (media_catalog_v2_get_artwork_view(album.track_indices[i], &art) &&
            art.ref && art.ref->data_size > 0U && art.ref->data_size <= kMaxCoverBytes) {
            indexed = album.track_indices[i];
            break;
        }
    }
    if (indexed != kNoTrack) {
        Cover cover = read_thumbnail_cover(indexed, side, io_busy);
        if (cover.pixels || *io_busy) return cover;
    }
    const unsigned probes = std::min<unsigned>(album.track_count, 3U);
    for (unsigned i = 0; i < probes && !artwork_suspended.load(); ++i) {
        const uint32_t track = album.track_indices[i];
        if (track == indexed) continue;
        Cover cover = read_thumbnail_cover(track, side, io_busy);
        if (cover.pixels || *io_busy) return cover;
    }
    return {id, 0, nullptr};
}

void process_album_detail(bool load)
{
    AlbumDetailRequest request;
    if (!album_detail_requests || !album_detail_results ||
        xQueueReceive(album_detail_requests, &request, 0) != pdTRUE) return;
    bool io_busy = false;
    Cover cover = load ? read_album_thumbnail(static_cast<uint32_t>(request.album), ALBUM_GRID_SIDE, &io_busy)
                       : Cover{kNoTrack, 0, nullptr};
    if (cover.size != ALBUM_GRID_SIDE || artwork_suspended.load()) {
        heap_caps_free(cover.pixels);
        cover.pixels = nullptr;
    }
    const local_album_detail_t result = {request.album, request.generation, cover.pixels};
    // The UI consumes the singleton result before submitting the next request.
    if (xQueueSend(album_detail_results, &result, 0) != pdTRUE) heap_caps_free(result.pixels);
}

bool try_external_lrc(const char *path, ParsedLyrics *out, bool *io_busy)
{
    if (!path || !path[0] || !out) return false;
    struct stat info = {};
    {
        StorageSdLockGuard lock(pdMS_TO_TICKS(250));
        if (!lock) {
            if (io_busy) *io_busy = true;
            return false;
        }
        if (stat(path, &info) != 0 || info.st_size <= 0 ||
            static_cast<size_t>(info.st_size) > kMaxLyricBytes) {
            return false;
        }
    }
    const size_t size = static_cast<size_t>(info.st_size);
    uint8_t *bytes = read_file(path, 0, size, false, io_busy);
    if (!bytes) return false;
    const bool ok = lyrics_parse_lrc_bytes(bytes, size, LyricsEncodingHint::Auto, out);
    heap_caps_free(bytes);
    return ok;
}

bool try_embedded_lyrics(const char *audio_path, const LyricsRefV2 &ref, ParsedLyrics *out, bool *io_busy)
{
    if (!audio_path || !out || ref.source != MediaLyricsSourceV2::EmbeddedTag ||
        ref.data_size == 0 || ref.data_size > kMaxLyricBytes) {
        return false;
    }
    uint8_t *bytes = read_file(audio_path, ref.data_offset, ref.data_size, false, io_busy);
    if (!bytes) return false;

    bool ok = false;
    if ((ref.flags & MEDIA_LYRICS_REF_ID3_FRAME_PAYLOAD_V2) != 0U) {
        const bool unsync = (ref.flags & MEDIA_LYRICS_REF_NEEDS_ID3_UNSYNC_V2) != 0U;
        if (ref.kind == MediaLyricsKindV2::Synced) {
            ok = lyrics_parse_id3_sylt(bytes, ref.data_size, unsync, out);
        } else {
            ok = lyrics_parse_id3_uslt(bytes, ref.data_size, unsync, out);
        }
    } else {
        ok = lyrics_parse_lrc_bytes(bytes, ref.data_size, LyricsEncodingHint::Auto, out);
    }
    heap_caps_free(bytes);
    return ok;
}

bool ascii_iequals(const char *a, const char *b)
{
    if (!a || !b) return false;
    while (*a && *b) {
        char ca = *a >= 'A' && *a <= 'Z' ? static_cast<char>(*a + 32) : *a;
        char cb = *b >= 'A' && *b <= 'Z' ? static_cast<char>(*b + 32) : *b;
        if (ca != cb) return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

uint32_t read_be24(const uint8_t *p)
{
    return (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | p[2];
}

uint32_t read_be32(const uint8_t *p)
{
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

uint32_t read_le32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint32_t read_synchsafe28(const uint8_t *p)
{
    return ((static_cast<uint32_t>(p[0]) & 0x7FU) << 21) |
           ((static_cast<uint32_t>(p[1]) & 0x7FU) << 14) |
           ((static_cast<uint32_t>(p[2]) & 0x7FU) << 7) |
           (static_cast<uint32_t>(p[3]) & 0x7FU);
}

// Direct fallback scanner for embedded FLAC Vorbis Comment (SYNCEDLYRICS/LYRICS/UNSYNCEDLYRICS)
// and ID3v2 (SYLT/USLT) tags so tracks work even if the cached SD catalog omitted lyrics refs.
bool try_scan_embedded_lyrics(const char *audio_path, ParsedLyrics *out, bool *io_busy)
{
    if (!audio_path || !audio_path[0] || !out) return false;

    struct FoundTag {
        uint64_t offset = 0;
        uint32_t size = 0;
        bool is_id3 = false;
        bool is_sylt = false;
        bool unsync = false;
    };
    FoundTag synced = {};
    FoundTag unsynced = {};

    FILE *file = nullptr;
    uint64_t file_size = 0;
    {
        StorageSdLockGuard lock(pdMS_TO_TICKS(250));
        if (!lock) {
            if (io_busy) *io_busy = true;
            return false;
        }
        file = fopen(audio_path, "rb");
        if (!file) return false;
        if (fseek(file, 0, SEEK_END) == 0) {
            const long end = ftell(file);
            if (end > 0) file_size = static_cast<uint64_t>(end);
            fseek(file, 0, SEEK_SET);
        }
    }

    auto read_at = [&](uint64_t off, void *dst, size_t len) -> bool {
        if (off > LONG_MAX || off + len > file_size) return false;
        StorageSdLockGuard lock(pdMS_TO_TICKS(250));
        if (!lock) {
            if (io_busy) *io_busy = true;
            return false;
        }
        return fseek(file, static_cast<long>(off), SEEK_SET) == 0 &&
               fread(dst, 1, len, file) == len;
    };

    uint8_t head[10] = {};
    uint64_t flac_off = 0;
    bool check_flac = false;

    if (file_size >= 10 && read_at(0, head, 10)) {
        if (memcmp(head, "ID3", 3) == 0 && ((head[6] | head[7] | head[8] | head[9]) & 0x80U) == 0U) {
            const uint8_t ver = head[3];
            const uint8_t flags = head[5];
            const uint32_t tag_size = read_synchsafe28(head + 6);
            const uint64_t tag_end = 10ULL + tag_size;
            flac_off = tag_end + ((flags & 0x10U) != 0U ? 10ULL : 0ULL);
            check_flac = true;

            const bool tag_unsync = (flags & 0x80U) != 0U;
            if (ver >= 2U && ver <= 4U && tag_end <= file_size && !(tag_unsync && ver < 4U)) {
                uint64_t cursor = 10ULL;
                if (ver >= 3U && (flags & 0x40U) != 0U && cursor + 4ULL <= tag_end) {
                    uint8_t ext[4] = {};
                    if (read_at(cursor, ext, 4)) {
                        const uint32_t ext_sz = ver == 4U ? read_synchsafe28(ext) : read_be32(ext);
                        cursor += ver == 4U ? ext_sz : static_cast<uint64_t>(ext_sz) + 4ULL;
                    }
                }
                const size_t fhdr_sz = ver == 2U ? 6U : 10U;
                const size_t id_len = ver == 2U ? 3U : 4U;
                for (unsigned frames = 0; frames < 256U && cursor + fhdr_sz <= tag_end; ++frames) {
                    uint8_t fh[10] = {};
                    if (!read_at(cursor, fh, fhdr_sz)) break;
                    if (fh[0] == 0U) break;
                    uint32_t fsz = 0;
                    bool funsync = tag_unsync;
                    bool bad_flags = false;
                    if (ver == 2U) {
                        fsz = read_be24(fh + 3);
                    } else if (ver == 3U) {
                        fsz = read_be32(fh + 4);
                        bad_flags = (fh[9] & (0x80U | 0x40U | 0x20U)) != 0U;
                    } else {
                        if ((fh[4] | fh[5] | fh[6] | fh[7]) & 0x80U) break;
                        fsz = read_synchsafe28(fh + 4);
                        bad_flags = (fh[9] & (0x40U | 0x08U | 0x04U | 0x01U)) != 0U;
                        funsync = funsync || (fh[9] & 0x02U) != 0U;
                    }
                    const uint64_t poff = cursor + fhdr_sz;
                    if (fsz == 0U || poff + fsz > tag_end) break;
                    char fid[5] = {};
                    memcpy(fid, fh, id_len);
                    if (!bad_flags && fsz <= kMaxLyricBytes) {
                        if ((strcmp(fid, "SYLT") == 0 || strcmp(fid, "SLT") == 0) && synced.size == 0U) {
                            synced = {poff, fsz, true, true, funsync};
                        } else if ((strcmp(fid, "USLT") == 0 || strcmp(fid, "ULT") == 0) && unsynced.size == 0U) {
                            unsynced = {poff, fsz, true, false, funsync};
                        }
                    }
                    cursor = poff + fsz;
                }
            }
        } else if (memcmp(head, "fLaC", 4) == 0) {
            flac_off = 0;
            check_flac = true;
        }
    }

    if (check_flac && synced.size == 0U && unsynced.size == 0U && flac_off + 8ULL <= file_size) {
        uint8_t sig[4] = {};
        if (read_at(flac_off, sig, 4) && memcmp(sig, "fLaC", 4) == 0) {
            uint64_t pos = flac_off + 4ULL;
            bool last = false;
            for (unsigned blk = 0; !last && blk < 64U && pos + 4ULL <= file_size; ++blk) {
                uint8_t bh[4] = {};
                if (!read_at(pos, bh, 4)) break;
                last = (bh[0] & 0x80U) != 0U;
                const uint8_t btype = bh[0] & 0x7FU;
                const uint32_t blen = read_be24(bh + 1);
                const uint64_t bstart = pos + 4ULL;
                const uint64_t bend = bstart + blen;
                if (bend > file_size) break;

                if (btype == 4U && blen >= 8U) {
                    uint8_t u32[4] = {};
                    if (read_at(bstart, u32, 4)) {
                        const uint32_t vlen = read_le32(u32);
                        uint64_t cpos = bstart + 4ULL + vlen;
                        if (cpos + 4ULL <= bend && read_at(cpos, u32, 4)) {
                            const uint32_t ccnt = std::min<uint32_t>(read_le32(u32), 256U);
                            cpos += 4ULL;
                            for (uint32_t c = 0; c < ccnt && cpos + 4ULL <= bend; ++c) {
                                if (!read_at(cpos, u32, 4)) break;
                                const uint32_t clen = read_le32(u32);
                                cpos += 4ULL;
                                if (cpos + clen > bend) break;
                                const size_t plen = std::min<size_t>(clen, 32U);
                                char keybuf[33] = {};
                                if (plen > 0 && read_at(cpos, keybuf, plen)) {
                                    char *eq = static_cast<char *>(memchr(keybuf, '=', plen));
                                    if (eq) {
                                        *eq = '\0';
                                        const uint32_t klen = static_cast<uint32_t>(eq - keybuf);
                                        const uint64_t voff = cpos + klen + 1ULL;
                                        const uint32_t vsz = clen - (klen + 1U);
                                        if (vsz > 0U && vsz <= kMaxLyricBytes) {
                                            if (ascii_iequals(keybuf, "SYNCEDLYRICS") && synced.size == 0U) {
                                                synced = {voff, vsz, false, false, false};
                                            } else if ((ascii_iequals(keybuf, "LYRICS") ||
                                                        ascii_iequals(keybuf, "UNSYNCEDLYRICS")) &&
                                                       unsynced.size == 0U) {
                                                unsynced = {voff, vsz, false, false, false};
                                            }
                                        }
                                    }
                                }
                                cpos += clen;
                            }
                        }
                    }
                    break;
                }
                pos = bend;
            }
        }
    }

    {
        StorageSdLockGuard lock;
        fclose(file);
    }

    auto try_found = [&](const FoundTag &tag) -> bool {
        if (tag.size == 0U) return false;
        uint8_t *bytes = read_file(audio_path, tag.offset, tag.size, false, io_busy);
        if (!bytes) return false;
        bool ok = false;
        if (tag.is_id3) {
            ok = tag.is_sylt ? lyrics_parse_id3_sylt(bytes, tag.size, tag.unsync, out)
                             : lyrics_parse_id3_uslt(bytes, tag.size, tag.unsync, out);
        } else {
            ok = lyrics_parse_lrc_bytes(bytes, tag.size, LyricsEncodingHint::Auto, out);
        }
        heap_caps_free(bytes);
        return ok;
    };

    if (try_found(synced)) return true;
    return try_found(unsynced);
}

ParsedLyrics *read_lyrics(uint32_t track, bool *io_busy)
{
    MediaTrackViewV2 view;
    const auto *catalog = media_catalog_v2_current();
    if (!catalog || !media_catalog_v2_get_track_view(track, &view) || !view.row) return nullptr;

    auto *lyrics = static_cast<ParsedLyrics *>(psram(sizeof(ParsedLyrics)));
    if (!lyrics) return nullptr;
    *lyrics = {};

    bool loaded = false;
    bool had_external_ref = false;

    // 1. External synchronized .lrc from catalog
    for (uint32_t i = 0; i < view.row->lyrics_ref_count && !loaded; ++i) {
        const uint32_t idx = view.row->lyrics_ref_start + i;
        if (idx >= catalog->lyrics_ref_count) break;
        const auto &ref = catalog->lyrics_refs[idx];
        if (ref.source == MediaLyricsSourceV2::ExternalFile && ref.kind != MediaLyricsKindV2::Unsynced) {
            had_external_ref = true;
            const char *external = media_catalog_v2_pool_str(catalog, ref.path_off);
            loaded = try_external_lrc(external, lyrics, io_busy);
        }
    }

    // 2. Same-stem .lrc fallback if catalog had no external ref
    if (!loaded && !had_external_ref && view.path) {
        const char *dot = strrchr(view.path, '.');
        if (dot) {
            char fallback[LOCAL_PATH_LENGTH];
            const size_t stem_len = static_cast<size_t>(dot - view.path);
            if (stem_len + sizeof(".lrc") <= sizeof(fallback)) {
                snprintf(fallback, sizeof(fallback), "%.*s.lrc", static_cast<int>(stem_len), view.path);
                loaded = try_external_lrc(fallback, lyrics, io_busy);
            }
        }
    }

    // 3. Embedded synced tags (ID3 SYLT / Vorbis SYNCEDLYRICS) from catalog
    for (uint32_t i = 0; i < view.row->lyrics_ref_count && !loaded; ++i) {
        const uint32_t idx = view.row->lyrics_ref_start + i;
        if (idx >= catalog->lyrics_ref_count) break;
        const auto &ref = catalog->lyrics_refs[idx];
        if (ref.source == MediaLyricsSourceV2::EmbeddedTag && ref.kind == MediaLyricsKindV2::Synced) {
            loaded = try_embedded_lyrics(view.path, ref, lyrics, io_busy);
        }
    }

    // 4. Embedded USLT / LYRICS / UNSYNCEDLYRICS tags from catalog
    for (uint32_t i = 0; i < view.row->lyrics_ref_count && !loaded; ++i) {
        const uint32_t idx = view.row->lyrics_ref_start + i;
        if (idx >= catalog->lyrics_ref_count) break;
        const auto &ref = catalog->lyrics_refs[idx];
        if (ref.source == MediaLyricsSourceV2::EmbeddedTag && ref.kind != MediaLyricsKindV2::Synced) {
            loaded = try_embedded_lyrics(view.path, ref, lyrics, io_busy);
        }
    }

    // 5. Direct file header scan fallback (covers tracks whose cached catalog lacks embedded refs)
    if (!loaded && view.path) {
        loaded = try_scan_embedded_lyrics(view.path, lyrics, io_busy);
    }

    if (!loaded || lyrics->count <= 0) {
        free_lyrics_box(lyrics);
        return nullptr;
    }
    lyrics->track = track;
    ESP_LOGI(kTag, "Lyrics ready: track=%u lines=%d", unsigned(track), lyrics->count);
    return lyrics;
}

LocalDirectoryResult read_directory(DirectoryCursor &cursor, const DirectoryRequest &request)
{
    LocalDirectoryResult result = {request.number, nullptr, false, true};
    if (cursor.request != request.number) {
        cursor.close();
        cursor.request = request.number;
    }
    if (!sdcard_is_mounted()) {
        cursor.close();
        return local_library_scanning() ? LocalDirectoryResult{request.number, nullptr, true, false} : result;
    }
    if (!cursor.entries) {
        StorageSdLockGuard lock(pdMS_TO_TICKS(60));
        if (!lock) return {request.number, nullptr, true, false};
        cursor.entries = opendir(request.path);
        if (!cursor.entries) return result;
    }
    auto *page = static_cast<LocalDirectoryPage *>(psram(sizeof(LocalDirectoryPage)));
    if (!page) {
        cursor.close();
        return result;
    }
    page->count = 0;
    result = {request.number, page, true, false};
    while (page->count < LOCAL_DIRECTORY_PAGE_SIZE) {
        StorageSdLockGuard lock(pdMS_TO_TICKS(60));
        if (!lock) break;
        errno = 0;
        const dirent *item = readdir(cursor.entries);
        if (!item) {
            result.more = false;
            result.error = errno != 0;
            break;
        }
        if (item->d_name[0] == '.') continue;
        auto &row = page->rows[page->count++];
        snprintf(row.name, sizeof(row.name), "%s", item->d_name);
        row.directory = item->d_type == DT_DIR;
        if (item->d_type == DT_UNKNOWN) {
            char path[LOCAL_PATH_LENGTH];
            const int size = snprintf(path, sizeof(path), "%s/%s", request.path, item->d_name);
            struct stat info = {};
            row.directory = size >= 0 && static_cast<size_t>(size) < sizeof(path) &&
                stat(path, &info) == 0 && S_ISDIR(info.st_mode);
        }
        row.track = row.directory ? -1 : LOCAL_FILE_TRACK_UNRESOLVED;
    }
    if (!result.more) cursor.close();
    return result;
}

void media_task(void *)
{
    uint32_t last_cover = kNoTrack;
    uint32_t last_lyrics = kNoTrack;
    uint32_t retry_cover_track = kNoTrack;
    uint8_t retry_cover_attempts = 0;
    DirectoryCursor directory;
    for (;;) {
        const bool pending_thumbs = !artwork_suspended.load() &&
                                    uxQueueMessagesWaiting(thumbnail_requests) > 0;
        const bool pending_detail = album_detail_requests && album_detail_results &&
                                    uxQueueMessagesWaiting(album_detail_requests) > 0;
        const TickType_t wait_ticks = pending_thumbs || pending_detail
            ? 0 : (retry_cover_track != kNoTrack ? pdMS_TO_TICKS(150) : portMAX_DELAY);
        ulTaskNotifyTake(pdTRUE, wait_ticks);
        RemoteArt received;
        if (xQueueReceive(remote_requests, &received, 0) == pdTRUE) {
            auto cover = decode_image(received.id, received.jpeg, received.size, kCoverSize, kPlaybackCoverFormat);
            heap_caps_free(received.jpeg);
            if (cover.pixels) {
                Cover old = {};
                if (xQueueReceive(remote_results, &old, 0) == pdTRUE) heap_caps_free(old.pixels);
                xQueueSend(remote_results, &cover, 0);
                decoded_remote_cover.store(received.id);
                ESP_LOGI(kTag, "Bluetooth cover ready: %u px", unsigned(cover.size));
            } else {
                decoded_remote_cover.store(received.id & ~kRemoteCoverFlag);
                ESP_LOGW(kTag, "Bluetooth cover decode failed: %u bytes", unsigned(received.size));
            }
        }
        DirectoryRequest file_request;
        if (xQueueReceive(directory_requests, &file_request, 0) == pdTRUE) {
            if (file_request.path[0]) {
                const auto result = read_directory(directory, file_request);
                LocalDirectoryResult old;
                if (xQueueReceive(directory_results, &old, 0) == pdTRUE) heap_caps_free(old.page);
                xQueueSend(directory_results, &result, 0);
            } else {
                directory.close();
            }
        }
        if (artwork_suspended.load()) {
            last_cover = last_lyrics = retry_cover_track = kNoTrack;
            retry_cover_attempts = 0;
            process_album_detail(false);
            continue;
        }
        CoverRequest request;
        const bool artwork = xQueueReceive(artwork_requests, &request, 0) == pdTRUE;
        if (artwork && request.lyrics && request.track != last_lyrics) {
            bool io_busy = false;
            auto *lyrics = read_lyrics(request.track, &io_busy);
            if (!lyrics && io_busy) {
                // SD card was busy with audio open/seek; retry shortly instead of caching empty.
                vTaskDelay(pdMS_TO_TICKS(40));
                io_busy = false;
                lyrics = read_lyrics(request.track, &io_busy);
            }
            if (lyrics || !io_busy) {
                last_lyrics = request.track;
            }
            ParsedLyrics *old = nullptr;
            if (xQueueReceive(lyrics_results, &old, 0) == pdTRUE) free_lyrics_box(old);
            xQueueSend(lyrics_results, &lyrics, 0);
        }
        uint32_t cover_target = kNoTrack;
        if (artwork && request.track != retry_cover_track) {
            retry_cover_track = kNoTrack;
            retry_cover_attempts = 0;
        }
        if (artwork && request.cover && request.track != last_cover) {
            cover_target = request.track;
            retry_cover_track = kNoTrack;
            retry_cover_attempts = 0;
        } else if (retry_cover_track != kNoTrack && retry_cover_track != last_cover) {
            cover_target = retry_cover_track;
        }
        if (cover_target != kNoTrack) {
            bool io_busy = false;
            auto cover = read_cover(cover_target, kCoverSize, &io_busy, kPlaybackCoverFormat);
            if (!cover.pixels && io_busy) {
                vTaskDelay(pdMS_TO_TICKS(40));
                io_busy = false;
                cover = read_cover(cover_target, kCoverSize, &io_busy, kPlaybackCoverFormat);
            }
            if (!cover.pixels && io_busy && retry_cover_attempts < 8U) {
                retry_cover_track = cover_target;
                ++retry_cover_attempts;
            } else {
                last_cover = cover_target;
                retry_cover_track = kNoTrack;
                retry_cover_attempts = 0;
                if (!cover.pixels) {
                    ESP_LOGW(kTag, "Cover unavailable: track=%u io_busy=%u",
                             unsigned(cover_target), unsigned(io_busy));
                }
                Cover old = {};
                if (xQueueReceive(cover_results, &old, 0) == pdTRUE) heap_caps_free(old.pixels);
                xQueueSend(cover_results, &cover, 0);
            }
        }
        ThumbnailRequest thumbnail;
        while (!artwork_suspended.load() &&
               uxQueueMessagesWaiting(remote_requests) == 0 &&
               uxQueueMessagesWaiting(directory_requests) == 0 &&
               uxQueueMessagesWaiting(artwork_requests) == 0 &&
               xQueueReceive(thumbnail_requests, &thumbnail, 0) == pdTRUE) {
            bool io_busy = false;
            const Cover decoded = thumbnail.album
                ? read_album_thumbnail(thumbnail.source_id, ALBUM_THUMB_SIDE, &io_busy)
                : read_thumbnail_cover(thumbnail.source_id, kTrackThumbSize, &io_busy);
            ThumbnailResult res = {
                thumbnail.key,
                thumbnail.album_id,
                thumbnail.art_size,
                decoded.size,
                thumbnail.album,
                !decoded.pixels && io_busy,
                decoded.pixels,
            };
            if (xQueueSend(thumbnail_results, &res, pdMS_TO_TICKS(20)) != pdTRUE) {
                heap_caps_free(res.pixels);
            }
        }
        if (uxQueueMessagesWaiting(artwork_requests) == 0 &&
            uxQueueMessagesWaiting(directory_requests) == 0 && uxQueueMessagesWaiting(remote_requests) == 0)
            process_album_detail(!artwork_suspended.load());
    }
}
} // namespace

void local_media_start()
{
    artwork_requests = xQueueCreate(1, sizeof(CoverRequest));
    directory_requests = xQueueCreate(1, sizeof(DirectoryRequest));
    directory_results = xQueueCreate(1, sizeof(LocalDirectoryResult));
    cover_results = xQueueCreate(1, sizeof(Cover));
    lyrics_results = xQueueCreate(1, sizeof(ParsedLyrics *));
    remote_requests = xQueueCreate(1, sizeof(RemoteArt));
    remote_results = xQueueCreate(1, sizeof(Cover));
    thumbnail_requests = xQueueCreate(kThumbQueueDepth, sizeof(ThumbnailRequest));
    thumbnail_results = xQueueCreate(kThumbQueueDepth, sizeof(ThumbnailResult));
    album_detail_requests = xQueueCreate(1, sizeof(AlbumDetailRequest));
    album_detail_results = xQueueCreate(1, sizeof(local_album_detail_t));
    for (auto &thumb : track_thumbs) thumb = {};
    for (auto &thumb : album_thumbs) thumb = {};
    thumb_inflight_count = 0;
    if (artwork_requests && directory_requests && directory_results && cover_results && lyrics_results &&
        remote_requests && remote_results && thumbnail_requests && thumbnail_results &&
        // Run background artwork/cover decode at lowest priority on Core 1 so it never steals Core 0 UI frames
        // and stays strictly below AudioTask (prio 5) and A2DP codec tasks (prio 19).
        xTaskCreatePinnedToCore(media_task, "sgl_media", 10240, nullptr, 1, &worker, 1) == pdPASS) return;
    ESP_LOGW(kTag, "Media browser worker unavailable");
}

void local_media_request(uint32_t track, bool cover, bool lyrics)
{
    if (!worker || artwork_suspended.load() || track == kNoTrack || (!cover && !lyrics)) return;
    if (requested.track == track && requested.cover == cover && requested.lyrics == lyrics) return;
    requested = {track, cover, lyrics};
    xQueueOverwrite(artwork_requests, &requested);
    xTaskNotifyGive(worker);
}

bool local_media_poll()
{
    if (!worker) return false;
    bool changed = false;
    ThumbnailResult thumb_res;
    while (xQueueReceive(thumbnail_results, &thumb_res, 0) == pdTRUE) {
        for (unsigned i = 0; i < thumb_inflight_count; ++i) {
            if (thumb_inflight[i] == thumb_res.key) {
                thumb_inflight[i] = thumb_inflight[--thumb_inflight_count];
                break;
            }
        }
        if (artwork_suspended.load() || thumb_res.transient_fail) {
            heap_caps_free(thumb_res.pixels);
        } else {
            ThumbSlot *pool = thumb_res.album ? album_thumbs : track_thumbs;
            const unsigned pool_size = thumb_res.album ? kAlbumThumbSlots : kTrackThumbSlots;
            unsigned slot_idx = 0;
            bool found_existing = false;
            for (unsigned i = 0; i < pool_size; ++i) {
                const bool same_art = !thumb_res.album && thumb_res.album_id != UINT32_MAX &&
                                      thumb_res.art_size > 0U &&
                                      pool[i].album_id == thumb_res.album_id &&
                                      pool[i].art_size == thumb_res.art_size;
                if (pool[i].key == thumb_res.key || same_art) {
                    slot_idx = i;
                    found_existing = true;
                    break;
                }
            }
            if (!found_existing) {
                for (unsigned i = 0; i < pool_size; ++i) {
                    if (pool[i].key == kNoTrack) {
                        slot_idx = i;
                        break;
                    }
                    if (pool[i].last_used < pool[slot_idx].last_used) {
                        slot_idx = i;
                    }
                }
            }
            heap_caps_free(pool[slot_idx].pixels);
            pool[slot_idx] = {
                thumb_res.key,
                thumb_res.album_id,
                thumb_res.art_size,
                ++thumb_lru_clock,
                thumb_res.size,
                thumb_res.pixels,
            };
            ++thumbnail_revision;
        }
    }
    Cover cover;
    if (xQueueReceive(remote_results, &cover, 0) == pdTRUE) {
        heap_caps_free(remote_cover.pixels);
        if (artwork_suspended.load()) {
            remote_cover = cover;
        } else {
            heap_caps_free(cover.pixels);
            remote_cover = {kNoTrack, 0, nullptr};
        }
        changed = true;
    }
    if (xQueueReceive(cover_results, &cover, 0) == pdTRUE) {
        heap_caps_free(current_cover.pixels);
        if (artwork_suspended.load()) {
            heap_caps_free(cover.pixels);
            current_cover = {kNoTrack, 0, nullptr};
        } else current_cover = cover;
        changed = true;
    }
    ParsedLyrics *lyrics;
    if (xQueueReceive(lyrics_results, &lyrics, 0) == pdTRUE) {
        free_lyrics_box(current_lyrics);
        if (artwork_suspended.load()) {
            free_lyrics_box(lyrics);
            current_lyrics = nullptr;
        } else current_lyrics = lyrics;
        changed = true;
    }
    return changed;
}

const uint8_t *local_media_cover(uint32_t track, uint16_t *width, uint16_t *height,
                                  cover_pixel_format_t *format)
{
    const auto &cover = track != kNoTrack && (track & kRemoteCoverFlag) ? remote_cover : current_cover;
    if (cover.track != track || !cover.pixels) return nullptr;
    *width = *height = cover.size;
    *format = cover.format;
    return cover.pixels;
}

const uint8_t *local_thumbnail(int id, bool album, bool request, uint16_t *size)
{
    if (!worker || id < 0 || artwork_suspended.load()) return nullptr;
    uint32_t album_id = UINT32_MAX;
    uint32_t art_size = 0U;
    uint32_t key = static_cast<uint32_t>(id) | (album ? 0x80000000U : 0U);

    if (!album) {
        const auto *catalog = media_catalog_v2_current();
        MediaTrackViewV2 view;
        MediaArtworkViewV2 art;
        if (catalog && media_catalog_v2_get_track_view(static_cast<uint32_t>(id), &view) &&
            view.row && view.row->album_id < catalog->album_count) {
            album_id = view.row->album_id;
            if (media_catalog_v2_get_artwork_view(static_cast<uint32_t>(id), &art) &&
                art.ref && art.ref->data_size > 0U) {
                art_size = art.ref->data_size;
                // Canonical dedup key for tracks sharing the album artwork.
                const uint32_t sig = (album_id * 2654435761U) ^ (art_size * 40503U);
                key = 0x40000000U | (sig & 0x3FFFFFFFU);
            }
        }
    }

    ThumbSlot *pool = album ? album_thumbs : track_thumbs;
    const unsigned pool_size = album ? kAlbumThumbSlots : kTrackThumbSlots;
    for (unsigned i = 0; i < pool_size; ++i) {
        if (pool[i].key == kNoTrack) continue;
        const bool match = (!album && album_id != UINT32_MAX && art_size > 0U)
            ? (pool[i].album_id == album_id && pool[i].art_size == art_size)
            : (pool[i].key == key);
        if (match) {
            pool[i].last_used = ++thumb_lru_clock;
            if (pool[i].pixels || !album) {
                *size = pool[i].size;
                return pool[i].pixels;
            }
            request = false;
            break;
        }
    }

    const auto inflight_end = thumb_inflight + thumb_inflight_count;
    if (request && thumb_inflight_count < kThumbQueueDepth &&
        std::find(thumb_inflight, inflight_end, key) == inflight_end) {
        const ThumbnailRequest job = {key, static_cast<uint32_t>(id), album_id, art_size, album};
        if (xQueueSend(thumbnail_requests, &job, 0) == pdTRUE) {
            thumb_inflight[thumb_inflight_count++] = key;
            xTaskNotifyGive(worker);
        }
    }
    if (album) {
        ThumbSlot *preview = nullptr;
        for (auto &slot : track_thumbs) {
            if (slot.album_id == static_cast<uint32_t>(id) && slot.pixels &&
                (!preview || slot.last_used > preview->last_used)) preview = &slot;
        }
        if (preview) {
            preview->last_used = ++thumb_lru_clock;
            *size = preview->size;
            return preview->pixels;
        }
    }
    return nullptr;
}

uint32_t local_thumbnail_revision() { return thumbnail_revision; }

bool local_album_detail_request(int album, uint32_t generation)
{
    if (!worker || !album_detail_requests || !album_detail_results || album < 0 ||
        artwork_suspended.load() || album_detail_pending) return false;
    const AlbumDetailRequest request = {album, generation};
    if (xQueueSend(album_detail_requests, &request, 0) != pdTRUE) return false;
    album_detail_pending = true;
    xTaskNotifyGive(worker);
    return true;
}

bool local_album_detail_take(local_album_detail_t *result)
{
    if (!worker || !album_detail_results || xQueueReceive(album_detail_results, result, 0) != pdTRUE)
        return false;
    album_detail_pending = false;
    return true;
}

int local_media_lyric_count(uint32_t track)
{
    if (!current_lyrics || current_lyrics->track != track) return 0;
    return current_lyrics->count;
}

int local_media_lyric_index(uint32_t track, int position_ms)
{
    if (!current_lyrics || current_lyrics->track != track || current_lyrics->count <= 0) return -1;
    if (position_ms < 0) position_ms = 0;
    const auto *lines = current_lyrics->lines;
    const auto *end = lines + current_lyrics->count;
    if (static_cast<uint32_t>(position_ms) < lines[0].ms) return -1;
    const auto *after = std::upper_bound(lines, end, static_cast<uint32_t>(position_ms),
                                        [](auto ms, const auto &line) { return ms < line.ms; });
    return after == lines ? 0 : static_cast<int>(after - lines - 1);
}

const char *local_media_lyric_line(uint32_t track, int index)
{
    if (!current_lyrics || current_lyrics->track != track || index < 0 || index >= current_lyrics->count ||
        !current_lyrics->text_pool) {
        return nullptr;
    }
    const uint32_t off = current_lyrics->lines[index].text_off;
    return off < current_lyrics->text_pool_size ? (current_lyrics->text_pool + off) : nullptr;
}

const char *local_media_lyric_trans(uint32_t track, int index)
{
    if (!current_lyrics || current_lyrics->track != track || index < 0 || index >= current_lyrics->count ||
        !current_lyrics->text_pool) {
        return nullptr;
    }
    const uint32_t off = current_lyrics->lines[index].trans_off;
    if (off == 0U || off >= current_lyrics->text_pool_size) return nullptr;
    const char *text = current_lyrics->text_pool + off;
    return text[0] != '\0' ? text : nullptr;
}

bool local_media_lyric_timing(uint32_t track, int index, int *start_ms, int *end_ms, int duration_ms)
{
    if (!current_lyrics || current_lyrics->track != track || index < 0 || index >= current_lyrics->count) {
        return false;
    }
    const uint32_t s = current_lyrics->lines[index].ms;
    uint32_t e = s;
    if (index + 1 < current_lyrics->count) {
        e = current_lyrics->lines[index + 1].ms;
    } else if (duration_ms > 0 && static_cast<uint32_t>(duration_ms) > s) {
        e = static_cast<uint32_t>(duration_ms);
    } else {
        e = s + 6000U;
    }
    if (e < s) e = s;
    if (start_ms) *start_ms = static_cast<int>(std::min<uint32_t>(s, INT_MAX));
    if (end_ms) *end_ms = static_cast<int>(std::min<uint32_t>(e, INT_MAX));
    return true;
}

bool local_media_request_directory(const char *path, uint32_t request)
{
    if (!worker) return false;
    DirectoryRequest next = {request, {}};
    if (path) snprintf(next.path, sizeof(next.path), "%s", path);
    xQueueOverwrite(directory_requests, &next);
    xTaskNotifyGive(worker);
    return true;
}

bool local_media_take_directory(LocalDirectoryResult *result)
{
    return worker && xQueueReceive(directory_results, result, 0) == pdTRUE;
}

bool local_media_remote_cover(uint32_t id, uint8_t *jpeg, size_t length)
{
    if (!worker || !jpeg || !length) return false;
    const RemoteArt request = {id | kRemoteCoverFlag, jpeg, length};
    decoded_remote_cover.store(kNoTrack);
    if (xQueueSend(remote_requests, &request, 0) != pdTRUE) return false;
    xTaskNotifyGive(worker);
    return true;
}

RemoteCoverResult local_media_remote_cover_result(uint32_t id)
{
    const uint32_t result = decoded_remote_cover.load();
    if (result == kNoTrack || (result & ~kRemoteCoverFlag) != id) return RemoteCoverResult::Pending;
    return (result & kRemoteCoverFlag) ? RemoteCoverResult::Ready : RemoteCoverResult::Failed;
}

void local_media_suspend_local_artwork(bool suspend)
{
    artwork_suspended.store(suspend);
    if (worker) xTaskNotifyGive(worker);
    if (suspend) {
        if (artwork_requests) xQueueReset(artwork_requests);
        if (thumbnail_requests) xQueueReset(thumbnail_requests);
        if (thumbnail_results) {
            ThumbnailResult stale;
            while (xQueueReceive(thumbnail_results, &stale, 0) == pdTRUE) {
                heap_caps_free(stale.pixels);
            }
        }
        thumb_inflight_count = 0;
        for (auto &thumb : track_thumbs) {
            heap_caps_free(thumb.pixels);
            thumb = {};
        }
        for (auto &thumb : album_thumbs) {
            heap_caps_free(thumb.pixels);
            thumb = {};
        }
        ++thumbnail_revision;
        requested = {kNoTrack, false, false};
        heap_caps_free(current_cover.pixels);
        current_cover = {kNoTrack, 0, nullptr};
        free_lyrics_box(current_lyrics);
        current_lyrics = nullptr;
    } else {
        heap_caps_free(remote_cover.pixels);
        remote_cover = {kNoTrack, 0, nullptr};
    }
}
