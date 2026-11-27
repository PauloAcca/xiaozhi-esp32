#include "shake_detector.h"
#include "imu_state.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <cmath>

#define TAG "ShakeDetector"

namespace {
// Registros del QMI8658
constexpr uint8_t kRegWhoAmI = 0x00;  // debe valer 0x05
constexpr uint8_t kRegCtrl1 = 0x02;   // 0x40: autoincremento de dirección, little endian
constexpr uint8_t kRegCtrl2 = 0x03;   // 0x25: acelerómetro ±8 g, ~235 Hz
constexpr uint8_t kRegCtrl7 = 0x08;   // 0x01: solo acelerómetro
constexpr uint8_t kRegAxL = 0x35;     // AX_L..AZ_H
constexpr uint8_t kRegReset = 0x60;   // 0xB0: reset por software

constexpr float kLsbPerG = 4096.0f;   // ±8 g en 16 bits
constexpr int kPollMs = 20;           // 50 Hz
constexpr float kStrongG = 1.0f;      // desvío respecto de 1 g que cuenta como "pico"
constexpr int kPeaksNeeded = 4;       // picos dentro de la ventana para considerarlo sacudida
constexpr int64_t kWindowUs = 900 * 1000;
constexpr int64_t kCooldownUs = 7000 * 1000;  // como el HTML: no re-disparar antes de 7 s
}  // namespace

ShakeDetector::ShakeDetector(i2c_master_bus_handle_t bus, std::function<void()> on_shake)
    : bus_(bus), on_shake_(std::move(on_shake)) {}

esp_err_t ShakeDetector::Read(uint8_t reg, uint8_t* data, size_t len) {
    return i2c_master_transmit_receive(dev_, &reg, 1, data, len, 100);
}

esp_err_t ShakeDetector::Write(uint8_t reg, uint8_t value) {
    uint8_t buf[2] = {reg, value};
    return i2c_master_transmit(dev_, buf, sizeof(buf), 100);
}

bool ShakeDetector::Start() {
    for (uint8_t address : {uint8_t{0x6B}, uint8_t{0x6A}}) {
        if (i2c_master_probe(bus_, address, 50) != ESP_OK) {
            continue;
        }
        i2c_device_config_t cfg = {};
        cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        cfg.device_address = address;
        cfg.scl_speed_hz = 400000;
        if (i2c_master_bus_add_device(bus_, &cfg, &dev_) == ESP_OK) {
            break;
        }
    }
    if (dev_ == nullptr) {
        ESP_LOGW(TAG, "QMI8658 not found, shake detection disabled");
        return false;
    }

    uint8_t id = 0;
    if (Read(kRegWhoAmI, &id, 1) != ESP_OK || id != 0x05) {
        ESP_LOGW(TAG, "Unexpected QMI8658 id 0x%02x, shake detection disabled", id);
        i2c_master_bus_rm_device(dev_);
        dev_ = nullptr;
        return false;
    }
    Write(kRegReset, 0xB0);
    vTaskDelay(pdMS_TO_TICKS(30));
    if (Write(kRegCtrl1, 0x40) != ESP_OK || Write(kRegCtrl2, 0x25) != ESP_OK ||
        Write(kRegCtrl7, 0x01) != ESP_OK) {
        ESP_LOGW(TAG, "QMI8658 setup failed, shake detection disabled");
        return false;
    }

    // Prioridad 1: por debajo del audio (2..8) y de la red.
    xTaskCreate(TaskEntry, "shake_detect", 3072, this, 1, &task_);
    ESP_LOGI(TAG, "QMI8658 ready, shake detection on");
    return true;
}

void ShakeDetector::TaskEntry(void* arg) {
    static_cast<ShakeDetector*>(arg)->Run();
}

void ShakeDetector::Run() {
    int64_t peaks[kPeaksNeeded] = {};
    int next = 0;
    int64_t last_shake = -kCooldownUs;

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(kPollMs));
        uint8_t d[6];
        if (Read(kRegAxL, d, sizeof(d)) != ESP_OK) {
            continue;
        }
        float ax = static_cast<int16_t>(d[0] | (d[1] << 8)) / kLsbPerG;
        float ay = static_cast<int16_t>(d[2] | (d[3] << 8)) / kLsbPerG;
        float az = static_cast<int16_t>(d[4] | (d[5] << 8)) / kLsbPerG;
        imu_state::ax.store(ax);
        imu_state::ay.store(ay);
        imu_state::az.store(az);
        imu_state::updated_us.store(esp_timer_get_time());
        float dev = fabsf(sqrtf(ax * ax + ay * ay + az * az) - 1.0f);
        if (dev < kStrongG) {
            continue;
        }

        int64_t now = esp_timer_get_time();
        peaks[next] = now;
        next = (next + 1) % kPeaksNeeded;
        // El más viejo de los últimos kPeaksNeeded picos está en peaks[next].
        bool burst = peaks[next] != 0 && now - peaks[next] <= kWindowUs;
        if (burst && now - last_shake >= kCooldownUs) {
            last_shake = now;
            ESP_LOGI(TAG, "Shake detected (%.1f g)", dev + 1.0f);
            if (on_shake_) {
                on_shake_();
            }
        }
    }
}
