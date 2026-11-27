#ifndef IMU_STATE_H
#define IMU_STATE_H

#include <atomic>
#include <cstdint>

// Última lectura del acelerómetro (en g), para los juegos de inclinación.
// La escribe ShakeDetector (50 Hz) y la lee la cara (tarea de LVGL).
namespace imu_state {
inline std::atomic<float> ax{0.0f};
inline std::atomic<float> ay{0.0f};
inline std::atomic<float> az{1.0f};
inline std::atomic<int64_t> updated_us{0};
}  // namespace imu_state

#endif  // IMU_STATE_H
