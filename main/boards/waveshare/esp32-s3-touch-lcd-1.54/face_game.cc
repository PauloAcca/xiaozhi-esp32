// Juegos interactivos de la cara (en reposo):
//  - Invitación: "¿Jugamos?" con un sonido; se acepta tocando la pantalla.
//  - Embocala: la pelota rueda según la inclinación del cubo (IMU) hasta meterla en el aro,
//    con la cara mirando desde el fondo.
//  - Penales: se patea deslizando el dedo hacia arriba; la cara ataja de arquero.

#include "face_display.h"

#include "application.h"
#include "assets/lang_config.h"
#include "imu_state.h"

#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <algorithm>
#include <cmath>

#define TAG "FaceGame"

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kScreen = 240;

// Embocala
constexpr uint32_t kTiltGameMs = 40000;
constexpr float kRingR = 22;            // radio del aro visto desde arriba
constexpr float kTiltAccel = 1100;      // px/s² por g de inclinación
constexpr float kDeadZone = 0.015f;     // g
// Sensor: +y apunta al borde de arriba de la pantalla (medido con el cubo parado). Si la
// pelota fuera al revés en las dos direcciones, cambiar este signo (+x = derecha o izquierda).
constexpr float kSensorXRight = -1.0f;  // medido: inclinar a la derecha sube ax -> +x = izquierda

// Penales
constexpr int kShots = 5;
constexpr float kGoalL = 22, kGoalR = 218, kGoalTop = 18, kGoalLine = 96;  // arco grande
constexpr float kBallStartY = 205;
constexpr float kKeeperY = 58;
constexpr float kKeeperScale = 0.36f;

float Clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
float Clamp(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
float Lerp(float a, float b, float t) { return a + (b - a) * t; }
float Smooth(float t) { t = Clamp01(t); return t * t * (3 - 2 * t); }
float EaseOut(float t) { t = Clamp01(t); return 1 - (1 - t) * (1 - t); }
float W(uint32_t t, float a, float b) { return Clamp01((static_cast<float>(t) - a) / (b - a)); }
int Px(float v) { return static_cast<int>(lroundf(v)); }
float Rand(float a, float b) { return a + (b - a) * ((esp_random() % 10000) / 10000.0f); }

void Show(lv_obj_t* obj, float opa) {
    lv_opa_t o = static_cast<lv_opa_t>(Clamp01(opa) * 255.0f + 0.5f);
    if (o == LV_OPA_TRANSP) {
        if (!lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if (lv_obj_get_style_opa(obj, LV_PART_MAIN) != o) lv_obj_set_style_opa(obj, o, 0);
}
void Hide(lv_obj_t* obj) { Show(obj, 0); }

void Place(lv_obj_t* obj, float cx, float cy, float w, float h) {
    int iw = std::max(1, Px(w));
    int ih = std::max(1, Px(h));
    lv_obj_set_size(obj, iw, ih);
    lv_obj_set_pos(obj, Px(cx - iw / 2.0f), Px(cy - ih / 2.0f));
}

lv_obj_t* Part(lv_obj_t* parent, uint32_t color, int radius) {
    lv_obj_t* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                       LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    return obj;
}

// Selector: dos tarjetas
constexpr float kCardW = 96, kCardH = 96, kCardY = 146;
constexpr float kCardX[2] = {64, 176};
constexpr uint32_t kCardBg = 0x161d25, kCardBgPressed = 0x1e2731, kCardBorder = 0x2a3540;
constexpr uint32_t kAccent[2] = {0xff8a3c, 0x3ddc84};  // Embocala, Penales
constexpr uint32_t kPickerTimeoutMs = 12000;
constexpr uint32_t kPickOutMs = 380;

void SetScale(lv_obj_t* obj, float scale) {
    int v = Px(256 * scale);
    if (lv_obj_get_style_transform_scale_x(obj, LV_PART_MAIN) != v) {
        lv_obj_set_style_transform_scale(obj, v, 0);
    }
}

lv_obj_t* Child(lv_obj_t* parent, uint32_t color, int radius, int x, int y, int w, int h) {
    lv_obj_t* o = Part(parent, color, radius);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    return o;
}

void PlaySoundAsync(const std::string_view& sound) {
    Application::GetInstance().Schedule([sound]() {
        Application::GetInstance().PlaySound(sound);
    });
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Objetos y táctil

void FaceDisplay::CreateGameObjects() {
    // Penales: línea del área, red, palos y travesaño (detrás de la cara-arquero no: la cara
    // se dibuja antes, así que el arco queda adelante como corresponde a un arco "al fondo").
    box_line_ = Part(face_, 0xffffff, 1);
    for (auto& n : goal_net_) {
        n = Part(face_, 0xcfd8e3, 0);
    }
    for (auto& p : goal_post_) {
        p = Part(face_, 0xffffff, 2);
    }
    goal_bar_ = Part(face_, 0xffffff, 2);
    // El arco va al fondo: el arquero (la cara) se dibuja adelante.
    lv_obj_move_to_index(goal_bar_, 0);
    for (auto* p : goal_post_) lv_obj_move_to_index(p, 0);
    for (auto* n : goal_net_) lv_obj_move_to_index(n, 0);
    lv_obj_move_to_index(box_line_, 0);

    // Embocala: aro visto desde arriba (tablero, red y aro naranja).
    ring_board_ = Part(face_, 0xe6eef6, 2);
    ring_net_ = Part(face_, 0x3a4654, LV_RADIUS_CIRCLE);
    hoop_top_ = Part(face_, 0x000000, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_opa(hoop_top_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(hoop_top_, lv_color_hex(0xff7a1a), 0);
    lv_obj_set_style_border_width(hoop_top_, 4, 0);
    lv_obj_set_style_border_opa(hoop_top_, LV_OPA_COVER, 0);

    // La pelota (ball_) se dibuja después del aro: se crea en CreateIdleObjects y queda
    // adelante; el aro se mueve al fondo para que la pelota pase "por encima".
    lv_obj_move_to_index(ring_board_, lv_obj_get_index(shadow_));
    lv_obj_move_to_index(ring_net_, lv_obj_get_index(shadow_));
    lv_obj_move_to_index(hoop_top_, lv_obj_get_index(shadow_));

    // Táctil: la cara entera recibe los toques (las partes no son clicables).
    lv_obj_add_flag(face_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(face_, TouchEventCb, LV_EVENT_PRESSED, this);
    lv_obj_add_event_cb(face_, TouchEventCb, LV_EVENT_PRESSING, this);
    lv_obj_add_event_cb(face_, TouchEventCb, LV_EVENT_RELEASED, this);

    CreatePicker();  // las tarjetas van arriba de todo
}

void FaceDisplay::CreatePicker() {
    // Estilo minimalista: superficie oscura plana con borde fino y, en el centro, la pelota
    // del deporte (básquet y fútbol), sin textos.
    constexpr int kBall = 56;
    for (int i = 0; i < 2; i++) {
        lv_obj_t* c = Part(face_, kCardBg, 24);
        lv_obj_set_style_border_color(c, lv_color_hex(kCardBorder), 0);
        lv_obj_set_style_border_width(c, 1, 0);
        lv_obj_set_style_border_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_transform_pivot_x(c, lv_pct(50), 0);
        lv_obj_set_style_transform_pivot_y(c, lv_pct(50), 0);
        lv_obj_set_size(c, Px(kCardW), Px(kCardH));
        card_[i] = c;

        int bx = Px(kCardW / 2 - kBall / 2.0f), by = Px(kCardH / 2 - kBall / 2.0f);
        lv_obj_t* ball = Child(c, i == 0 ? 0xf58a3e : 0xffffff, LV_RADIUS_CIRCLE, bx, by, kBall, kBall);
        lv_obj_set_style_bg_grad_color(ball, lv_color_hex(i == 0 ? 0xb8480f : 0xc3ccd6), 0);
        lv_obj_set_style_bg_grad_dir(ball, LV_GRAD_DIR_VER, 0);
        lv_obj_set_style_clip_corner(ball, true, 0);  // las costuras/parches no salen del círculo

        if (i == 0) {
            // Básquet: costura vertical, horizontal y dos curvas a los costados.
            const uint32_t seam = 0x3a1806;
            Child(ball, seam, 1, kBall / 2 - 1, 0, 2, kBall);
            Child(ball, seam, 1, 0, kBall / 2 - 1, kBall, 2);
            for (int k = 0; k < 2; k++) {
                lv_obj_t* arc = lv_arc_create(ball);
                lv_obj_remove_style_all(arc);
                lv_obj_remove_flag(arc, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                                   LV_OBJ_FLAG_SCROLLABLE));
                int d = 46;
                // izquierda: curva ")" con centro afuera a la izquierda; derecha: "(" espejada
                lv_obj_set_size(arc, d, d);
                lv_obj_set_pos(arc, k == 0 ? 12 - d : kBall - 12, (kBall - d) / 2);
                lv_arc_set_rotation(arc, 0);
                if (k == 0) {
                    lv_arc_set_bg_angles(arc, 300, 60);
                    lv_arc_set_angles(arc, 300, 60);
                } else {
                    lv_arc_set_bg_angles(arc, 120, 240);
                    lv_arc_set_angles(arc, 120, 240);
                }
                lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
                lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_INDICATOR);
                lv_obj_set_style_arc_color(arc, lv_color_hex(seam), LV_PART_INDICATOR);
                lv_obj_set_style_arc_width(arc, 2, LV_PART_INDICATOR);
            }
            // brillo
            lv_obj_t* shine = Child(ball, 0xffffff, LV_RADIUS_CIRCLE, 12, 9, 12, 8);
            lv_obj_set_style_bg_opa(shine, 90, 0);
        } else {
            // Fútbol: parche negro al centro, cinco alrededor (cortados por el borde) y
            // líneas finas que los unen.
            const uint32_t patch = 0x1a2129;
            const int c0 = kBall / 2;
            for (int k = 0; k < 5; k++) {
                float a = (-90 + 72 * k) * kPi / 180.0f;
                // línea del centro al parche
                lv_obj_t* line = Child(ball, 0x8a96a3, 0, 0, 0, 1, 1);
                int len = 18;
                lv_obj_set_size(line, len, 1);
                lv_obj_set_pos(line, Px(c0 + cosf(a) * (8 + len / 2.0f) - len / 2.0f),
                               Px(c0 + sinf(a) * (8 + len / 2.0f)));
                lv_obj_set_style_transform_pivot_x(line, lv_pct(50), 0);
                lv_obj_set_style_transform_pivot_y(line, lv_pct(50), 0);
                lv_obj_set_style_transform_rotation(line, Px(-90 + 72 * k) * 10, 0);
                // parche del borde
                int ps = 15;
                Child(ball, patch, 5, Px(c0 + cosf(a) * 27 - ps / 2.0f), Px(c0 + sinf(a) * 27 - ps / 2.0f), ps, ps);
            }
            Child(ball, patch, 5, c0 - 8, c0 - 8, 16, 16);
        }
    }
}

void FaceDisplay::OpenPicker(uint32_t now) {
    idle_phase_ = IdlePhase::Picker;
    skit_ = Skit::None;
    pick_start_ = now;
    pick_choice_ = -1;
    pick_pressed_ = -1;
    PlaySoundAsync(Lang::Sounds::OGG_POPUP);
    ESP_LOGI(TAG, "Picker");
}

int FaceDisplay::PickerHit(int x, int y) {
    for (int i = 0; i < 2; i++) {
        if (fabsf(x - kCardX[i]) <= kCardW / 2 + 4 && fabsf(y - kCardY) <= kCardH / 2 + 4) {
            return i;
        }
    }
    return -1;
}

void FaceDisplay::DrawPicker(uint32_t now) {
    bool active = idle_phase_ == IdlePhase::Picker && state_ == FaceState::Idle;
    if (!active) {
        for (auto* c : card_) Hide(c);
        return;
    }
    uint32_t t = now - pick_start_;
    float out = pick_choice_ >= 0 ? Clamp01((now - pick_chosen_at_) / static_cast<float>(kPickOutMs)) : 0;
    for (int i = 0; i < 2; i++) {
        float a0 = 40.0f + i * 90.0f;
        float in = Smooth(W(t, a0, a0 + 320));
        float scale = 0.92f + 0.08f * in;  // entrada sutil
        float fade = in;
        bool pressed = pick_choice_ < 0 && pick_pressed_ == i;
        bool chosen = pick_choice_ == i;
        if (pressed) {
            scale *= 0.95f;
        }
        if (chosen) {
            scale *= 1 + 0.08f * Smooth(out);
            fade *= 1 - Smooth(out);
        } else if (pick_choice_ >= 0) {
            fade *= 1 - Smooth(out * 1.5f);
        }
        Place(card_[i], kCardX[i], kCardY, kCardW, kCardH);
        SetScale(card_[i], scale);
        // Apretada o elegida: borde del color del juego y fondo un poco más claro.
        uint32_t border = (pressed || chosen) ? kAccent[i] : kCardBorder;
        uint32_t bg = (pressed || chosen) ? kCardBgPressed : kCardBg;
        if (lv_color_to_u32(lv_obj_get_style_border_color(card_[i], LV_PART_MAIN)) !=
            lv_color_to_u32(lv_color_hex(border))) {
            lv_obj_set_style_border_color(card_[i], lv_color_hex(border), 0);
            lv_obj_set_style_bg_color(card_[i], lv_color_hex(bg), 0);
        }
        Show(card_[i], fade);
    }
}

void FaceDisplay::TouchEventCb(lv_event_t* e) {
    auto* self = static_cast<FaceDisplay*>(lv_event_get_user_data(e));
    lv_indev_t* indev = lv_indev_active();
    if (indev == nullptr) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    self->OnTouch(lv_event_get_code(e), p.x, p.y);
}

void FaceDisplay::OnTouch(lv_event_code_t code, int x, int y) {
    uint32_t now = lv_tick_get();
    if (code == LV_EVENT_PRESSED) {
        touching_ = true;
        touch_n_ = 0;
        if (idle_phase_ == IdlePhase::Picker && pick_choice_ < 0) {
            pick_pressed_ = PickerHit(x, y);
        }
    }
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) {
        int i = touch_n_ % 6;
        touch_x_[i] = x;
        touch_y_[i] = y;
        touch_t_[i] = now;
        touch_n_++;
        return;
    }
    if (code != LV_EVENT_RELEASED) {
        return;
    }
    touching_ = false;

    // Solo en reposo (no mientras charla).
    if (!in_idle_) {
        return;
    }
    // Velocidad del dedo en los últimos ~120 ms (para patear).
    int newest = (touch_n_ - 1) % 6;
    int oldest = newest;
    for (int k = 1; k < std::min(touch_n_, 6); k++) {
        int i = (touch_n_ - 1 - k) % 6;
        if (now - touch_t_[i] > 140) break;
        oldest = i;
    }
    float dt = std::max<uint32_t>(1, touch_t_[newest] - touch_t_[oldest]) / 1000.0f;
    float vx = (touch_x_[newest] - touch_x_[oldest]) / dt;
    float vy = (touch_y_[newest] - touch_y_[oldest]) / dt;
    float dist = hypotf(static_cast<float>(touch_x_[newest] - touch_x_[0]),
                        static_cast<float>(touch_y_[newest] - touch_y_[0]));

    if (game_ == Game::Penalty) {
        if (oldest != newest) {
            Shoot(now, vx, vy);
        }
        return;
    }
    if (game_ != Game::None) {
        return;
    }
    if (idle_phase_ == IdlePhase::Picker) {
        if (pick_choice_ >= 0) {
            return;
        }
        int hit = PickerHit(x, y);
        if (hit >= 0 && hit == pick_pressed_) {
            pick_choice_ = hit;
            pick_chosen_at_ = now;
            ESP_LOGI(TAG, "Picked %d", hit);
        } else if (hit < 0 && pick_pressed_ < 0 && dist < 25) {
            idle_phase_ = IdlePhase::Awake;  // tocó afuera: cerrar
            idle_phase_until_ = now + 4000;
        }
        pick_pressed_ = -1;
        return;
    }
    // Un toque (sin arrastrar) en reposo o en la invitación: elegir a qué jugar.
    if (dist < 25 && idle_phase_ != IdlePhase::Doze) {
        OpenPicker(now);
    }
}

void FaceDisplay::Say(const char* text, int ms) {
    ShowNotification(text, ms);
}

// ---------------------------------------------------------------------------------------------
// Invitación, inicio y fin

void FaceDisplay::StartInvite(uint32_t now) {
    idle_phase_ = IdlePhase::Invite;
    invite_start_ = now;
    idle_phase_until_ = now + 10000;
    skit_ = Skit::None;
    Say("¿Jugamos? Tocá la pantalla", 10000);
    PlaySoundAsync(Lang::Sounds::OGG_POPUP);
    ESP_LOGI(TAG, "Invite");
}

void FaceDisplay::StartGame(Game game, uint32_t now) {
    game_ = game;
    last_game_ = game;
    idle_phase_ = IdlePhase::Game;
    skit_ = Skit::None;
    game_start_ = now;
    last_game_tick_ = now;
    score_ = 0;
    shots_ = 0;
    game_over_ = false;
    react_kind_ = 0;
    react_start_ = 0;
    sink_start_ = 0;
    shot_live_ = false;
    shot_result_ = 0;
    gb_vx_ = gb_vy_ = 0;
    gb_spin_ = 0;
    if (game == Game::Tilt) {
        base_ax_ = imu_state::ax.load();
        base_ay_ = imu_state::ay.load();
        base_az_ = imu_state::az.load();
        gb_x_ = 70;
        gb_y_ = 190;
        gb_r_ = 13;
        ring_x_ = 70;
        ring_y_ = 80;
        game_end_ = now + kTiltGameMs;
        Say("¡Inclinalo y embocala!", 2500);
    } else {
        gb_x_ = 120;
        gb_y_ = kBallStartY;
        gb_r_ = 15;
        keeper_x_ = keeper_target_ = 120;
        next_shot_ok_ = now + 900;
        Say("¡Penales! Deslizá el dedo para patear", 3000);
    }
    PlaySoundAsync(Lang::Sounds::OGG_POPUP);
    ESP_LOGI(TAG, "Game %d start", static_cast<int>(game));
}

void FaceDisplay::EndGame(uint32_t now) {
    ESP_LOGI(TAG, "Game %d end, score %d", static_cast<int>(game_), score_);
    game_ = Game::None;
    game_over_ = false;
    next_invite_ = now + 180000 + esp_random() % 180000;
}

// ---------------------------------------------------------------------------------------------
// Lógica y física

void FaceDisplay::Shoot(uint32_t now, float vx, float vy) {
    if (shot_live_ || game_over_ || static_cast<int32_t>(now - next_shot_ok_) < 0) {
        return;
    }
    if (vy > -250) {
        return;  // hay que deslizar hacia arriba
    }
    float power = Clamp01((-vy - 250) / 1600.0f);
    shot_x0_ = gb_x_;
    shot_tx_ = Clamp(120 + vx * 0.22f, 10, 230);
    shot_ty_ = kGoalLine - 2 - power * 56;             // más fuerte = más alto
    shot_curve_ = Clamp(vx * 0.03f, -25, 25);
    shot_ms_ = static_cast<uint32_t>(Clamp(700 + vy * 0.12f, 380, 700));
    shot_start_ = now;
    shot_live_ = true;
    shot_result_ = 0;
    // El arquero adivina con un error al azar (a veces se tira mal).
    keeper_target_ = Clamp(shot_tx_ + Rand(-30, 30), 72, 168);  // el arquero no cubre todo el arco
    ESP_LOGI(TAG, "Shot vx=%.0f vy=%.0f -> x=%.0f y=%.0f", vx, vy, shot_tx_, shot_ty_);
}

void FaceDisplay::UpdateGame(uint32_t now) {
    float dt = Clamp((now - last_game_tick_) / 1000.0f, 0, 0.05f);
    last_game_tick_ = now;

    if (game_over_) {
        if (static_cast<int32_t>(now - game_end_) >= 0) {
            EndGame(now);
        }
        return;
    }

    if (game_ == Game::Tilt) {
        // ---- Embocala: física de la pelota con la inclinación ----
        if (static_cast<int32_t>(now - game_end_) >= 0) {
            char msg[48];
            snprintf(msg, sizeof(msg), "¡Metiste %d!", score_);
            Say(msg, 2500);
            react_kind_ = score_ > 0 ? 1 : -1;
            react_start_ = now;
            game_over_ = true;
            game_end_ = now + 2800;
            return;
        }
        // Inclinación relativa a cómo lo tenías al empezar (parado o acostado):
        // g0 = gravedad de referencia, g = gravedad ahora (ambas normalizadas).
        // Eje "derecha" = x del sensor sin la parte de g0; eje "profundidad" = g0 × derecha.
        // Costado abajo -> la pelota va hacia ese costado; echar atrás -> va hacia arriba.
        float g0x = base_ax_, g0y = base_ay_, g0z = base_az_;
        float n0 = sqrtf(g0x * g0x + g0y * g0y + g0z * g0z);
        float gx = imu_state::ax.load(), gy = imu_state::ay.load(), gz = imu_state::az.load();
        float n1 = sqrtf(gx * gx + gy * gy + gz * gz);
        float tx = 0, ty = 0;
        if (n0 > 0.3f && n1 > 0.3f) {
            g0x /= n0; g0y /= n0; g0z /= n0;
            gx /= n1; gy /= n1; gz /= n1;
            // derecha: (kSensorXRight,0,0) ortogonalizado contra g0
            float rx = kSensorXRight, ry = 0, rz = 0;
            float d = rx * g0x;
            rx -= d * g0x; ry -= d * g0y; rz -= d * g0z;
            float rn = sqrtf(rx * rx + ry * ry + rz * rz);
            if (rn > 0.2f) {
                rx /= rn; ry /= rn; rz /= rn;
                // profundidad: g0 × derecha
                float vx = g0y * rz - g0z * ry;
                float vy = g0z * rx - g0x * rz;
                float vz = g0x * ry - g0y * rx;
                float dx = gx - g0x, dy = gy - g0y, dz = gz - g0z;
                tx = -(dx * rx + dy * ry + dz * rz);
                ty = (dx * vx + dy * vy + dz * vz);
            }
        }
        if (fabsf(tx) < kDeadZone) tx = 0;
        if (fabsf(ty) < kDeadZone) ty = 0;
        // Con inclinaciones muy grandes no acelerar más (si no, se estrella contra el borde).
        tx = std::max(-0.55f, std::min(0.55f, tx));
        ty = std::max(-0.55f, std::min(0.55f, ty));

        static uint32_t last_log = 0;
        if (now - last_log > 1000) {
            last_log = now;
            ESP_LOGI(TAG, "tilt ax=%.2f ay=%.2f -> x=%.2f y=%.2f ball=(%.0f,%.0f)",
                     imu_state::ax.load(), imu_state::ay.load(), tx, ty, gb_x_, gb_y_);
        }

        if (sink_start_ != 0) {
            // Cayendo dentro del aro
            if (now - sink_start_ > 500) {
                sink_start_ = 0;
                // Nueva posición del aro, lejos de la pelota y fuera de la zona de la cara.
                for (int tries = 0; tries < 20; tries++) {
                    float rx = Rand(35, 205), ry = Rand(45, 205);
                    bool face_zone = rx > 105 && ry < 135;
                    if (!face_zone && hypotf(rx - gb_x_, ry - gb_y_) > 90) {
                        ring_x_ = rx;
                        ring_y_ = ry;
                        break;
                    }
                }
                gb_vx_ = gb_vy_ = 0;
            }
            return;
        }

        gb_vx_ += kTiltAccel * tx * dt;
        gb_vy_ += kTiltAccel * ty * dt;
        float damp = std::max(0.0f, 1 - 1.1f * dt);  // rozamiento al rodar
        gb_vx_ *= damp;
        gb_vy_ *= damp;
        float ox = gb_x_, oy = gb_y_;
        gb_x_ += gb_vx_ * dt;
        gb_y_ += gb_vy_ * dt;
        // Rebote en los bordes
        const float r = gb_r_;
        if (gb_x_ < r) { gb_x_ = r; gb_vx_ = -gb_vx_ * 0.55f; }
        if (gb_x_ > kScreen - r) { gb_x_ = kScreen - r; gb_vx_ = -gb_vx_ * 0.55f; }
        if (gb_y_ < r) { gb_y_ = r; gb_vy_ = -gb_vy_ * 0.55f; }
        if (gb_y_ > kScreen - r) { gb_y_ = kScreen - r; gb_vy_ = -gb_vy_ * 0.55f; }
        gb_spin_ += hypotf(gb_x_ - ox, gb_y_ - oy) / (2 * kPi * r);

        // ¿Adentro del aro?
        float dx = gb_x_ - ring_x_, dy = gb_y_ - ring_y_;
        float d = hypotf(dx, dy);
        float speed = hypotf(gb_vx_, gb_vy_);
        if (d < kRingR - r * 0.35f && speed < 170) {
            score_++;
            sink_start_ = now;
            react_kind_ = 1;
            react_start_ = now;
            Say("¡Adentro!", 1200);
            PlaySoundAsync(Lang::Sounds::OGG_SUCCESS);
        } else if (d < kRingR && d > 0.1f && speed >= 170) {
            // Demasiado rápido: pega en el aro y rebota hacia afuera.
            float nx = dx / d, ny = dy / d;
            float vn = gb_vx_ * nx + gb_vy_ * ny;
            if (vn < 0) {
                gb_vx_ -= 1.6f * vn * nx;
                gb_vy_ -= 1.6f * vn * ny;
            }
            gb_x_ = ring_x_ + nx * kRingR;
            gb_y_ = ring_y_ + ny * kRingR;
        }
        return;
    }

    if (game_ == Game::Penalty) {
        // ---- Penales: arquero y tiro ----
        uint32_t t = now - game_start_;
        if (!shot_live_) {
            keeper_target_ = 120 + 26 * sinf(t / 700.0f);  // se mueve atento en la línea
        }
        float max_step = (shot_live_ ? 300.0f : 120.0f) * dt;
        if (shot_live_ && now - shot_start_ < 170) max_step = 0;  // tiempo de reacción
        keeper_x_ += Clamp(keeper_target_ - keeper_x_, -max_step, max_step);

        if (shot_live_) {
            float s = (now - shot_start_) / static_cast<float>(shot_ms_);
            if (s < 1) {
                gb_x_ = Lerp(shot_x0_, shot_tx_, s) + shot_curve_ * sinf(kPi * s);
                gb_y_ = Lerp(kBallStartY, shot_ty_, EaseOut(s));
                gb_r_ = Lerp(15, 7, s);
                gb_spin_ += dt * 3;
            } else if (shot_result_ == 0) {
                // Llegó a la línea: ¿gol, atajada, palo o afuera?
                float near_post = std::min(fabsf(shot_tx_ - kGoalL), fabsf(shot_tx_ - kGoalR));
                bool inside = shot_tx_ > kGoalL + 3 && shot_tx_ < kGoalR - 3 && shot_ty_ > kGoalTop + 3;
                float reach = fabsf(shot_tx_ - keeper_x_);
                bool saved = inside && reach < 26 && !(shot_ty_ < 36 && reach > 12);
                if (near_post < 5 || (fabsf(shot_ty_ - kGoalTop) < 4 && shot_tx_ > kGoalL && shot_tx_ < kGoalR)) {
                    shot_result_ = 4;
                    Say("¡Palo!", 1400);
                    react_kind_ = 1;
                } else if (!inside) {
                    shot_result_ = 3;
                    Say("¡Afuera!", 1400);
                    react_kind_ = 1;
                } else if (saved) {
                    shot_result_ = 2;
                    Say("¡Atajé!", 1400);
                    react_kind_ = 1;
                } else {
                    shot_result_ = 1;
                    score_++;
                    Say("¡GOOOL!", 1400);
                    react_kind_ = -1;
                    PlaySoundAsync(Lang::Sounds::OGG_SUCCESS);
                }
                react_start_ = now;
            } else {
                // Después del tiro: la pelota queda en la red, rebota o se va.
                float a = (now - shot_start_ - shot_ms_) / 1000.0f;
                switch (shot_result_) {
                    case 1: gb_y_ = shot_ty_ - 8 * Clamp01(a * 4); break;
                    case 2: gb_y_ = shot_ty_ + 90 * EaseOut(a); gb_x_ += (gb_x_ > 120 ? 40 : -40) * dt;
                            gb_r_ = Lerp(7, 11, Clamp01(a)); break;
                    case 3: gb_y_ -= 120 * dt; gb_r_ = std::max(3.0f, gb_r_ - 4 * dt); break;
                    case 4: gb_x_ += (shot_tx_ < 120 ? -90 : 90) * dt; gb_y_ += 60 * dt; break;
                }
                if (a > 1.5f) {
                    shot_live_ = false;
                    shots_++;
                    gb_x_ = 120;
                    gb_y_ = kBallStartY;
                    gb_r_ = 15;
                    next_shot_ok_ = now + 500;
                    if (shots_ >= kShots) {
                        char msg[48];
                        snprintf(msg, sizeof(msg), "Hiciste %d de %d", score_, kShots);
                        Say(msg, 2800);
                        react_kind_ = score_ >= 3 ? -1 : 1;  // si le hiciste muchos, se enoja
                        react_start_ = now;
                        game_over_ = true;
                        game_end_ = now + 3000;
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Cara durante la invitación y los juegos

void FaceDisplay::GameHeadMotion(uint32_t now, float& face_dx, float& face_dy, float& angle,
                                 float& scale) {
    if (idle_phase_ == IdlePhase::Picker) {
        // La cara se va arriba, chiquita, mirando las tarjetas.
        float k = Smooth((now - pick_start_) / 400.0f);
        if (pick_choice_ >= 0) k *= 1 - Smooth((now - pick_chosen_at_) / static_cast<float>(kPickOutMs));
        scale *= Lerp(1.0f, 0.42f, k);
        face_dy += -82 * k - 3 * fabsf(sinf(now / 300.0f)) * k;
        return;
    }
    if (idle_phase_ == IdlePhase::Invite) {
        // Saltitos de entusiasmo
        uint32_t t = now - invite_start_;
        face_dy -= 5 * fabsf(sinf(kPi * t / 380.0f)) * Clamp01(t / 300.0f);
        return;
    }
    uint32_t t = now - game_start_;
    float in = Smooth(t / 700.0f);
    float out = game_over_ ? Smooth((now - (game_end_ - 900)) / 900.0f) : 0;
    float k = in * (1 - out);

    if (game_ == Game::Tilt) {
        // Mira desde el fondo, arriba a la derecha.
        scale *= Lerp(1.0f, 0.5f, k);
        face_dx += 52 * k;
        face_dy += -55 * k;
    } else if (game_ == Game::Penalty) {
        // Arquero: chiquito, en el arco, siguiendo su posición; se tira al costado.
        scale *= Lerp(1.0f, kKeeperScale, k);
        face_dx += (keeper_x_ - 120) * k;
        face_dy += (kKeeperY - 120) * k;
        if (shot_live_) {
            angle += Clamp((keeper_x_ - 120) * 0.35f, -25, 25) * k;
        }
    }

    // Reacciones: saltitos de alegría o negar con la cabeza.
    if (react_start_ != 0) {
        uint32_t r = now - react_start_;
        float env = Smooth(r / 150.0f) * (1 - Smooth((r - 1100.0f) / 400.0f));
        if (react_kind_ > 0) {
            face_dy -= 6 * fabsf(sinf(kPi * r / 260.0f)) * env * k;
        } else if (react_kind_ < 0) {
            angle += 7 * sinf(2 * kPi * r / 300.0f) * env;
        }
    }
}

void FaceDisplay::GameTweak(Pose& p, uint32_t now) {
    if (idle_phase_ == IdlePhase::Invite || idle_phase_ == IdlePhase::Picker) {
        // Cara de "¿jugamos?": ojos grandes, pupilas grandes, cejas arriba, sonrisa.
        uint32_t since = idle_phase_ == IdlePhase::Picker ? pick_start_ : invite_start_;
        float w = Smooth((now - since) / 300.0f);
        p.eye_h = Lerp(p.eye_h, 62 * 1.36f, w);
        p.eye_top = Lerp(p.eye_top, 44 * 1.36f, w);
        p.pupil = Lerp(p.pupil, 30 * 1.36f, w);
        p.brow_y = Lerp(p.brow_y, 18 * 1.36f, w);
        p.brow_opa = std::max(p.brow_opa, 0.9f * w);
        p.smile_opa = std::max(p.smile_opa, w);
        p.cheek_opa = std::max(p.cheek_opa, 0.4f * w);
        p.mouth_opa *= 1 - w;
        return;
    }
    if (react_start_ == 0) {
        return;
    }
    uint32_t r = now - react_start_;
    float env = Smooth(r / 150.0f) * (1 - Smooth((r - 1600.0f) / 500.0f));
    if (react_kind_ > 0) {
        p.eye_opa *= 1 - env;
        p.pupil_opa *= 1 - env;
        p.arc_opa = std::max(p.arc_opa, env);
        p.smile_opa = std::max(p.smile_opa, env);
        p.cheek_opa = std::max(p.cheek_opa, 0.6f * env);
        p.mouth_opa *= 1 - env;
    } else if (react_kind_ < 0) {
        p.brow_opa = std::max(p.brow_opa, 0.9f * env);
        p.brow_l_rot = Lerp(p.brow_l_rot, -18, env);
        p.brow_r_rot = Lerp(p.brow_r_rot, 18, env);
        p.pupil_dy = Lerp(p.pupil_dy, 7 * 1.36f, env);
        p.frown_opa = std::max(p.frown_opa, env);
        p.mouth_opa *= 1 - env;
    }
}

bool FaceDisplay::GameTarget(float& x, float& y) {
    if (idle_phase_ == IdlePhase::Picker) {
        // Mira la tarjeta que apretás o la elegida; si no, va mirando una y otra.
        int i = pick_choice_ >= 0 ? pick_choice_
              : pick_pressed_ >= 0 ? pick_pressed_
              : static_cast<int>((lv_tick_get() / 1300) % 2);
        x = kCardX[i];
        y = kCardY;
        return true;
    }
    if (game_ == Game::None) {
        return false;
    }
    x = gb_x_;
    y = gb_y_;
    return true;
}

// ---------------------------------------------------------------------------------------------
// Dibujo

void FaceDisplay::DrawGame(uint32_t now) {
    DrawPicker(now);
    bool tilt = game_ == Game::Tilt && state_ == FaceState::Idle;
    bool penalty = game_ == Game::Penalty && state_ == FaceState::Idle;
    uint32_t t = now - game_start_;
    float fade = (tilt || penalty) ? Smooth(t / 400.0f) : 0;
    if (game_over_) {
        fade *= 1 - Smooth((now - (game_end_ - 600)) / 600.0f);
    }

    // ---- Aro visto desde arriba (Embocala) ----
    if (tilt) {
        float sink = sink_start_ ? Clamp01((now - sink_start_) / 500.0f) : 0;
        float wobble = sink_start_ ? 2 * sinf((now - sink_start_) * 0.06f) * (1 - sink) : 0;
        Place(ring_board_, ring_x_, ring_y_ - kRingR - 7, 38, 6);
        Place(ring_net_, ring_x_, ring_y_, kRingR * 2 - 6, kRingR * 2 - 6);
        Place(hoop_top_, ring_x_ + wobble, ring_y_, kRingR * 2 + 4, kRingR * 2 + 4);
        Show(ring_board_, fade);
        Show(ring_net_, 0.7f * fade);
        Show(hoop_top_, fade);
    } else {
        Hide(ring_board_);
        Hide(ring_net_);
        Hide(hoop_top_);
    }

    // ---- Arco de penales ----
    if (penalty) {
        Place(goal_post_[0], kGoalL, (kGoalTop + kGoalLine) / 2, 4, kGoalLine - kGoalTop);
        Place(goal_post_[1], kGoalR, (kGoalTop + kGoalLine) / 2, 4, kGoalLine - kGoalTop);
        Place(goal_bar_, (kGoalL + kGoalR) / 2, kGoalTop, kGoalR - kGoalL + 4, 4);
        // Red: se mueve cuando entra la pelota
        float ripple = (shot_result_ == 1 && shot_live_)
                           ? 3 * sinf((now - shot_start_) * 0.05f) *
                                 (1 - Clamp01((now - shot_start_ - shot_ms_) / 800.0f))
                           : 0;
        for (int i = 0; i < 5; i++) {
            float x = kGoalL + (kGoalR - kGoalL) * (i + 1) / 6.0f;
            float bulge = ripple * (1 - fabsf(x - shot_tx_) / 80.0f);
            Place(goal_net_[i], x + std::max(0.0f, bulge), (kGoalTop + kGoalLine) / 2, 1,
                  kGoalLine - kGoalTop);
        }
        for (int i = 0; i < 4; i++) {
            float y = kGoalTop + (kGoalLine - kGoalTop) * (i + 1) / 5.0f;
            Place(goal_net_[5 + i], (kGoalL + kGoalR) / 2, y - ripple * 0.3f, kGoalR - kGoalL, 1);
        }
        Place(box_line_, 120, 150, 210, 2);
        for (auto* p : goal_post_) Show(p, fade);
        Show(goal_bar_, fade);
        for (auto* n : goal_net_) Show(n, 0.35f * fade);
        Show(box_line_, 0.25f * fade);
    } else {
        for (auto* p : goal_post_) Hide(p);
        Hide(goal_bar_);
        for (auto* n : goal_net_) Hide(n);
        Hide(box_line_);
    }

    // ---- Pelota del juego ----
    if (tilt || penalty) {
        int style = tilt ? 1 : 2;
        if (style != ball_style_) {
            ball_style_ = style;
            uint32_t main = tilt ? 0xf07a2e : 0xf4f6f8;
            uint32_t grad = tilt ? 0xa2460f : 0xaab4bf;
            uint32_t band = tilt ? 0x4a230a : 0x1c2530;
            lv_obj_set_style_bg_color(ball_, lv_color_hex(main), 0);
            lv_obj_set_style_bg_grad_color(ball_, lv_color_hex(grad), 0);
            lv_obj_set_style_bg_color(ball_band_, lv_color_hex(band), 0);
        }
        float r = gb_r_;
        float x = gb_x_, y = gb_y_;
        float o = fade;
        if (tilt && sink_start_) {
            // Cae dentro del aro: va al centro y se achica.
            float s = Clamp01((now - sink_start_) / 500.0f);
            x = Lerp(gb_x_, ring_x_, Smooth(s));
            y = Lerp(gb_y_, ring_y_, Smooth(s));
            r = gb_r_ * (1 - 0.65f * s);
            o *= 1 - s * s;
        }
        // Sombra: abajo a la derecha (luz de arriba a la izquierda)
        Place(shadow_, x + r * 0.25f, y + r * 0.55f, r * 2.1f, r * 1.0f);
        Show(shadow_, 0.5f * o);
        Place(ball_, x, y, r * 2, r * 2);
        Show(ball_, o);
        float phase = fmodf(gb_spin_, 1.0f);
        float side = phase * 2 - 1;
        float bw = std::max(1.0f, r * (tilt ? 0.32f : 0.5f) * (1 - 0.65f * fabsf(side)));
        Place(ball_band_, r + side * r * 1.1f, r, bw, r * 2);
        Place(ball_shine_, r * 0.64f, r * 0.56f, r * 0.55f, r * 0.42f);
    } else if (game_ != Game::None) {
        Hide(shadow_);
        Hide(ball_);
    }
}
