#pragma once

#include <cstddef>
#include <cstdint>

#if SGL_BT_TX_DIAGNOSTICS
void bt_tx_probe_set_streaming(bool streaming);
void bt_tx_probe_pcm(const uint8_t *data, size_t supplied, size_t requested, size_t remaining);
void bt_tx_probe_log();
#else
inline void bt_tx_probe_set_streaming(bool) {}
inline void bt_tx_probe_pcm(const uint8_t *, size_t, size_t, size_t) {}
inline void bt_tx_probe_log() {}
#endif
