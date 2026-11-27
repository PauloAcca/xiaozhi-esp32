#ifndef FACE_DISPLAY_H
#define FACE_DISPLAY_H

#include "display/lcd_display.h"

#include <lvgl.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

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

    // Pantallas de aviso de reunión (face_reminder.cc): "En 5 min" con barra que se vacía y
    // "¡Empieza ya!". Se pueden llamar desde cualquier tarea. start_us es el inicio en tiempo
    // de esp_timer; place es el lugar ("Google Meet", ...) o vacío.
    void ShowReminder(const std::string& title, int64_t start_us, bool at_start,
                      const std::string& place = "");
    void HideReminder();
    // Tocar la pantalla con el recordatorio puesto (confirma que lo viste).
    void SetOnReminderTouch(std::function<void()> callback) { on_reminder_touch_ = std::move(callback); }

private:
    // El orden importa: FaceForEmotion devuelve estos índices.
    enum class FaceState { Sleep, Wake, Listen, Think, Speak, Happy, Agitated, Dizzy, Sad, Cry, Angry,
                           Idle, Dance };
    // Vida en reposo (face_idle.cc): despierto mirando, jugando o durmiendo un rato.
    enum class Skit { None, Ball, Dance, Plane, Bird, BasketMake, BasketMiss };
    enum class IdlePhase { Awake, Skit, Doze, Invite, Picker, Game };
    // Juegos interactivos (face_game.cc)
    enum class Game { None, Tilt, Penalty };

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
    // Reposo con juegos (face_idle.cc)
    void CreateIdleObjects();
    FaceState UpdateIdle(uint32_t now);           // fase de reposo -> cara a mostrar
    void TweakSkitPose(Pose& p, uint32_t now);    // ajustes de la cara según el juego
    bool SkitTarget(uint32_t now, float& x, float& y);  // dónde mirar (objeto del juego)
    void SkitHeadMotion(uint32_t now, float& face_dx, float& face_dy, float& angle, float& scale);
    void DrawSkit(uint32_t now);
    static bool IsNight();                        // de 0 a 8 h: duerme

    // Pantallas del cubo (face_game.cc y face_reminder.cc): capas opacas de 240x240 que tapan
    // la cara. Una sola cosa importante por pantalla; solo se anima en zonas chicas.
    enum class Screen { None, Remind, RemindNow, Rest, Menu, Penalty, Basket, End };
    struct Screens;                                // widgets de las pantallas (face_game.cc)
    void CreateScreens();
    void DestroyScreens();
    void UpdateScreens(uint32_t now);              // elige la pantalla y la dibuja
    Screen WantedScreen() const;
    void SwitchScreen(Screen next, uint32_t now);
    void DrawRemind(uint32_t now, bool at_start);
    void DrawRest(uint32_t now);                   // descanso (face_rest.cc)
    void BuildRest(lv_obj_t* layer);
    void RestReset();
    void RestStart(int beh);
    int RestStep(float dt, uint32_t now);
    void DrawMenu(uint32_t now);
    void DrawPenalty(uint32_t now);
    void DrawBasket(uint32_t now);
    void DrawEnd(uint32_t now);
    void StartGame(Game game, uint32_t now);
    void EndGame(uint32_t now);
    void UpdateGame(uint32_t now);
    void UpdatePenalty(uint32_t now);
    void Shoot(uint32_t now, float vx, float vy);
    void UpdateBasket(uint32_t now);
    void FinishMatch(uint32_t now);
    void OpenPicker(uint32_t now);
    int PickerHit(int x, int y);                   // 0 = básquet, 1 = fútbol, -1 = afuera
    static void TouchEventCb(lv_event_t* e);
    void OnTouch(lv_event_code_t code, int x, int y);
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

    // Objetos de los juegos de reposo
    lv_obj_t* shadow_ = nullptr;
    lv_obj_t* ball_ = nullptr;
    lv_obj_t* ball_band_ = nullptr;
    lv_obj_t* ball_shine_ = nullptr;
    lv_obj_t* plane_body_ = nullptr;
    lv_obj_t* plane_wing_ = nullptr;
    lv_obj_t* plane_tail_ = nullptr;
    lv_obj_t* plane_light_ = nullptr;
    lv_obj_t* plane_window_[3] = {};
    lv_obj_t* trail_[6] = {};
    lv_obj_t* bird_body_ = nullptr;
    lv_obj_t* bird_head_ = nullptr;
    lv_obj_t* bird_beak_ = nullptr;
    lv_obj_t* bird_eye_ = nullptr;
    lv_obj_t* bird_wing_[2] = {};
    lv_obj_t* note_head_[3] = {};
    lv_obj_t* note_stem_[3] = {};
    lv_obj_t* note_flag_[3] = {};
    lv_obj_t* hoop_pole_ = nullptr;
    lv_obj_t* hoop_board_ = nullptr;
    lv_obj_t* hoop_square_ = nullptr;
    lv_obj_t* hoop_rim_ = nullptr;
    lv_obj_t* hoop_net_[4] = {};
    int ball_style_ = -1;            // 0 = playa, 1 = básquet, 2 = fútbol

    // ---- Juegos y pantallas ----
    Screens* scr_ = nullptr;
    Screen screen_ = Screen::None;
    Game game_ = Game::None;
    Game last_game_ = Game::Penalty;
    uint32_t next_invite_ = 0;       // cuándo volver a invitar a jugar
    uint32_t invite_start_ = 0;
    uint32_t game_start_ = 0;
    uint32_t game_end_ = 0;          // fin del cierre de la pantalla de resultado
    uint32_t last_game_tick_ = 0;
    int score_ = 0;
    bool game_over_ = false;         // el partido terminó: se ve "Fin del partido"
    // táctil
    bool touching_ = false;
    int press_x_ = 0, press_y_ = 0, touch_x_ = 0, touch_y_ = 0;
    // selector
    uint32_t pick_start_ = 0;
    uint32_t pick_chosen_at_ = 0;
    int pick_choice_ = -1;
    int pick_pressed_ = -1;

    IdlePhase idle_phase_ = IdlePhase::Awake;
    Skit skit_ = Skit::None;
    Skit last_skit_ = Skit::None;
    uint32_t idle_phase_until_ = 0;
    uint32_t idle_since_ = 0;        // desde cuándo está en reposo
    uint32_t skit_start_ = 0;
    uint32_t skit_len_ = 0;
    bool skit_flip_ = false;         // dirección del avión/pájaro
    bool in_idle_ = false;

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

    // ---- Recordatorio de reunión ----
    std::mutex reminder_mutex_;                // protege reminder_title_ y reminder_place_
    std::string reminder_title_;
    std::string reminder_place_;
    std::atomic<int64_t> reminder_start_us_{0};
    std::atomic<bool> reminder_at_start_{false};
    std::atomic<bool> reminder_on_{false};
    std::atomic<uint32_t> reminder_version_{0};
    uint32_t reminder_shown_version_ = 0;
    std::function<void()> on_reminder_touch_;
};

#endif  // FACE_DISPLAY_H
