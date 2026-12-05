#include "wifi_board.h"
#include "codecs/box_audio_codec.h"
#include "display/lcd_display.h"
#include "face_display.h"
#include "shake_detector.h"
#include "calendar_reminders.h"
#if __has_include("calendar_secret.h")
#include "calendar_secret.h"  // CALENDAR_REMINDERS_URL (no se versiona: lleva la clave)
#endif
#include "system_reset.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "mcp_server.h"

#include <esp_log.h>
#include "i2c_device.h"
#include <driver/i2c_master.h>
#include <wifi_station.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>

#include <esp_timer.h>

#include "power_save_timer.h"
#include "assets/lang_config.h"

#include <esp_lcd_touch_cst816s.h>
#include <esp_lvgl_port.h>
#include "driver/gpio.h"

#include "iot_button.h"

#include "power_manager.h"
#include "esp_ota_ops.h"
#include "lip_sync.h"
#include <driver/usb_serial_jtag.h>

#include <algorithm>
#include <cmath>
#include <vector>

#define TAG "waveshare_esp32_s3_touch_lcd_1_54"

// Codec de la placa que además mide el volumen de lo que sale por el parlante, en tramos
// de 20 ms, para que la boca de la cara siga lo que está diciendo.
class LipSyncCodec : public BoxAudioCodec {
public:
    using BoxAudioCodec::BoxAudioCodec;

    // Volumen del micrófono (primer canal), para que las barras de "escuchando" sigan la voz.
    bool InputData(std::vector<int16_t>& data) override {
        bool ok = BoxAudioCodec::InputData(data);
        if (ok && !data.empty()) {
            size_t stride = std::max(1, input_channels());
            float acc = 0;
            size_t n = 0;
            for (size_t i = 0; i < data.size(); i += stride, n++) {
                float v = data[i];
                acc += v * v;
            }
            float rms = sqrtf(acc / n);
            float db = rms > 1.0f ? 20.0f * log10f(rms / 32768.0f) : -90.0f;
            float level = (db + 58.0f) / 30.0f;  // -58 dBFS silencio, -28 dBFS voz fuerte
            lip_sync::mic.store(level < 0 ? 0 : (level > 1 ? 1 : level));
            lip_sync::mic_us.store(esp_timer_get_time());
        }
        return ok;
    }

    void OutputData(std::vector<int16_t>& data) override {
        const size_t chunk = std::max(1, output_sample_rate() / 50);  // 20 ms
        if (data.size() <= chunk) {
            Measure(data.data(), data.size());
            AudioCodec::OutputData(data);
            return;
        }
        for (size_t off = 0; off < data.size(); off += chunk) {
            size_t n = std::min(chunk, data.size() - off);
            piece_.assign(data.begin() + off, data.begin() + off + n);
            Measure(piece_.data(), n);
            AudioCodec::OutputData(piece_);
        }
    }

private:
    std::vector<int16_t> piece_;

    static void Measure(const int16_t* s, size_t n) {
        if (n == 0) {
            return;
        }
        float acc = 0;
        for (size_t i = 0; i < n; i++) {
            float v = s[i];
            acc += v * v;
        }
        float rms = sqrtf(acc / n);
        float db = rms > 1.0f ? 20.0f * log10f(rms / 32768.0f) : -90.0f;
        // -45 dBFS o menos = boca cerrada, -15 dBFS o más = bien abierta
        float open = (db + 45.0f) / 30.0f;
        open = open < 0 ? 0 : (open > 1 ? 1 : open);
        lip_sync::open.store(open);
        lip_sync::updated_us.store(esp_timer_get_time());
    }
};

class CustomButton: public Button{
public:
    void OnPressDownDel(void) {
        if (button_handle_ == nullptr) {
            return;
        }
        on_press_down_ = NULL;
        iot_button_unregister_cb(button_handle_, BUTTON_PRESS_DOWN, nullptr);
    }
    void OnPressUpDel(void) {
        if (button_handle_ == nullptr) {
            return;
        }
        on_press_up_ = NULL;
        iot_button_unregister_cb(button_handle_, BUTTON_PRESS_UP, nullptr);
    }
};



class CustomBoard : public WifiBoard {
private:
    CustomButton pwr_button_;
    CustomButton volume_up_button_;
    CustomButton volume_down_button_;
    i2c_master_bus_handle_t i2c_bus_;
    LcdDisplay* display_;
    ShakeDetector* shake_detector_ = nullptr;
    CalendarReminders* calendar_reminders_ = nullptr;
    PowerManager* power_manager_ = nullptr;
    PowerSaveTimer* power_save_timer_ = nullptr;

    void InitializePowerManager() {
        power_manager_ = new PowerManager(BATTERY_CHARGING_PIN, BATTERY_ADC_PIN, BATTERY_EN_PIN);
        power_manager_->PowerON();
    }

    void InitializePowerSaveTimer() {
        power_save_timer_ = new PowerSaveTimer(-1, 60, 300);
        power_save_timer_->OnEnterSleepMode([this]() {
            auto display = GetDisplay();
            display->SetChatMessage("system", "");
            display->SetEmotion("sleepy");
            GetBacklight()->SetBrightness(20);
        });
        power_save_timer_->OnExitSleepMode([this]() {
            auto display = GetDisplay();
            display->SetChatMessage("system", "");
            display->SetEmotion("neutral");
            GetBacklight()->RestoreBrightness();
        });
        power_save_timer_->OnShutdownRequest([this]() {
            power_manager_->PowerOff();
        });
        power_save_timer_->SetEnabled(true);
    }

    void InitializeI2c() {
        // Initialize I2C peripheral
        i2c_master_bus_config_t i2c_bus_cfg = {
            .i2c_port = (i2c_port_t)0,
            .sda_io_num = AUDIO_CODEC_I2C_SDA_PIN,
            .scl_io_num = AUDIO_CODEC_I2C_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags = {
                .enable_internal_pullup = 1,
            },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &i2c_bus_));
    }
    
    void InitializeSpi() {
        ESP_LOGI(TAG, "Initialize QSPI bus");
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_MOSI_PIN;
        buscfg.miso_io_num = DISPLAY_MISO_PIN;
        buscfg.sclk_io_num = DISPLAY_CLK_PIN;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeTouch()
    {
        esp_err_t ret = ESP_OK;
        esp_lcd_touch_handle_t touch_handle;

        esp_lcd_panel_io_handle_t tp_io_handle = NULL;

        esp_lcd_panel_io_i2c_config_t tp_io_config = {};
        tp_io_config.dev_addr = ESP_LCD_TOUCH_IO_I2C_CST816S_ADDRESS;
        tp_io_config.scl_speed_hz = 100000;
        tp_io_config.control_phase_bytes = 1;
        tp_io_config.dc_bit_offset = 0;
        tp_io_config.lcd_cmd_bits = 8;
        tp_io_config.lcd_param_bits = 0;
        tp_io_config.flags.disable_control_phase = 1;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(i2c_bus_, &tp_io_config, &tp_io_handle));

        esp_lcd_touch_config_t tp_cfg = {
            .x_max = DISPLAY_WIDTH,
            .y_max = DISPLAY_HEIGHT,
            .rst_gpio_num = TOOUCH_RST_PIN,
            .int_gpio_num = TOOUCH_INT_PIN,
            .flags = {
                .swap_xy = 0,
                .mirror_x = 0,
                .mirror_y = 0,
            },
        };
        ESP_LOGI(TAG, "Initialize touch controller CST816");
        ret = esp_lcd_touch_new_i2c_cst816s(tp_io_handle, &tp_cfg, &touch_handle);
        if (ret == ESP_OK)
        {
            const lvgl_port_touch_cfg_t touch_cfg = {
                .disp = lv_display_get_default(), 
                .handle = touch_handle,
            };
            lvgl_port_add_touch(&touch_cfg);
            ESP_LOGI(TAG, "Touch panel initialized successfully");
        }
    }

    void InitializeLcdDisplay() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;
        // 液晶屏控制IO初始化
        ESP_LOGI(TAG, "Install panel IO");
        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = DISPLAY_SPI_MODE;
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io));


        // 初始化液晶屏驱动芯片
        ESP_LOGI(TAG, "Install LCD driver");
        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = DISPLAY_RST_PIN;
        panel_config.rgb_ele_order = DISPLAY_RGB_ORDER;
        panel_config.bits_per_pixel = 16;

        ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io, &panel_config, &panel));
         
       
        esp_lcd_panel_reset(panel);
 
        esp_lcd_panel_init(panel);
        esp_lcd_panel_invert_color(panel, DISPLAY_INVERT_COLOR);
        esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY);
        esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);

        
        display_ = new FaceDisplay(panel_io, panel,
                                    DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY
                                    );
    }

    void InitializeButtons() {

        pwr_button_.OnPressUp([this]() {
            pwr_button_.OnClick([this]() {
                auto& app = Application::GetInstance();
                app.ToggleChatState();
            });
            pwr_button_.OnLongPress([this]() {
                printf("Power button long press\n");
                // gpio_set_level(BATTERY_EN_PIN, 0);
                if (power_manager_ != nullptr){
                    power_manager_->PowerOff();
                }
            });

            pwr_button_.OnDoubleClick([this]() {
                static uint8_t brightness_last = 0;
                auto backlight = Board::GetInstance().GetBacklight();
                if (backlight->brightness() == 0) {
                    brightness_last = 0;
                    if (brightness_last == 0) {
                        backlight->SetBrightness(50, true);
                    } else {
                        backlight->SetBrightness(brightness_last, true);
                    }
                } else {
                    brightness_last = backlight->brightness();
                    backlight->SetBrightness(0);
                }
            });
            pwr_button_.OnMultipleClick([this]() {
                EnterWifiConfigMode();
            }, 3);
            pwr_button_.OnPressUpDel();
        });

        volume_up_button_.OnClick([this]() {
            auto codec = Board::GetInstance().GetAudioCodec();
            auto volume = codec->output_volume() + 10;
            if (volume > 100) {
                volume = 100;
            }
            codec->SetOutputVolume(volume);
            GetDisplay()->ShowNotification(Lang::Strings::VOLUME + std::to_string(volume/10));
        });

        volume_up_button_.OnLongPress([this]() {
            Board::GetInstance().GetAudioCodec()->SetOutputVolume(100);
            GetDisplay()->ShowNotification(Lang::Strings::MAX_VOLUME);
        });

        volume_down_button_.OnClick([this]() {
            auto codec = Board::GetInstance().GetAudioCodec();
            auto volume = codec->output_volume() - 10;
            if (volume < 0) {
                volume = 0;
            }
            codec->SetOutputVolume(volume);
            GetDisplay()->ShowNotification(Lang::Strings::VOLUME + std::to_string(volume/10));
        });

        volume_down_button_.OnLongPress([this]() {
            Board::GetInstance().GetAudioCodec()->SetOutputVolume(0);
            GetDisplay()->ShowNotification(Lang::Strings::MUTED);
        });

#if CONFIG_USE_DEVICE_AEC
        volume_down_button_.OnDoubleClick([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateIdle) {
                app.SetAecMode(app.GetAecMode() == kAecOff ? kAecOnDeviceSide : kAecOff);
            }
        });
#endif
    }

    // 初始化工具
    void InitializeTools() {
        auto &mcp_server = McpServer::GetInstance();
        mcp_server.AddTool("self.system.reconfigure_wifi",
            "Reboot the device and enter WiFi configuration mode.\n"
            "**CAUTION** You must ask the user to confirm this action.",
            PropertyList(), [this](const PropertyList& properties) {
                EnterWifiConfigMode();
                return true;
            });
    }

public:
    CustomBoard() :
        pwr_button_(PWR_BUTTON_GPIO),
        volume_up_button_(VOLUME_UP_BUTTON_GPIO),
        volume_down_button_(VOLUME_DOWN_BUTTON_GPIO) {
        InitializePowerManager();
        InitializePowerSaveTimer();
        InitializeI2c();
        InitializeSpi();
        InitializeLcdDisplay();
        InitializeTouch();
        InitializeButtons();
        InitializeTools();
        InitializeShakeDetector();
        InitializeCalendarReminders();
        GetBacklight()->RestoreBrightness();
    }

    // Sacudir el cubo (IMU QMI8658): cara agitada y después mareada; despierta la pantalla.
    void InitializeShakeDetector() {
        shake_detector_ = new ShakeDetector(i2c_bus_, [this]() {
            static_cast<FaceDisplay*>(display_)->OnShake();
            if (power_save_timer_ != nullptr) {
                power_save_timer_->WakeUp();
            }
        });
        shake_detector_->Start();
    }

    // Recordatorios de Google Calendar (5 min antes y al empezar). Ver recordatorios/LEEME.md.
    void InitializeCalendarReminders() {
#ifdef CALENDAR_REMINDERS_URL
        auto face = static_cast<FaceDisplay*>(display_);
        CalendarReminders::Hooks hooks;
        hooks.wake = [this]() {
            if (power_save_timer_ != nullptr) {
                power_save_timer_->WakeUp();  // sacar la pantalla del modo atenuado
            }
        };
        hooks.show = [face](const std::string& title, int64_t start_us, bool at_start,
                            const std::string& place) {
            face->ShowReminder(title, start_us, at_start, place);
        };
        hooks.hide = [face]() { face->HideReminder(); };
        calendar_reminders_ = new CalendarReminders(CALENDAR_REMINDERS_URL, std::move(hooks));
        face->SetOnReminderTouch([this]() { calendar_reminders_->Confirm("toque"); });
        calendar_reminders_->RegisterTools();
        calendar_reminders_->Start();
#else
        ESP_LOGW(TAG, "Calendar reminders off: no calendar_secret.h");
#endif
    }

    virtual AudioCodec* GetAudioCodec() override {
       static LipSyncCodec audio_codec(
            i2c_bus_, 
            AUDIO_INPUT_SAMPLE_RATE, 
            AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_MCLK, 
            AUDIO_I2S_GPIO_BCLK, 
            AUDIO_I2S_GPIO_WS, 
            AUDIO_I2S_GPIO_DOUT, 
            AUDIO_I2S_GPIO_DIN,
            AUDIO_CODEC_PA_PIN, 
            AUDIO_CODEC_ES8311_ADDR, 
            AUDIO_CODEC_ES7210_ADDR,
            true);  // ganancia del ES7210 por defecto (30 dB): con más, el parlante satura el
                    // micrófono dentro de la carcasa, el AEC no lo cancela y el servidor corta
                    // las respuestas. La sensibilidad para la wake word se da en reposo (AFE).
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }
    
    virtual Backlight* GetBacklight() override {
        static PwmBacklight backlight(DISPLAY_BACKLIGHT_PIN, DISPLAY_BACKLIGHT_OUTPUT_INVERT);
        return &backlight;
    }

    virtual bool GetBatteryLevel(int &level, bool& charging, bool& discharging) override {
        // ¿Tiene alimentación externa? El pin del cargador solo avisa mientras carga: con la
        // batería llena y el USB enchufado parecía "a batería" y se apagaba a los 5 min.
        // Se suma: conectado a una compu (USB con datos) o batería al tope (>= 4.12 V, con
        // histéresis), que es lo que pasa en un cargador de pared con la batería llena.
        static int last_external = -1;
        static bool high_voltage = false;
        charging = power_manager_->IsCharging();
        float volts = power_manager_->GetBatteryVoltage();
        if (volts > 0) {
            high_voltage = high_voltage ? volts >= 4.08f : volts >= 4.12f;
        }
        bool external = charging || usb_serial_jtag_is_connected() || high_voltage;
        discharging = !external;
        if (static_cast<int>(external) != last_external) {
            // Con alimentación externa: ni se atenúa ni se apaga solo.
            power_save_timer_->SetEnabled(!external);
            if (external) {
                power_save_timer_->WakeUp();
            }
            ESP_LOGI(TAG, "External power: %s (charging=%d, usb=%d, %.2f V)",
                     external ? "yes" : "no", charging, usb_serial_jtag_is_connected(), volts);
            last_external = external;
        }

        level = power_manager_->GetBatteryLevel();
        return true;
    }

    virtual void SetPowerSaveLevel(PowerSaveLevel level) override {
        if (level != PowerSaveLevel::LOW_POWER) {
            power_save_timer_->WakeUp();
        }
        WifiBoard::SetPowerSaveLevel(level);
    }
};

DECLARE_BOARD(CustomBoard);
