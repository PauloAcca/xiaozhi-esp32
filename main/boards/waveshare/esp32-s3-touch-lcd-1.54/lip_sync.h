#ifndef LIP_SYNC_H
#define LIP_SYNC_H

#include <atomic>
#include <cstdint>

// Nivel del audio que sale al parlante, para que la boca de la cara lo siga.
// Lo escribe el codec (tarea de audio) y lo lee la cara (tarea de LVGL).
namespace lip_sync {
inline std::atomic<float> open{0.0f};          // 0 = boca cerrada, 1 = bien abierta
inline std::atomic<int64_t> updated_us{0};
inline std::atomic<float> mic{0.0f};           // volumen de la voz que entra por el micrófono, 0..1
inline std::atomic<int64_t> mic_us{0};     // esp_timer_get_time() de la última medición
}  // namespace lip_sync

#endif  // LIP_SYNC_H
