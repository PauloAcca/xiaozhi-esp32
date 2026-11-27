#ifndef SHAKE_DETECTOR_H
#define SHAKE_DETECTOR_H

#include <driver/i2c_master.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <functional>

// Detecta sacudidas con el acelerómetro QMI8658 de la placa (bus I2C compartido con el
// codec). Corre en una tarea propia de prioridad baja y llama a on_shake desde esa tarea.
class ShakeDetector {
public:
    ShakeDetector(i2c_master_bus_handle_t bus, std::function<void()> on_shake);
    bool Start();

private:
    static void TaskEntry(void* arg);
    void Run();
    esp_err_t Read(uint8_t reg, uint8_t* data, size_t len);
    esp_err_t Write(uint8_t reg, uint8_t value);

    i2c_master_bus_handle_t bus_;
    i2c_master_dev_handle_t dev_ = nullptr;
    std::function<void()> on_shake_;
    TaskHandle_t task_ = nullptr;
};

#endif  // SHAKE_DETECTOR_H
