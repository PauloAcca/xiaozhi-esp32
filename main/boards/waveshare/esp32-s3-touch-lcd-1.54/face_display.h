#ifndef FACE_DISPLAY_H
#define FACE_DISPLAY_H

#include "display/lcd_display.h"

#include <lvgl.h>
#include <atomic>

// Cara "v2" dibujada con objetos LVGL (sin imágenes) que reemplaza al emoji del firmware.
// Toda la animación corre en un lv_timer dentro de la tarea de LVGL (prioridad baja), así
// que nunca bloquea el audio ni la detección de la wake word. Solo se redibuja lo que cambia.
class FaceDisplay : public SpiLcdDisplay {
public:
    FaceDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel, int width,
                int height, int offset_x, int offset_y, bool mirror_x, bool mirror_y,
                bool swap_xy);
    ~FaceDisplay();

    void SetupUI() override;
    bool SetEmotion(const char* emotion) override;
    void SetChatMessage(const char* role, const char* content) override;

    // Llamado desde la tarea del acelerómetro: agitado y después mareado.
    void OnShake();

private:
    // El orden importa: FaceForEmotion devuelve estos índices.
    enum class FaceState { Sleep, Wake, Listen, Think, Speak, Happy, Agitated, Dizzy, Sad, Cry, Angry };

    // Geometría, visibilidad y "cantidad" de cada animación para un estado (px de pantalla).
    // Al cambiar de estado se interpola entre poses, así todo transiciona suave.
    struct Pose {
        float eye_w, eye_h, eye_top, eye_radius, eye_opa;
        float arc_opa;                 // ojos en arco (contento)
        float spiral_opa;              // ojos en espiral (mareado)
        float pupil, pupil_opa;
        float brow_y, brow_l_dy, brow_r_dy, brow_l_rot, brow_r_rot, brow_opa;
        float cheek_opa;
        float mouth_w, mouth_h, mouth_opa;
        float smile_opa;
        float tilt;                    // 1 = rotate(-3deg)
        float zz_opa, eq_opa, dots_opa, star_opa;
        float look_amt, squash_amt, bob_amt, talk_amt, brow_wave_amt;
        float shake_amt, sway_amt, wobble_amt;
        float pupil_dy;                // pupilas mirando abajo (triste)
        float frown_opa;               // boca en arco hacia abajo
        float tear_opa;                // lágrimas (llorando)
        float lid_opa, lid_rot;        // párpado en diagonal (enojado)
    };

    static void TimerCb(lv_timer_t* timer);
    void Tick();
    FaceState PickState(uint32_t now);
    void EnterState(FaceState state, uint32_t now);
    static Pose PoseFor(FaceState state);
    static Pose Blend(const Pose& a, const Pose& b, float geom_t, float fade_t);
    // La misma expresión, pero hablando (boca que se mueve, sin sonrisa/arco fijo).
    static Pose TalkOverlay(const Pose& p, FaceState state);
    void ApplyPose(const Pose& pose, float blink, uint32_t now);
    lv_obj_t* MakeBox(lv_obj_t* parent, uint32_t color);
    lv_obj_t* MakeArc(lv_obj_t* parent, int start_angle, int end_angle, float width);

    lv_obj_t* face_ = nullptr;
    lv_obj_t* eye_[2] = {};
    lv_obj_t* pupil_[2] = {};
    lv_obj_t* arc_eye_[2] = {};
    lv_obj_t* spiral_out_[2] = {};
    lv_obj_t* spiral_in_[2] = {};
    lv_obj_t* brow_[2] = {};
    lv_obj_t* cheek_[2] = {};
    lv_obj_t* mouth_ = nullptr;
    lv_obj_t* smile_ = nullptr;
    lv_obj_t* frown_ = nullptr;
    lv_obj_t* tears_[2] = {};
    lv_obj_t* lids_[2] = {};
    lv_obj_t* zz_[2] = {};
    lv_obj_t* eq_[5] = {};
    lv_obj_t* dots_[3] = {};
    lv_obj_t* stars_[3] = {};
    lv_obj_t* ring_ = nullptr;
    lv_timer_t* timer_ = nullptr;

    FaceState state_ = FaceState::Sleep;
    bool was_asleep_ = true;
    Pose from_{};
    Pose current_{};
    uint32_t state_since_ = 0;
    uint32_t wake_since_ = 0;
    uint32_t wake_until_ = 0;
    uint32_t next_blink_ = 0;
    uint32_t blink_until_ = 0;
    uint32_t double_blink_at_ = 0;
    int last_ds_ = -1;        // último DeviceState visto
    float talk_mix_ = 0;      // 0 = expresión quieta, 1 = la misma expresión hablando
    float mouth_env_ = 0;     // apertura de la boca según el audio real (0..1), suavizada
    // "Vida" al charlar: énfasis de la voz, mirada, movimiento de cabeza, parpadeo en pausas
    float speech_slow_ = 0;   // promedio lento de la voz, para detectar énfasis
    float emph_ = 0;          // 1 al acentuar una palabra, decae enseguida
    uint32_t last_emph_ = 0;
    uint32_t quiet_since_ = 0;
    uint32_t last_blink_ = 0;
    float alive_ = 0;         // cuánto se mueven cabeza y mirada (0 dormido, 1 hablando)
    float head_amt_ = 0;      // balanceo de cabeza (0 mientras reproduce audio)
    uint32_t period_ = 33;    // período actual del timer de animación (ms)
    float gaze_x_ = 0, gaze_y_ = 0, gaze_tx_ = 0, gaze_ty_ = 0;
    uint32_t next_gaze_ = 0;

    // Escritos desde otras tareas, leídos en la tarea de LVGL.
    std::atomic<int> emotion_face_{-1};       // FaceState de la emoción, -1 = ninguna
    std::atomic<uint32_t> emotion_until_{0};
    std::atomic<bool> emotion_hold_{false};    // la emoción dura mientras el cubo habla
    std::atomic<uint32_t> emotion_set_at_{0};  // cuándo se aplicó la emoción actual
    std::atomic<int> pending_face_{-1};        // emoción que espera a que pase el mínimo
    std::atomic<bool> user_spoke_{false};      // ya llegó la transcripción -> pensando
    std::atomic<uint32_t> shake_at_{0};        // 0 = sin sacudida en curso
};

#endif  // FACE_DISPLAY_H
