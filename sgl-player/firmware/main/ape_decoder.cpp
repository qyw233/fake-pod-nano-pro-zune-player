#include "ape_decoder.h"

#include <algorithm>
#include <climits>
#include <cstring>
#include <new>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "media_types.h"
#include "audio/sources/audio_source.h"
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

extern "C" {
#include "libdemac/demac.h"
}

namespace {
constexpr char TAG[] = "APE";
constexpr size_t kInputBytes = 24U * 1024;
constexpr size_t kRefillThreshold = 8U * 1024;
constexpr int kDecodeFrames = 256;
constexpr size_t kSeekPageEntries = 64;
constexpr uint32_t kMaxBlocksPerFrame = 73728U * 16; // Used by the highest compression level.

struct ApeHeader {
    uint16_t version;
    uint16_t compression;
    uint16_t bits;
    uint16_t channels;
    uint32_t rate;
    uint32_t blocks;
    uint32_t last_blocks;
    uint32_t frame_count;
    uint64_t stream_start;
    uint64_t seek_table;
    uint64_t audio_start;
    uint64_t audio_end;

    uint64_t samples() const
    {
        return uint64_t(frame_count - 1) * blocks + last_blocks;
    }
};

uint16_t le16(const uint8_t *p)
{
    return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

uint32_t le32(const uint8_t *p)
{
    return uint32_t(le16(p)) | (uint32_t(le16(p + 2)) << 16);
}

template <typename ReadAt>
esp_err_t read_header(ReadAt read_at, uint64_t size, ApeHeader &h)
{
    uint8_t data[52];
    if (size < sizeof(data)) return ESP_ERR_INVALID_SIZE;
    auto ret = read_at(0, data, sizeof(data));
    if (ret != ESP_OK) return ret;
    if (memcmp(data, "ID3", 3) == 0) {
        if ((data[6] | data[7] | data[8] | data[9]) & 0x80) return ESP_ERR_INVALID_RESPONSE;
        const uint32_t tag_size = (uint32_t(data[6]) << 21) | (uint32_t(data[7]) << 14) |
                                  (uint32_t(data[8]) << 7) | data[9];
        h.stream_start = 10U + tag_size + ((data[3] == 4 && (data[5] & 0x10)) ? 10U : 0U);
        if (h.stream_start > size - sizeof(data)) return ESP_ERR_INVALID_SIZE;
        ret = read_at(h.stream_start, data, sizeof(data));
        if (ret != ESP_OK) return ret;
    }
    if (memcmp(data, "MAC ", 4) != 0) return ESP_ERR_INVALID_RESPONSE;
    h.version = le16(data + 4);
    if (h.version < APE_MIN_VERSION || h.version > APE_MAX_VERSION) return ESP_ERR_NOT_SUPPORTED;

    uint64_t seek_bytes;
    if (h.version >= 3980) {
        const uint32_t descriptor = le32(data + 8);
        const uint32_t header = le32(data + 12);
        seek_bytes = le32(data + 16);
        const uint32_t wave_header = le32(data + 20);
        const uint64_t audio_bytes = uint64_t(le32(data + 24)) | (uint64_t(le32(data + 28)) << 32);
        h.seek_table = h.stream_start + descriptor + header;
        h.audio_start = h.seek_table + seek_bytes + wave_header;
        if (descriptor < 52 || header < 24 || h.audio_start >= size ||
            audio_bytes == 0 || audio_bytes > size - h.audio_start) return ESP_ERR_INVALID_SIZE;
        h.audio_end = h.audio_start + audio_bytes;

        ret = read_at(h.stream_start + descriptor, data, 24);
        if (ret != ESP_OK) return ret;
        h.compression = le16(data);
        h.blocks = le32(data + 4);
        h.last_blocks = le32(data + 8);
        h.frame_count = le32(data + 12);
        h.bits = le16(data + 16);
        h.channels = le16(data + 18);
        h.rate = le32(data + 20);
    } else {
        h.compression = le16(data + 6);
        const uint16_t flags = le16(data + 8);
        h.channels = le16(data + 10);
        h.rate = le32(data + 12);
        h.frame_count = le32(data + 24);
        h.last_blocks = le32(data + 28);
        h.blocks = 73728U * 4;
        h.bits = (flags & MAC_FORMAT_FLAG_8_BIT) ? 8 : ((flags & MAC_FORMAT_FLAG_24_BIT) ? 24 : 16);

        uint32_t header = 32;
        if (flags & MAC_FORMAT_FLAG_HAS_PEAK_LEVEL) header += 4;
        seek_bytes = uint64_t(h.frame_count) * 4;
        if (flags & MAC_FORMAT_FLAG_HAS_SEEK_ELEMENTS) {
            seek_bytes = uint64_t(le32(data + header)) * 4;
            header += 4;
        }
        const uint32_t wave_header = (flags & MAC_FORMAT_FLAG_CREATE_WAV_HEADER) ? 0 : le32(data + 16);
        h.seek_table = h.stream_start + header + wave_header;
        h.audio_start = h.seek_table + seek_bytes;
        const uint32_t wave_tail = le32(data + 20);
        if (h.audio_start >= size || wave_tail > size - h.audio_start) return ESP_ERR_INVALID_SIZE;
        h.audio_end = size - wave_tail;
    }

    if (h.compression < 1000 || h.compression > 5000 || h.compression % 1000 != 0 ||
        (h.bits != 8 && h.bits != 16 && h.bits != 24) ||
        (h.channels != 1 && h.channels != 2)) return ESP_ERR_NOT_SUPPORTED;
    if (h.frame_count == 0 || h.blocks == 0 || h.blocks > kMaxBlocksPerFrame ||
        h.last_blocks == 0 || h.last_blocks > h.blocks || h.rate == 0 ||
        seek_bytes % 4 != 0 || seek_bytes / 4 < h.frame_count ||
        (h.audio_end - h.audio_start) / 6 < h.frame_count) return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}
}

struct ApeState {
    ApeHeader header = {};
    AudioSource *source = nullptr;
    void *filters = nullptr;
    uint64_t source_pos = 0;
    uint64_t buffer_start = 0;
    uint64_t frame_limit = 0;
    size_t buffer_bytes = 0;
    size_t cursor = 0;
    uint32_t seek_page_start = UINT32_MAX;
    uint32_t frame = 0;
    uint32_t crc = 0;
#ifdef ESP_PLATFORM
    unsigned samples_since_yield = 0;
#endif
    int first_byte = 3;
    ape_ctx_t core = {};
    uint8_t seek_page[kSeekPageEntries * 4];
    uint8_t input[kInputBytes];
    int32_t left[kDecodeFrames];
    int32_t right[kDecodeFrames];

    esp_err_t read_at(uint64_t offset, void *dst, size_t bytes)
    {
        if (source_pos != offset) {
            const auto ret = audio_source_seek(source, offset, AudioSourceSeekOrigin::Begin);
            if (ret != ESP_OK) return ret;
            source_pos = offset;
        }
        auto *data = static_cast<uint8_t *>(dst);
        while (bytes) {
            size_t got = 0;
            const auto ret = audio_source_read(source, data, bytes, &got);
            source_pos += got;
            if (ret != ESP_OK) return ret;
            if (got == 0) return ESP_ERR_INVALID_SIZE;
            data += got;
            bytes -= got;
        }
        return ESP_OK;
    }

    esp_err_t frame_offset(uint32_t index, uint64_t &offset)
    {
        const uint32_t page = index - index % kSeekPageEntries;
        if (page != seek_page_start) {
            const size_t count = std::min<size_t>(kSeekPageEntries, header.frame_count - page);
            const auto ret = read_at(header.seek_table + uint64_t(page) * 4, seek_page, count * 4);
            if (ret != ESP_OK) return ret;
            seek_page_start = page;
        }
        offset = header.stream_start + le32(seek_page + (index - page) * 4);
        if (offset < header.audio_start || offset >= header.audio_end ||
            (index == 0 && offset != header.audio_start)) return ESP_ERR_INVALID_RESPONSE;
        return ESP_OK;
    }

    esp_err_t prepare_input()
    {
        const size_t remaining = buffer_bytes - cursor;
        const uint64_t read_end = buffer_start + buffer_bytes;
        if (remaining < kRefillThreshold && read_end < header.audio_end) {
            if (remaining != 0) memmove(input, input + cursor, remaining);
            buffer_start += cursor;
            cursor = 0;
            buffer_bytes = remaining;
            const size_t more = std::min<uint64_t>(kInputBytes - remaining, header.audio_end - read_end);
            const auto ret = read_at(read_end, input + remaining, more);
            if (ret != ESP_OK) return ret;
            buffer_bytes += more;
        }
        const uint64_t available_end = std::min(buffer_start + buffer_bytes, frame_limit);
        if (available_end < buffer_start + cursor) return ESP_ERR_INVALID_SIZE;
        demac_set_input_end(input + (available_end - buffer_start));
        return ESP_OK;
    }

    esp_err_t start_frame(uint32_t index, uint64_t &offset)
    {
        auto ret = frame_offset(index, offset);
        if (ret != ESP_OK) return ret;
        uint64_t end = header.audio_end;
        if (index + 1 < header.frame_count) {
            ret = frame_offset(index + 1, end);
            if (ret != ESP_OK) return ret;
        }
        if (end <= offset || end - offset < 6) return ESP_ERR_INVALID_RESPONSE;

        // APE stores each 32-bit word in reverse byte order relative to the range coder.
        const unsigned skip = (offset - header.audio_start) & 3;
        const uint64_t aligned = offset - skip;
        const uint64_t end_pad = (4 - ((end - header.audio_start) & 3)) & 3;
        frame_limit = std::min(header.audio_end, end + end_pad);
        if (aligned < buffer_start || aligned >= buffer_start + buffer_bytes) {
            buffer_start = aligned;
            buffer_bytes = 0;
        }
        cursor = aligned - buffer_start;
        first_byte = 3 - skip;
        ret = prepare_input();
        if (ret != ESP_OK) return ret;
        core.currentframeblocks = index + 1 == header.frame_count ? header.last_blocks : header.blocks;
        int consumed = 0;
        init_frame_decoder(&core, input + cursor, &first_byte, &consumed);
        if (demac_input_error()) return ESP_ERR_INVALID_SIZE;
        cursor += consumed;
        frame = index;
        crc = ape_initcrc();
        return ESP_OK;
    }

    esp_err_t decode(int count, bool allow_yield = false)
    {
        const auto ret = prepare_input();
        if (ret != ESP_OK) return ret;
        int consumed = 0;
        if (decode_chunk(&core, input + cursor, &first_byte, &consumed, left, right, count) < 0) {
            ESP_LOGW(TAG, "Invalid bitstream in frame %lu at byte %llu",
                (unsigned long)frame, (unsigned long long)(buffer_start + cursor));
            return ESP_ERR_INVALID_RESPONSE;
        }
        cursor += consumed;
#if APE_VERIFY_PCM_CRC
        crc = ape_update_pcm_crc(crc, left, header.channels == 2 ? right : nullptr, count, header.bits);
        if (core.blocksdecoded == core.currentframeblocks && ape_finishcrc(crc) != core.CRC) {
            ESP_LOGW(TAG, "CRC mismatch in frame %lu", (unsigned long)frame);
            return ESP_ERR_INVALID_CRC;
        }
#endif
#ifdef ESP_PLATFORM
        if (allow_yield) {
            // A long seek can decode several seconds of PCM without waiting on I2S.
            samples_since_yield += count;
            if (samples_since_yield >= 4096) {
                samples_since_yield = 0;
                vTaskDelay(1);
            }
        }
#else
        (void)allow_yield;
#endif
        return ESP_OK;
    }
};

esp_err_t ape_probe_open_file(FILE *file, uint64_t size, MediaTechnicalInfo *info)
{
    const auto read_at = [file](uint64_t offset, void *dst, size_t bytes) -> esp_err_t {
        if (offset > LONG_MAX || fseek(file, static_cast<long>(offset), SEEK_SET) != 0) return ESP_FAIL;
        return fread(dst, 1, bytes, file) == bytes ? ESP_OK : ESP_ERR_INVALID_SIZE;
    };
    ApeHeader h = {};
    const auto ret = read_header(read_at, size, h);
    if (ret != ESP_OK) return ret;
    const uint64_t duration = h.samples() * 1000 / h.rate;
    info->flags = MEDIA_TECH_PARSED;
    info->sample_rate_hz = h.rate;
    info->channels = h.channels;
    info->bits_per_sample = h.bits;
    info->total_frames = h.samples();
    info->duration_ms = std::min<uint64_t>(duration, UINT32_MAX);
    info->audio_data_offset = h.audio_start;
    info->metadata_end_offset = h.audio_start;
    if (duration != 0) {
        info->bitrate_kbps = std::min<uint64_t>((h.audio_end - h.audio_start) * 8 / duration, UINT32_MAX);
    }
    return ESP_OK;
}

esp_err_t ape_decoder_open(ApeDecoder *decoder, AudioSource *source)
{
    uint64_t size = 0;
    auto ret = audio_source_size(source, &size);
    if (ret != ESP_OK) return ret;
    void *memory = heap_caps_malloc(sizeof(ApeState), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!memory) return ESP_ERR_NO_MEM;
    auto *s = new (memory) ApeState;
    decoder->state = s;
    s->source = source;
    s->source_pos = UINT64_MAX; // The source may already have been used by a probe.
    const auto read_at = [s](uint64_t offset, void *dst, size_t bytes) {
        return s->read_at(offset, dst, bytes);
    };
    ret = read_header(read_at, size, s->header);
    if (ret == ESP_OK) {
        const auto &h = s->header;
        const size_t bytes = demac_filter_workspace_size(h.compression);
        if (bytes != 0) {
            // Keep large High/Extra-High filter buffers in PSRAM to preserve internal DRAM for Wi-Fi.
            if (bytes <= 8192) {
                s->filters = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            }
            if (!s->filters) s->filters = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!s->filters) s->filters = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            if (!s->filters) ret = ESP_ERR_NO_MEM;
        }
        if (ret == ESP_OK) {
            s->core.fileversion = h.version;
            s->core.compressiontype = h.compression;
            s->core.bps = h.bits;
            s->core.channels = h.channels;
            demac_set_filter_workspace(s->filters);
            uint64_t offset;
            ret = s->start_frame(0, offset);
        }
        if (ret == ESP_OK) {
            decoder->sample_rate_hz = h.rate;
            decoder->channels = h.channels;
            decoder->bits_per_sample = h.bits;
            decoder->total_frames = h.samples();
            ESP_LOGI(TAG, "version=%u compression=%u rate=%lu bits=%u channels=%u frames=%lu",
                h.version, h.compression, (unsigned long)h.rate, h.bits, h.channels,
                (unsigned long)h.frame_count);
        }
    }
    if (ret != ESP_OK) ape_decoder_close(decoder);
    return ret;
}

esp_err_t ape_decoder_read_pcm32(ApeDecoder *decoder, int32_t *out, size_t capacity, size_t *frames)
{
    *frames = 0;
    auto &s = *decoder->state;
    const auto shift = 32 - s.header.bits;
    while (*frames < capacity && decoder->frames_read < decoder->total_frames) {
        if (s.core.blocksdecoded == s.core.currentframeblocks) {
            uint64_t offset;
            const auto ret = s.start_frame(s.frame + 1, offset);
            if (ret != ESP_OK) return ret;
        }
        const auto count = std::min<size_t>(
            std::min(capacity - *frames, size_t(kDecodeFrames)),
            s.core.currentframeblocks - s.core.blocksdecoded);
        const auto ret = s.decode(count);
        if (ret != ESP_OK) return ret;
        const auto *right = s.header.channels == 2 ? s.right : s.left;
        for (size_t i = 0; i < count; ++i) {
            *out++ = static_cast<int32_t>(uint32_t(s.left[i]) << shift);
            *out++ = static_cast<int32_t>(uint32_t(right[i]) << shift);
        }
        *frames += count;
        decoder->frames_read += count;
    }
    return ESP_OK;
}

esp_err_t ape_decoder_seek_frame(ApeDecoder *decoder, uint64_t target, uint64_t *offset)
{
    auto &s = *decoder->state;
    target = std::min(target, decoder->total_frames);
    if (target == decoder->total_frames) {
        *offset = s.header.audio_end;
        decoder->frames_read = target;
        return ESP_OK;
    }

    const uint32_t index = target / s.header.blocks;
    auto ret = s.start_frame(index, *offset);
    if (ret != ESP_OK) return ret;
    for (uint32_t remaining = target % s.header.blocks; remaining != 0;) {
        const auto count = std::min(remaining, uint32_t(kDecodeFrames));
        ret = s.decode(count, true);
        if (ret != ESP_OK) return ret;
        remaining -= count;
    }
    decoder->frames_read = target;
    return ESP_OK;
}

void ape_decoder_close(ApeDecoder *decoder)
{
    if (decoder->state) {
        demac_set_filter_workspace(nullptr);
        heap_caps_free(decoder->state->filters);
        heap_caps_free(decoder->state);
    }
    *decoder = {};
}
