// Vida en reposo de la cara: cuando el cubo no está haciendo nada no solo duerme, sino que
// mira alrededor, juega a la pelota (cabezazos), juega al básquet (encesta o erra), baila
// o mira pasar un avión o un pájaro, y a veces se queda dormido un rato. Corre solo en
// reposo (sin audio sonando), así que puede mover y escalar la cara entera sin afectar el
// sonido. La "profundidad" se simula escalando: más chico = más lejos.

#include "face_display.h"

#include <esp_log.h>
#include <esp_random.h>
#include <algorithm>
#include <cmath>
#include <ctime>

#define TAG "FaceIdle"

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kCenter = 120.0f;

constexpr uint32_t kBallMs = 9200;
constexpr uint32_t kBasketMs = 9600;
constexpr uint32_t kDanceMs = 8000;
constexpr uint32_t kPlaneMs = 7000;
constexpr uint32_t kBirdMs = 8000;
constexpr uint32_t kFadeMs = 350;  // aparición/desaparición de los objetos del juego

float Clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
float Lerp(float a, float b, float t) { return a + (b - a) * t; }
float Smooth(float t) { t = Clamp01(t); return t * t * (3 - 2 * t); }
float EaseOut(float t) { t = Clamp01(t); return 1 - (1 - t) * (1 - t); }
float EaseIn(float t) { t = Clamp01(t); return t * t; }
// Avance 0..1 dentro de la ventana [a, b] (en ms)
float W(uint32_t t, float a, float b) { return Clamp01((t - a) / (b - a)); }
// Sube en [a,b], se mantiene, baja en [c,d]
float Hold(uint32_t t, float a, float b, float c, float d) {
    return Smooth(W(t, a, b)) * (1 - Smooth(W(t, c, d)));
}
int Px(float v) { return static_cast<int>(lroundf(v)); }
float Rand01() { return (esp_random() % 10000) / 10000.0f; }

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

void Rotate(lv_obj_t* obj, float deg) {
    int v = Px(deg * 10.0f);
    if (lv_obj_get_style_transform_rotation(obj, LV_PART_MAIN) != v) {
        lv_obj_set_style_transform_rotation(obj, v, 0);
    }
}

lv_obj_t* Part(lv_obj_t* parent, uint32_t color, int radius) {
    lv_obj_t* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                       LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_transform_pivot_x(obj, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(obj, lv_pct(50), 0);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    return obj;
}

float SkitEnvelope(uint32_t t, uint32_t len) {
    float in = Clamp01(t / static_cast<float>(kFadeMs));
    float out = Clamp01((len - std::min(t, len)) / static_cast<float>(kFadeMs));
    return std::min(in, out);
}

// ---- Pelota: dónde está, qué tamaño tiene (profundidad) y dónde cae su sombra ----

struct BallPose {
    bool visible = false;
    float cx = 0, cy = 0, r = 10;   // centro y radio
    float gx = 0, gy = 0;           // punto del piso debajo (sombra)
    float height = 0;               // altura sobre el piso
    float spin = 0;                 // giro acumulado (para la franja)
};

void FinishBall(BallPose& b) {
    b.height = std::max(0.0f, b.gy - b.r - b.cy);
    b.visible = true;
}

// Pelota con cabezazos: viene rebotando, cabezazo, se va al fondo, vuelve, cabezazo, se va.
BallPose BallPlayAt(uint32_t t, bool flip) {
    BallPose b;
    float z;
    if (t < 2300) {  // llega rebotando desde el fondo
        float v = W(t, 0, 2300);
        b.gx = Lerp(270, 150, v);
        b.gy = Lerp(150, 208, v);
        z = Lerp(0.55f, 1.05f, v);
        b.r = 15 * z;
        float h = fabsf(sinf(3 * kPi * v)) * 70 * z * (1 - 0.3f * v);
        b.cx = b.gx;
        b.cy = b.gy - b.r - h;
        b.spin = v * 3;
    } else if (t < 2650) {  // sube hacia la frente
        float v = EaseOut(W(t, 2300, 2650));
        z = Lerp(1.05f, 1.15f, v);
        b.r = 15 * z;
        b.gx = Lerp(150, 128, v);
        b.gy = 208;
        b.cx = b.gx;
        b.cy = Lerp(208 - b.r, 96, v);
        b.spin = 3 + v * 0.3f;
    } else if (t < 4400) {  // cabezazo: sale volando hacia el fondo
        float v = W(t, 2650, 4400);
        z = Lerp(1.15f, 0.6f, v);
        b.r = 15 * z;
        b.gx = b.cx = Lerp(126, 62, v);
        b.gy = Lerp(208, 150, v);
        b.cy = Lerp(96, 150 - b.r, v) - 130 * 4 * v * (1 - v);
        b.spin = 3.3f - v * 2;
    } else if (t < 6200) {  // vuelve rebotando
        float v = W(t, 4400, 6200);
        b.gx = Lerp(62, 145, v);
        b.gy = Lerp(150, 206, v);
        z = Lerp(0.6f, 1.05f, v);
        b.r = 15 * z;
        float h = fabsf(sinf(2 * kPi * v)) * 55 * z;
        b.cx = b.gx;
        b.cy = b.gy - b.r - h;
        b.spin = 1.3f + v * 2;
    } else if (t < 6550) {  // sube otra vez hacia la frente
        float v = EaseOut(W(t, 6200, 6550));
        z = Lerp(1.05f, 1.15f, v);
        b.r = 15 * z;
        b.gx = Lerp(145, 124, v);
        b.gy = 206;
        b.cx = b.gx;
        b.cy = Lerp(206 - b.r, 94, v);
        b.spin = 3.3f + v * 0.3f;
    } else if (t < 8400) {  // segundo cabezazo: se va lejos
        float v = W(t, 6550, 8400);
        z = Lerp(1.15f, 0.7f, v);
        b.r = 15 * z;
        b.gx = b.cx = Lerp(122, 300, v);
        b.gy = Lerp(206, 160, v);
        b.cy = Lerp(94, 140, v) - 110 * 4 * v * (1 - v);
        b.spin = 3.6f + v * 3;
    } else {
        return b;  // ya se fue
    }
    if (flip) {
        b.cx = 240 - b.cx;
        b.gx = 240 - b.gx;
        b.spin = -b.spin;
    }
    FinishBall(b);
    return b;
}

// Básquet: el aro está al fondo a la izquierda.
constexpr float kRimX = 54, kRimY = 78, kRimW = 28;
constexpr float kBasketFloor = 226;  // piso cerca (donde pica)
constexpr float kHoopFloor = 150;    // piso lejos (debajo del aro)

BallPose BasketBallAt(uint32_t t, bool make) {
    BallPose b;
    const float dribble_x = 126, dribble_top = 172, r_near = 12;
    if (t < 900) {
        return b;  // todavía no apareció
    } else if (t < 3700) {  // pica la pelota
        float p = fmodf((t - 900) / 460.0f, 1.0f);
        b.r = r_near;
        b.gx = b.cx = dribble_x;
        b.gy = kBasketFloor;
        float bottom = kBasketFloor - b.r;
        b.cy = dribble_top + (bottom - dribble_top) * sinf(kPi * p);
        b.spin = (t - 900) / 460.0f;
    } else if (t < 4200) {  // la levanta para tirar
        float v = Smooth(W(t, 3700, 4200));
        b.r = r_near;
        b.gx = b.cx = Lerp(dribble_x, 138, v);
        b.gy = kBasketFloor;
        b.cy = Lerp(dribble_top, 128, v);
        b.spin = 6;
    } else if (t < 5300) {  // tiro: parábola hacia el aro, se aleja (se achica)
        float s = W(t, 4200, 5300);
        float tx = make ? kRimX : kRimX + 11, ty = kRimY - 4;
        float ax = 138, ay = 128, cxp = 95, cyp = -40;
        b.cx = (1 - s) * (1 - s) * ax + 2 * (1 - s) * s * cxp + s * s * tx;
        b.cy = (1 - s) * (1 - s) * ay + 2 * (1 - s) * s * cyp + s * s * ty;
        b.r = Lerp(r_near, 7, s);
        b.gx = b.cx;
        b.gy = Lerp(kBasketFloor, kHoopFloor, s);
        b.spin = 6 - s * 2;
    } else if (make) {
        if (t < 5650) {  // ¡adentro! pasa por la red
            float v = EaseIn(W(t, 5300, 5650));
            b.r = 7;
            b.gx = b.cx = kRimX;
            b.gy = kHoopFloor;
            b.cy = Lerp(kRimY - 4, kRimY + 22, v);
        } else if (t < 6700) {  // cae y da dos piques chiquitos
            float v = W(t, 5650, 6700);
            b.r = 7;
            b.gx = b.cx = Lerp(kRimX, kRimX + 18, v);
            b.gy = kHoopFloor;
            float h = fabsf(cosf(kPi * 1.5f * v)) * 30 * (1 - v);
            b.cy = Lerp(kRimY + 22, kHoopFloor - b.r, Clamp01(v * 3)) - (v > 0.33f ? h : 0);
        } else {
            return b;
        }
    } else {
        if (t < 6200) {  // pega en el aro y sale rebotando
            float v = W(t, 5300, 6200);
            b.r = Lerp(7, 8, v);
            b.gx = b.cx = Lerp(kRimX + 11, 112, v);
            b.gy = kHoopFloor + 6 * v;
            b.cy = Lerp(kRimY - 4, kHoopFloor + 6 - b.r, v) - 60 * 4 * v * (1 - v);
            b.spin = 4 + v * 2;
        } else if (t < 7000) {  // pique y se va rodando
            float v = W(t, 6200, 7000);
            b.r = 8;
            b.gx = b.cx = Lerp(112, 150, v);
            b.gy = kHoopFloor + 6;
            b.cy = b.gy - b.r - fabsf(sinf(kPi * v)) * 18 * (1 - v);
            b.spin = 6 + v * 2;
        } else {
            return b;
        }
    }
    FinishBall(b);
    return b;
}

// Estado de ánimo de la cara durante el juego: "¡oh!", contento, desilusionado.
struct Mood {
    float wow = 0, happy = 0, sad = 0;
    float smile = 0;  // sonrisa y cachetes, sin cerrar los ojos (sigue mirando)
};

Mood BallMood(uint32_t t) {
    Mood m;
    m.wow = Hold(t, 1900, 2250, 2550, 2700) + Hold(t, 5800, 6150, 6450, 6600);
    m.happy = Hold(t, 2650, 2850, 3600, 4000) + Hold(t, 6550, 6750, 7900, 8400);
    return m;
}

Mood BasketMood(uint32_t t, bool make) {
    Mood m;
    if (make) {
        m.happy = Hold(t, 5450, 5650, 7400, 7900);
    } else {
        m.wow = Hold(t, 5250, 5350, 5550, 5750);
        m.sad = Hold(t, 5650, 5900, 7300, 7800);
    }
    return m;
}

// ---- Avión y pájaro ----

struct FlyState {
    float x, y, s, dir;
};

FlyState PlaneAt(float u, bool flip) {
    FlyState p{};
    p.dir = flip ? -1 : 1;
    p.x = flip ? Lerp(285, -65, u) : Lerp(-65, 285, u);
    p.s = 0.45f + 0.85f * u;
    p.y = 58 - 26 * sinf(kPi * u) + 20 * u;
    return p;
}

FlyState BirdAt(float u, uint32_t t, bool flip) {
    FlyState b{};
    b.dir = flip ? 1 : -1;
    b.x = flip ? Lerp(-40, 280, u) : Lerp(280, -40, u);
    b.s = 0.7f + 0.5f * sinf(kPi * u);
    b.y = 48 + 14 * sinf(u * 2 * kPi * 2.2f) + 12 * (b.s - 0.7f) + 3 * sinf(t * 0.028f);
    return b;
}

}  // namespace

void FaceDisplay::CreateIdleObjects() {
    // Orden = profundidad: lo creado después se dibuja adelante.

    // Aro de básquet (al fondo): poste, tablero con recuadro, red y aro.
    hoop_pole_ = Part(face_, 0x6b7b8c, 2);
    hoop_board_ = Part(face_, 0xe6eef6, 3);
    hoop_square_ = Part(hoop_board_, 0xe6eef6, 1);
    lv_obj_set_style_bg_opa(hoop_square_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(hoop_square_, lv_color_hex(0xff7a1a), 0);
    lv_obj_set_style_border_width(hoop_square_, 2, 0);
    lv_obj_set_style_border_opa(hoop_square_, LV_OPA_COVER, 0);
    lv_obj_remove_flag(hoop_square_, LV_OBJ_FLAG_HIDDEN);
    for (auto& n : hoop_net_) {
        n = Part(face_, 0xcfd8e3, 1);
    }

    shadow_ = Part(face_, 0x2b3a48, LV_RADIUS_CIRCLE);

    // Pelota: degradé (luz de arriba), franja que gira y un brillo.
    ball_ = Part(face_, 0xff8a4c, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_grad_dir(ball_, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_clip_corner(ball_, true, 0);
    ball_band_ = Part(ball_, 0xffd25a, 3);
    lv_obj_remove_flag(ball_band_, LV_OBJ_FLAG_HIDDEN);
    ball_shine_ = Part(ball_, 0xffffff, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_opa(ball_shine_, 170, 0);
    lv_obj_remove_flag(ball_shine_, LV_OBJ_FLAG_HIDDEN);

    // El aro va adelante de la pelota (la pelota pasa "por dentro")
    hoop_rim_ = Part(face_, 0xff7a1a, LV_RADIUS_CIRCLE);

    // Avión: estela, ala y cola detrás del fuselaje, ventanitas y luz que titila.
    for (auto& dot : trail_) {
        dot = Part(face_, 0x8fa3b8, LV_RADIUS_CIRCLE);
    }
    plane_wing_ = Part(face_, 0xb8c7d6, 3);
    plane_tail_ = Part(face_, 0xb8c7d6, 2);
    plane_body_ = Part(face_, 0xe6eef6, LV_RADIUS_CIRCLE);
    for (auto& w : plane_window_) {
        w = Part(plane_body_, 0x4aa3df, LV_RADIUS_CIRCLE);
        lv_obj_remove_flag(w, LV_OBJ_FLAG_HIDDEN);
    }
    plane_light_ = Part(face_, 0xff4d4d, LV_RADIUS_CIRCLE);

    // Pájaro: ala de atrás, cuerpo, cabeza con ojo, pico y ala de adelante.
    bird_wing_[0] = Part(face_, 0x4a9fd8, 3);
    bird_body_ = Part(face_, 0x8fd0ff, LV_RADIUS_CIRCLE);
    bird_head_ = Part(face_, 0xb7e3ff, LV_RADIUS_CIRCLE);
    bird_eye_ = Part(bird_head_, 0x0d1114, LV_RADIUS_CIRCLE);
    lv_obj_remove_flag(bird_eye_, LV_OBJ_FLAG_HIDDEN);
    bird_beak_ = Part(face_, 0xffb26b, 2);
    bird_wing_[1] = Part(face_, 0x6fbfff, 3);
    for (auto& w : bird_wing_) {
        lv_obj_set_style_transform_pivot_y(w, lv_pct(100), 0);  // giran desde la base
    }

    // Notas musicales del baile
    static const uint32_t kNoteColors[3] = {0xffb26b, 0xffd25a, 0x7cc8ff};
    for (int i = 0; i < 3; i++) {
        note_stem_[i] = Part(face_, kNoteColors[i], 1);
        note_head_[i] = Part(face_, kNoteColors[i], LV_RADIUS_CIRCLE);
        note_flag_[i] = Part(face_, kNoteColors[i], 2);
    }
}

bool FaceDisplay::IsNight() {
    time_t now = time(nullptr);
    struct tm local;
    localtime_r(&now, &local);
    if (local.tm_year + 1900 < 2024) {
        return false;  // todavía no tiene la hora del servidor
    }
    return local.tm_hour < 8;  // de las 0 a las 8
}

FaceDisplay::FaceState FaceDisplay::UpdateIdle(uint32_t now) {
    if (!in_idle_) {
        in_idle_ = true;
        idle_since_ = now;
        idle_phase_ = IdlePhase::Awake;
        skit_ = Skit::None;
        game_ = Game::None;
        idle_phase_until_ = now + 5000 + esp_random() % 3000;
        if (next_invite_ == 0 || static_cast<int32_t>(next_invite_ - now) < 30000) {
            next_invite_ = now + 45000;  // primera invitación a jugar al rato de quedar libre
        }
        time_t t = time(nullptr);
        struct tm local;
        localtime_r(&t, &local);
        ESP_LOGI(TAG, "Idle at %02d:%02d (night=%d)", local.tm_hour, local.tm_min, IsNight());
    }

    bool night = IsNight();

    // Juego interactivo en curso: la física y la lógica van en face_game.cc.
    if (idle_phase_ == IdlePhase::Game) {
        UpdateGame(now);
        if (game_ == Game::None) {  // terminó
            idle_phase_ = IdlePhase::Awake;
            idle_phase_until_ = now + 6000 + esp_random() % 4000;
        }
        return FaceState::Idle;
    }
    if (idle_phase_ == IdlePhase::Picker) {
        if (pick_choice_ >= 0) {
            // Eligió: cuando termina la animación de la tarjeta, arranca el juego.
            if (now - pick_chosen_at_ >= 380) {
                StartGame(pick_choice_ == 0 ? Game::Tilt : Game::Penalty, now);
            }
        } else if (now - pick_start_ > 12000) {
            idle_phase_ = IdlePhase::Awake;  // nadie eligió
            idle_phase_until_ = now + 5000;
            next_invite_ = now + 180000 + esp_random() % 180000;
        }
        return FaceState::Idle;
    }
    if (idle_phase_ == IdlePhase::Invite) {
        if (static_cast<int32_t>(now - idle_phase_until_) >= 0) {
            // No hubo respuesta: otra vez será.
            Say("Bueno, otro rato...", 2500);
            idle_phase_ = IdlePhase::Awake;
            idle_phase_until_ = now + 6000 + esp_random() % 4000;
            next_invite_ = now + 180000 + esp_random() % 180000;
        }
        return FaceState::Idle;
    }

    if (static_cast<int32_t>(now - idle_phase_until_) >= 0) {
        switch (idle_phase_) {
            case IdlePhase::Awake: {
                if (night) {
                    // De noche duerme (solo entre las 0 y las 8).
                    idle_phase_ = IdlePhase::Doze;
                    idle_phase_until_ = now + 60000;
                    ESP_LOGI(TAG, "Doze (night)");
                } else if (static_cast<int32_t>(now - next_invite_) >= 0) {
                    StartInvite(now);
                } else {
                    static const Skit kSkits[] = {Skit::Ball, Skit::Dance, Skit::Plane,
                                                  Skit::Bird, Skit::BasketMake, Skit::BasketMiss};
                    constexpr int kCount = sizeof(kSkits) / sizeof(kSkits[0]);
                    Skit next;
                    do {
                        next = kSkits[esp_random() % kCount];
                    } while (next == last_skit_);
                    skit_ = last_skit_ = next;
                    skit_flip_ = esp_random() % 2;
                    skit_start_ = now;
                    switch (next) {
                        case Skit::Ball: skit_len_ = kBallMs; break;
                        case Skit::Dance: skit_len_ = kDanceMs; break;
                        case Skit::Plane: skit_len_ = kPlaneMs; break;
                        case Skit::Bird: skit_len_ = kBirdMs; break;
                        default: skit_len_ = kBasketMs; break;
                    }
                    idle_phase_ = IdlePhase::Skit;
                    idle_phase_until_ = now + skit_len_;
                    ESP_LOGI(TAG, "Skit %d", static_cast<int>(next));
                }
                break;
            }
            case IdlePhase::Skit:
                skit_ = Skit::None;
                idle_phase_ = IdlePhase::Awake;
                idle_phase_until_ = now + 6000 + esp_random() % 6000;
                break;
            case IdlePhase::Doze:
                // Sigue durmiendo mientras sea de noche.
                if (night) {
                    idle_phase_until_ = now + 60000;
                } else {
                    idle_phase_ = IdlePhase::Awake;
                    idle_phase_until_ = now + 5000 + esp_random() % 5000;
                }
                break;
            default:
                break;
        }
    }

    switch (idle_phase_) {
        case IdlePhase::Doze:
            return FaceState::Sleep;
        case IdlePhase::Skit:
            return skit_ == Skit::Dance ? FaceState::Dance : FaceState::Idle;
        default:
            return FaceState::Idle;
    }
}

bool FaceDisplay::SkitTarget(uint32_t now, float& x, float& y) {
    if (game_ != Game::None || idle_phase_ == IdlePhase::Picker) {
        return GameTarget(x, y);
    }
    if (idle_phase_ != IdlePhase::Skit || state_ != FaceState::Idle) {
        return false;
    }
    uint32_t t = now - skit_start_;
    float u = Clamp01(t / static_cast<float>(skit_len_));
    switch (skit_) {
        case Skit::Ball: {
            BallPose b = BallPlayAt(t, skit_flip_);
            if (!b.visible) return false;
            x = b.cx;
            y = b.cy;
            return true;
        }
        case Skit::BasketMake:
        case Skit::BasketMiss: {
            BallPose b = BasketBallAt(t, skit_ == Skit::BasketMake);
            if (!b.visible) {
                x = kRimX;  // mira el aro
                y = kRimY;
                return true;
            }
            x = b.cx;
            y = b.cy;
            return true;
        }
        case Skit::Plane: {
            FlyState p = PlaneAt(u, skit_flip_);
            x = p.x;
            y = p.y;
            return true;
        }
        case Skit::Bird: {
            FlyState b = BirdAt(u, t, skit_flip_);
            x = b.x;
            y = b.y;
            return true;
        }
        default:
            return false;
    }
}

void FaceDisplay::TweakSkitPose(Pose& p, uint32_t now) {
    if (idle_phase_ == IdlePhase::Invite || idle_phase_ == IdlePhase::Picker || game_ != Game::None) {
        if (state_ == FaceState::Idle) GameTweak(p, now);
        return;
    }
    if (idle_phase_ != IdlePhase::Skit || state_ != FaceState::Idle) {
        return;
    }
    uint32_t t = now - skit_start_;
    float env = SkitEnvelope(t, skit_len_);

    Mood m;
    switch (skit_) {
        case Skit::Ball: m = BallMood(t); break;
        case Skit::BasketMake: m = BasketMood(t, true); break;
        case Skit::BasketMiss: m = BasketMood(t, false); break;
        case Skit::Plane:
        case Skit::Bird:
            m.wow = Smooth(1.0f - (t - 600.0f) / 900.0f) * Smooth(t / 300.0f);  // al aparecer
            // El pájaro le da ternura: sonríe con los ojos abiertos (lo sigue mirando).
            m.smile = skit_ == Skit::Bird ? Smooth((t - 1500.0f) / 600.0f) : 0;
            break;
        default: break;
    }
    float wow = Clamp01(m.wow) * env;
    float happy = Clamp01(m.happy) * env;
    float sad = Clamp01(m.sad) * env;
    float smile = Clamp01(m.smile) * env * (1 - wow);

    // "¡Oh!": ojos grandes, cejas arriba y boca redonda.
    p.eye_h = Lerp(p.eye_h, 62 * 1.36f, wow);
    p.eye_top = Lerp(p.eye_top, 44 * 1.36f, wow);
    p.brow_y = Lerp(p.brow_y, (26 - 8) * 1.36f, wow);
    p.brow_opa = std::max(p.brow_opa, 0.9f * wow);
    p.mouth_w = Lerp(p.mouth_w, 14 * 1.36f, wow);
    p.mouth_h = Lerp(p.mouth_h, 14 * 1.36f, wow);

    // Contento: ojos en arco, sonrisa y cachetes.
    p.eye_opa *= 1 - happy;
    p.pupil_opa *= 1 - happy;
    p.arc_opa = std::max(p.arc_opa, happy);
    p.smile_opa = std::max(p.smile_opa, happy);
    p.cheek_opa = std::max(p.cheek_opa, 0.6f * happy);

    // Desilusionado (erró el tiro): cejas tristes, mirada abajo y boca en arco.
    p.brow_opa = std::max(p.brow_opa, 0.9f * sad);
    p.brow_y = Lerp(p.brow_y, 30 * 1.36f, sad);
    p.brow_l_rot = Lerp(p.brow_l_rot, -18, sad);
    p.brow_r_rot = Lerp(p.brow_r_rot, 18, sad);
    p.pupil_dy = Lerp(p.pupil_dy, 7 * 1.36f, sad);
    p.eye_h = Lerp(p.eye_h, 46 * 1.36f, sad);
    p.frown_opa = std::max(p.frown_opa, sad);

    // Sonrisa con ojos abiertos (pájaro)
    p.smile_opa = std::max(p.smile_opa, smile);
    p.cheek_opa = std::max(p.cheek_opa, 0.45f * smile);

    p.mouth_opa = Clamp01(1 - happy - sad - smile);
}

void FaceDisplay::SkitHeadMotion(uint32_t now, float& face_dx, float& face_dy, float& angle,
                                 float& scale) {
    if (idle_phase_ == IdlePhase::Invite || idle_phase_ == IdlePhase::Picker || game_ != Game::None) {
        if (state_ == FaceState::Idle) GameHeadMotion(now, face_dx, face_dy, angle, scale);
        return;
    }
    if (idle_phase_ != IdlePhase::Skit) {
        return;
    }
    uint32_t t = now - skit_start_;
    float env = SkitEnvelope(t, skit_len_);

    if (skit_ == Skit::Dance && state_ == FaceState::Dance) {
        // 120 bpm: balanceo de lado a lado cada dos tiempos y saltito en cada tiempo.
        float sway = sinf(2 * kPi * t / 1000.0f);
        angle += 9.0f * sway * env;
        face_dx += 7.0f * sway * env;
        face_dy += -6.0f * fabsf(sinf(kPi * t / 500.0f)) * env;
        return;
    }
    if (state_ != FaceState::Idle) {
        return;
    }

    float follow = 1.0f;  // cuánto gira la cabeza hacia lo que mira
    if (skit_ == Skit::Ball) {
        // Se tira para atrás cuando la pelota llega y le da un cabezazo hacia adelante.
        for (float c : {2650.0f, 6550.0f}) {
            float back = Smooth(W(t, c - 750, c - 230));        // se echa atrás
            float hit = Smooth(W(t, c - 230, c));               // cabezazo
            float rest = Smooth(W(t, c, c + 500));              // vuelve
            float s = 1 - 0.14f * back + 0.24f * hit - 0.10f * rest;
            if (t < c - 750 || t > c + 500) s = 1;
            scale *= s;
            if (t >= c - 750 && t <= c + 500) {
                face_dy += -8 * back * (1 - hit) + 3 * hit * (1 - rest);
            }
        }
        follow = 0.5f;
    } else if (skit_ == Skit::BasketMake || skit_ == Skit::BasketMiss) {
        // Se va para atrás (más chico, a la derecha), pica, tira y vuelve.
        float away = Smooth(W(t, 0, 900)) * (1 - Smooth(W(t, 8600, 9500)));
        scale *= 1 - 0.40f * away;
        face_dx += 40 * away;
        face_dy += 24 * away;
        if (t > 900 && t < 3700) {  // acompaña el pique
            float p = fmodf((t - 900) / 460.0f, 1.0f);
            face_dy += 2.5f * sinf(kPi * p);
        }
        // Agachada y salto para tirar
        face_dy += 6 * Hold(t, 3700, 3950, 3950, 4050) - 12 * Hold(t, 3950, 4150, 4200, 4600);
        if (skit_ == Skit::BasketMake) {  // festejo: saltitos
            float j = Hold(t, 5500, 5600, 6600, 6800);
            face_dy -= 7 * fabsf(sinf(kPi * (t - 5500) / 260.0f)) * j;
        } else {  // niega con la cabeza
            float n = Hold(t, 5700, 5800, 6600, 7000);
            angle += 7 * sinf(2 * kPi * (t - 5700) / 300.0f) * n;
        }
        follow = 0.35f;
    }

    float x, y;
    if (SkitTarget(now, x, y)) {
        float k = env * follow;
        face_dx += (Clamp01((x + 40) / 320.0f) * 12.0f - 6.0f) * k;
        face_dy += (std::min(std::max(y, 20.0f), 220.0f) - kCenter) * 0.035f * k;
        angle += (std::min(std::max(x, -20.0f), 260.0f) - kCenter) * 0.03f * k;
    }
}

void FaceDisplay::DrawSkit(uint32_t now) {
    DrawGame(now);  // aro / arco de los juegos interactivos (o los oculta)
    bool active = idle_phase_ == IdlePhase::Skit &&
                  (state_ == FaceState::Idle || state_ == FaceState::Dance);
    Skit skit = active ? skit_ : Skit::None;
    uint32_t t = now - skit_start_;
    float u = active ? Clamp01(t / static_cast<float>(skit_len_)) : 0;
    float env = active ? SkitEnvelope(t, skit_len_) : 0;
    bool basket = skit == Skit::BasketMake || skit == Skit::BasketMiss;

    // ---- Aro de básquet ----
    if (basket) {
        float hoop = Smooth(W(t, 0, 500)) * (1 - Smooth(W(t, 8900, 9500)));
        Place(hoop_pole_, 40, 112, 4, 78);
        Place(hoop_board_, 50, 58, 42, 30);
        Place(hoop_square_, 21, 19, 16, 12);
        // El aro tiembla si la pelota le pega; la red se estira cuando entra.
        float shake = skit == Skit::BasketMiss ? 2.5f * sinf(t * 0.09f) * Hold(t, 5300, 5320, 5500, 5800) : 0;
        Place(hoop_rim_, kRimX + shake, kRimY, kRimW, 5);
        float swish = skit == Skit::BasketMake ? Hold(t, 5350, 5500, 5550, 5900) : 0;
        float net_h = 18 * (1 + 0.35f * swish);
        Place(hoop_net_[0], kRimX - 10 + shake, kRimY + 2 + net_h / 2, 2, net_h);
        Rotate(hoop_net_[0], -14);
        Place(hoop_net_[1], kRimX + 10 + shake, kRimY + 2 + net_h / 2, 2, net_h);
        Rotate(hoop_net_[1], 14);
        Place(hoop_net_[2], kRimX + shake, kRimY + 2 + net_h / 2, 2, net_h);
        Place(hoop_net_[3], kRimX + shake, kRimY + 2 + net_h, 16, 2);
        Show(hoop_pole_, hoop);
        Show(hoop_board_, hoop);
        Show(hoop_rim_, hoop);
        for (auto* n : hoop_net_) Show(n, 0.8f * hoop);
    } else {
        Hide(hoop_pole_);
        Hide(hoop_board_);
        Hide(hoop_rim_);
        for (auto* n : hoop_net_) Hide(n);
    }

    // ---- Pelota (de playa o de básquet) ----
    BallPose b;
    if (skit == Skit::Ball) {
        b = BallPlayAt(t, skit_flip_);
    } else if (basket) {
        b = BasketBallAt(t, skit == Skit::BasketMake);
    }
    if (b.visible) {
        int style = basket ? 1 : 0;
        if (style != ball_style_) {
            ball_style_ = style;
            lv_obj_set_style_bg_color(ball_, lv_color_hex(style ? 0xf07a2e : 0xff8a4c), 0);
            lv_obj_set_style_bg_grad_color(ball_, lv_color_hex(style ? 0xa2460f : 0xb93b0c), 0);
            lv_obj_set_style_bg_color(ball_band_, lv_color_hex(style ? 0x4a230a : 0xffd25a), 0);
        }
        // Aplastada al tocar el piso, estirada al subir rápido.
        float ground = Clamp01(1 - b.height / (b.r * 0.8f));
        float w = 2 * b.r * (1 + 0.2f * ground);
        float h = 2 * b.r * (1 - 0.18f * ground);
        float cy = b.cy + b.r - h / 2;  // apoyada abajo al aplastarse

        float lift = Clamp01(b.height / 90.0f);
        float sw = 2 * b.r * 1.3f * (1 - 0.5f * lift);
        Place(shadow_, b.gx, b.gy + 2, sw, sw * 0.28f);
        Show(shadow_, 0.55f * (1 - 0.55f * lift) * env);

        Place(ball_, b.cx, cy, w, h);
        Show(ball_, env);
        // La franja se desliza de un lado al otro y se afina en los bordes: parece que gira.
        float phase = fmodf(fabsf(b.spin), 1.0f);
        if (b.spin < 0) phase = 1 - phase;
        float side = phase * 2 - 1;
        float band_ratio = basket ? 0.16f : 0.6f;
        float bw = std::max(1.0f, b.r * band_ratio * (1 - 0.65f * fabsf(side)) * 2);
        Place(ball_band_, w / 2 + side * w * 0.55f, h / 2, bw, h);
        Place(ball_shine_, w * 0.32f, h * 0.28f, b.r * 0.55f, b.r * 0.42f);
    } else if (game_ == Game::None) {  // en los juegos la pelota la maneja face_game.cc
        Hide(shadow_);
        Hide(ball_);
    }

    // ---- Avión ----
    if (skit == Skit::Plane) {
        FlyState p = PlaneAt(u, skit_flip_);
        float s = p.s;
        Place(plane_body_, p.x, p.y, 48 * s, 11 * s);
        Show(plane_body_, env);
        float bw = 48 * s, bh = 11 * s;
        for (int i = 0; i < 3; i++) {
            float fx = 0.52f + 0.13f * i;
            float wx = p.dir > 0 ? bw * fx : bw * (1 - fx);
            Place(plane_window_[i], wx, bh * 0.45f, bh * 0.36f, bh * 0.36f);
        }
        Place(plane_wing_, p.x - p.dir * 2 * s, p.y + 6 * s, 14 * s, 26 * s);
        Rotate(plane_wing_, -25 * p.dir);
        Show(plane_wing_, env);
        Place(plane_tail_, p.x - p.dir * 21 * s, p.y - 8 * s, 9 * s, 14 * s);
        Rotate(plane_tail_, -20 * p.dir);
        Show(plane_tail_, env);
        Place(plane_light_, p.x - p.dir * 23 * s, p.y - 14 * s, 4.5f * s, 4.5f * s);
        Show(plane_light_, (t % 700) < 220 ? env : 0);
        for (int k = 0; k < 6; k++) {
            float uk = u - (k + 1) * 0.035f;
            if (uk < 0) {
                Hide(trail_[k]);
                continue;
            }
            FlyState q = PlaneAt(uk, skit_flip_);
            float d = (6.0f - k * 0.8f) * q.s;
            Place(trail_[k], q.x - q.dir * 26 * q.s, q.y + 1, d, d);
            Show(trail_[k], 0.45f * (1 - k / 6.0f) * env);
        }
    } else {
        Hide(plane_body_);
        Hide(plane_wing_);
        Hide(plane_tail_);
        Hide(plane_light_);
        for (auto* dot : trail_) Hide(dot);
    }

    // ---- Pájaro ----
    if (skit == Skit::Bird) {
        FlyState b2 = BirdAt(u, t, skit_flip_);
        float s = b2.s;
        float flap = sinf(t * 2 * kPi * 4.5f / 1000.0f);  // 4,5 aleteos por segundo
        Place(bird_body_, b2.x, b2.y, 22 * s, 14 * s);
        Show(bird_body_, env);
        Place(bird_head_, b2.x + b2.dir * 11 * s, b2.y - 5 * s, 12 * s, 12 * s);
        Show(bird_head_, env);
        float hd = 12 * s;
        Place(bird_eye_, b2.dir > 0 ? hd * 0.66f : hd * 0.34f, hd * 0.42f, 3 * s, 3 * s);
        Place(bird_beak_, b2.x + b2.dir * 18 * s, b2.y - 4 * s, 6 * s, 6 * s);
        Rotate(bird_beak_, 45);
        Show(bird_beak_, env);
        for (int i = 0; i < 2; i++) {
            float wx = b2.x - b2.dir * (2 + i * 3) * s;
            float wy = b2.y - 4 * s - 9 * s;
            Place(bird_wing_[i], wx, wy, 7 * s, 18 * s);
            float base = i == 0 ? -30.0f : -15.0f;
            Rotate(bird_wing_[i], -b2.dir * (base + 40.0f * flap));
            Show(bird_wing_[i], env * (i == 0 ? 0.85f : 1.0f));
        }
    } else {
        Hide(bird_body_);
        Hide(bird_head_);
        Hide(bird_beak_);
        for (auto* w : bird_wing_) Hide(w);
    }

    // ---- Notas del baile ----
    if (skit == Skit::Dance) {
        static const uint32_t kOffsets[3] = {0, 570, 1130};
        for (int i = 0; i < 3; i++) {
            float v = ((t + 1700 - kOffsets[i]) % 1700) / 1700.0f;
            bool right = i % 2 == 1;
            float x = right ? 205 - 12 * v : 35 + 12 * v;
            x += 9 * sinf(2 * kPi * v * 1.5f);
            float y = 228 - 175 * v;
            float sc = 0.8f + 0.6f * v;
            float o = v < 0.15f ? v / 0.15f : (v > 0.75f ? (1 - v) / 0.25f : 1.0f);
            o *= env * (t < kOffsets[i] ? 0 : 1);
            Place(note_head_[i], x, y, 11 * sc, 9 * sc);
            Place(note_stem_[i], x + 4.5f * sc, y - 9 * sc, 2.5f * sc, 18 * sc);
            Place(note_flag_[i], x + 8.5f * sc, y - 16 * sc, 8 * sc, 3.5f * sc);
            Rotate(note_flag_[i], 25);
            Show(note_head_[i], o);
            Show(note_stem_[i], o);
            Show(note_flag_[i], o);
        }
    } else {
        for (int i = 0; i < 3; i++) {
            Hide(note_head_[i]);
            Hide(note_stem_[i]);
            Hide(note_flag_[i]);
        }
    }
}
