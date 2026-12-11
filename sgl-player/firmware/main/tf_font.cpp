#include "tf_font.h"

#include <atomic>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "storage_io.h"

namespace {
constexpr char kTag[] = "tf_font";
constexpr char kPath[] = "/sdcard/unicode_outlines.bin";
constexpr size_t kPageBytes = 4096;
constexpr int64_t kRetryUs = 32000;

std::atomic<int> font_fd{-1};
uint8_t *page_buffer;
// Set by the scan task before publishing font_fd. From then on, only the UI
// task reads the file or uses the buffer and retry state.
int64_t retry_at;
bool was_ready;
}

void tf_font_open(const uint8_t *embedded, size_t embedded_bytes, size_t file_bytes)
{
    StorageSdLockGuard lock;
    if (!lock) return;
    const int fd = open(kPath, O_RDONLY);
    if (fd < 0) {
        ESP_LOGW(kTag, "Cannot open %s. Using the built-in UI font", kPath);
        return;
    }

    struct stat info;
    if (fstat(fd, &info) != 0 || info.st_size != static_cast<off_t>(file_bytes)) {
        ESP_LOGW(kTag, "Font size does not match firmware: %s", kPath);
        close(fd);
        return;
    }

    auto *buffer = static_cast<uint8_t *>(heap_caps_malloc(kPageBytes,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    if (!buffer) {
        ESP_LOGW(kTag, "Cannot allocate font read buffer");
        close(fd);
        return;
    }

    // Compare the complete index and the embedded fallback once before the
    // catalog scan. A mismatched card file could otherwise map to wrong glyphs.
    for (size_t offset = 0; offset < embedded_bytes;) {
        const size_t remaining = embedded_bytes - offset;
        const size_t chunk = remaining < kPageBytes ? remaining : kPageBytes;
        if (read(fd, buffer, chunk) != static_cast<ssize_t>(chunk) ||
            std::memcmp(buffer, embedded + offset, chunk) != 0) {
            ESP_LOGW(kTag, "Font data does not match firmware: %s", kPath);
            heap_caps_free(buffer);
            close(fd);
            return;
        }
        offset += chunk;
    }

    page_buffer = buffer;
    font_fd.store(fd, std::memory_order_release);
    ESP_LOGI(kTag, "Opened %s (%u bytes), page buffer %u bytes", kPath,
             static_cast<unsigned>(file_bytes), static_cast<unsigned>(kPageBytes));
}

const uint8_t *tf_font_read_page(uint32_t offset, size_t bytes)
{
    const int fd = font_fd.load(std::memory_order_acquire);
    if (fd < 0 || retry_at || bytes > kPageBytes) return nullptr;
    StorageSdLockGuard lock(0);
    if (!lock) {
        // Audio or a catalog read already owns the card. Give it the bus and
        // request a repaint once the lock is available again.
        retry_at = esp_timer_get_time() + kRetryUs;
        return nullptr;
    }

    if (lseek(fd, offset, SEEK_SET) == static_cast<off_t>(offset) &&
        read(fd, page_buffer, bytes) == static_cast<ssize_t>(bytes)) {
        return page_buffer;
    }
    ESP_LOGW(kTag, "Font page read failed at 0x%lx. Using cached glyphs and built-in UI font",
             static_cast<unsigned long>(offset));
    font_fd.store(-1, std::memory_order_release);
    close(fd);
    heap_caps_free(page_buffer);
    page_buffer = nullptr;
    return nullptr;
}

bool tf_font_redraw_due(void)
{
    const bool ready = font_fd.load(std::memory_order_acquire) >= 0;
    if (ready != was_ready) {
        was_ready = ready;
        retry_at = 0;
        return ready;
    }
    if (!ready || !retry_at || esp_timer_get_time() < retry_at) return false;

    StorageSdLockGuard lock(0);
    if (!lock) {
        retry_at = esp_timer_get_time() + kRetryUs;
        return false;
    }
    retry_at = 0;
    return true;
}
