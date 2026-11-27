// Modo descanso (HTML "Modo descanso"): lo que hace el cubo cuando no lo usás. Un "director"
// elige qué hacer (pájaro, avión, pelotita, mirar la hora, dormirse, invitar a jugar), nunca
// repite seguido y deja ratos de calma. Nada está grabado: cada pasada usa números al azar y
// la mirada, los párpados y las cejas siguen su objetivo con resortes (un poco de retraso y
// rebote, como un ojo de verdad).
//
// Corre en el timer de LVGL (33 ms). En descanso no hay audio, pero igual solo se mueven
// objetos chicos (ojos, pájaro, pelota). Al oír "Jarvis" o llegar un aviso, WantedScreen()
// saca esta pantalla al instante.

#include "face_display.h"
#include "face_screens.h"

#include <esp_log.h>
#include <esp_random.h>

#include <cmath>
#include <ctime>

#define TAG "FaceRest"

using namespace fw;

namespace {

constexpr float kBallD = 22;

float Rnd(float a, float b) { return a + (b - a) * ((esp_random() % 10000) / 10000.0f); }
bool Coin(float p) { return (esp_random() % 10000) / 10000.0f < p; }

void Up(RestSpring& s, float f) {
    s.v += (s.t - s.x) * s.k * f;
    s.v *= powf(s.d, f);
    s.x += s.v * f;
}

// Hacia dónde mira (px de pantalla).
void Look(RestState& r, float x, float y) {
    r.px.t = Clamp((x - 120) / 120 * 12, -11, 11);
    r.py.t = Clamp((y - 106) / 110 * 17, -15, 16);
}

void SetM(RestState& r, int m) { r.mouth = m; }

// Cara tranquila.
void Calm(RestState& r) {
    r.sl.t = 0.12f;
    r.bo.t = 0;
    r.by.t = 0;
    r.bt.t = 0;
    r.ck.t = 0;
    r.cv.t = 0;
    r.sc.t = 1;
    r.fy.t = 0;
    SetM(r, 0);
}

void SetRadius(lv_obj_t* o, int v) {
    if (lv_obj_get_style_radius(o, LV_PART_MAIN) != v) lv_obj_set_style_radius(o, v, 0);
}

lv_obj_t* Holder(lv_obj_t* parent, int w, int h) {
    lv_obj_t* o = lv_obj_create(parent);
    Plain(o);
    lv_obj_set_size(o, w, h);
    lv_obj_add_flag(o, LV_OBJ_FLAG_OVERFLOW_VISIBLE);  // alas, pico y alerones salen del cuadro
    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    return o;
}

lv_obj_t* Bubble(lv_obj_t* parent, const lv_font_t* font, const char* text, int padh) {
    lv_obj_t* b = Text(parent, font, 0x000000, 0, 14, 0, text);
    lv_obj_set_style_bg_color(b, lv_color_hex(kWhite), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, 16, 0);
    lv_obj_set_style_pad_hor(b, padh, 0);
    lv_obj_set_style_pad_ver(b, 6, 0);
    lv_obj_align(b, LV_ALIGN_TOP_MID, 0, 14);
    lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
    return b;
}

// Las piezas del pájaro, espejadas según hacia dónde vuela.
void BirdLayout(RestState& r) {
    const int d = r.b_dir;
    auto mx = [d](float x, float w) { return d > 0 ? x : 24 - x - w; };
    Put(r.bird_body, 0, 0, 24, 15);
    Put(r.bird_eye, mx(16, 3), 3, 3, 3);
    Put(r.bird_beak, mx(22, 5), 5, 5, 5);
    // el ala se acomoda en cada cuadro (aleteo)
}

void PlaneLayout(RestState& r) {
    const int d = r.a_dir;
    auto mx = [d](float x, float w) { return d > 0 ? x : 34 - x - w; };
    Put(r.plane_part[0], 0, 6, 34, 4);                  // fuselaje
    Put(r.plane_part[1], mx(14, 16), 2, 16, 4);         // ala de arriba
    Put(r.plane_part[2], mx(14, 16), 10, 16, 4);        // ala de abajo
    Put(r.plane_part[3], mx(1, 8), 3, 8, 3);            // cola de arriba
    Put(r.plane_part[4], mx(1, 8), 10, 8, 3);           // cola de abajo
    const float a = d > 0 ? 28.0f : -28.0f;
    Rot(r.plane_part[1], -a);
    Rot(r.plane_part[2], a);
    Rot(r.plane_part[3], -a * 0.6f);
    Rot(r.plane_part[4], a * 0.6f);
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Construcción

void FaceDisplay::BuildRest(lv_obj_t* L) {
    RestState& r = scr_->rest;
    for (int j = 0; j < 2; j++) {
        float x = j ? 147 : 59;
        r.brow[j] = Box(L, kWhite, 5, x, 40, 34, 5);
        r.eye[j] = MakeEye(L);
        r.lid[j] = Box(r.eye[j].eye, 0x000000, 0, -2, 0, 58, 1);  // párpado
        r.cheek[j] = Box(L, kCheek, LV_RADIUS_CIRCLE, j ? 186 : 26, 150, 28, 14);
    }
    r.m_bar = Box(L, kWhite, 7, 108, 186, 24, 7);
    r.m_smile = Arc(L, 102, 168, 36, 0, 180, 5, kWhite);
    r.m_frown = Arc(L, 107, 190, 26, 180, 360, 5, kWhite);

    // Estela del avión (se desvanece de un lado al otro).
    r.trail = Box(L, kWhite, 1, 0, 0, 1, 2);
    lv_obj_set_style_bg_opa(r.trail, 110, 0);
    lv_obj_add_flag(r.trail, LV_OBJ_FLAG_HIDDEN);
    // Avión
    r.plane = Holder(L, 34, 16);
    for (auto& part : r.plane_part) part = Box(r.plane, kWhite, 2, 0, 0, 4, 4);
    PlaneLayout(r);
    // Pájaro
    r.bird = Holder(L, 24, 15);
    r.bird_wing = Box(r.bird, 0x6fb6ef, 6, 5, -7, 12, 10);
    r.bird_body = Box(r.bird, 0x9fd3ff, 8, 0, 0, 24, 15);
    r.bird_eye = Box(r.bird, 0x0d1114, LV_RADIUS_CIRCLE, 16, 3, 3, 3);
    r.bird_beak = Box(r.bird, kOrange, 1, 22, 5, 5, 5);
    Rot(r.bird_beak, 45);
    BirdLayout(r);
    // Pelota (la misma para la pelotita y para la invitación)
    r.ball = Football(L, 0, 0, kBallD);
    lv_obj_add_flag(r.ball, LV_OBJ_FLAG_HIDDEN);
    // Hora
    r.clock = Text(L, &font_noto_sans_basic_30_4, kOrange, 0, 178, 240, "00:00");
    lv_obj_add_flag(r.clock, LV_OBJ_FLAG_HIDDEN);
    // zZ
    r.zz[0] = Text(L, &font_noto_sans_basic_20_4, kOrange, 200, 26, 0, "z");
    r.zz[1] = Text(L, &font_noto_sans_basic_14_1, kOrange, 206, 26, 0, "Z");
    lv_obj_add_flag(r.zz[0], LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(r.zz[1], LV_OBJ_FLAG_HIDDEN);
    // Globo de texto
    r.tail = Box(L, kWhite, 2, 115, 44, 10, 10);
    Rot(r.tail, 45);
    lv_obj_add_flag(r.tail, LV_OBJ_FLAG_HIDDEN);
    r.bub_big = Bubble(L, &font_noto_sans_basic_20_4, "\xc2\xbf" "Jugamos?", 16);
    r.bub_small = Bubble(L, &font_noto_sans_basic_16_4, "", 12);
}

void FaceDisplay::RestReset() {
    RestState& r = scr_->rest;
    r.beh = RestBeh::None;
    r.tap = false;
    r.last_ms = 0;
    r.bub_kind = 0;
    r.bub_a = r.bub_target = 0;
    r.clock_a = r.clock_target = 0;
    r.zz_a = r.zz_target = 0;
    r.idle_to = r.T + Rnd(3, 8);
    r.next_sac = 0;
    Flag(r.bird, true);
    Flag(r.plane, true);
    Flag(r.trail, true);
    Flag(r.ball, true);
    Flag(r.clock, true);
    Flag(r.bub_big, true);
    Flag(r.bub_small, true);
    Flag(r.tail, true);
    Calm(r);
}

// ---------------------------------------------------------------------------------------------
// Comportamientos

void FaceDisplay::RestStart(int b) {
    RestState& r = scr_->rest;
    RestReset();
    r.beh = static_cast<RestBeh>(b);
    r.last = r.beh;
    switch (r.beh) {
        case RestBeh::Bird:
            r.b_dir = Coin(0.5f) ? 1 : -1;
            r.b_x = r.b_dir > 0 ? -30 : 270;
            r.b_base = Rnd(64, 150);
            r.b_sp = Rnd(70, 105);
            r.b_land = Coin(0.45f);
            r.b_lx = Rnd(80, 160);
            r.b_ph = 0;
            r.b_pt = 0;
            r.b_perch = Rnd(2.4f, 2.6f);
            BirdLayout(r);
            break;
        case RestBeh::Plane:
            r.a_dir = Coin(0.5f) ? 1 : -1;
            r.a_x = r.a_dir > 0 ? -40 : 274;
            r.a_y = Rnd(18, 40);
            r.a_s0 = r.a_x;
            r.a_sp = Rnd(38, 52);
            r.a_ph = 0;
            r.a_pt = 0;
            PlaneLayout(r);
            Flag(r.plane, false);
            Flag(r.trail, false);
            break;
        case RestBeh::Ball: {
            const float eyes[2] = {76, 164};
            r.p_x = eyes[Coin(0.5f) ? 0 : 1] + Rnd(-8, 8) - 11;
            r.p_y = -26;
            r.p_vx = 0;
            r.p_vy = 40;
            r.p_n = 0;
            r.p_max = static_cast<int>(Rnd(2, 7));
            r.p_ph = 0;
            r.p_pt = 0;
            r.p_rot = 0;
            r.p_missed = false;
            Flag(r.ball, false);
            break;
        }
        case RestBeh::Clock:
            r.c_pt = 0;
            break;
        case RestBeh::Sleep: {
            int nods = Coin(0.5f) ? 1 : 2;
            int n = 0;
            auto add = [&](float dur, float target, int tag) {
                r.s_dur[n] = dur;
                r.s_target[n] = target;
                r.s_tag[n] = tag;
                n++;
            };
            add(1.8f, 0.55f, 0);
            add(1.0f, 0.85f, 0);
            for (int i = 0; i < nods; i++) {
                add(0.25f, 0.2f, 1);   // se despierta de golpe
                add(1.4f, 0.6f, 0);
                add(0.9f, 0.88f, 0);
            }
            add(1.4f, 1.0f, 2);        // zZ
            add(Rnd(4, 6), 1.0f, 3);   // dormido
            add(0.35f, 0.0f, 4);       // despierta
            add(1.0f, 0.0f, 0);
            r.s_n = n;
            r.s_idx = 0;
            r.s_st = 0;
            r.s_pt = 0;
            r.s_from = r.sl.x;
            break;
        }
        case RestBeh::Invite:
            r.i_ph = 0;
            r.i_pt = 0;
            r.i_v = Rnd(0, 1);
            r.i_yy = 198;
            r.i_bx = 172;
            r.i_vx = 0;
            r.i_rot = 0;
            r.tap = false;
            r.bub_kind = 1;
            r.bub_target = 1;
            Flag(r.ball, false);
            break;
        default:
            break;
    }
}

// 0 = sigue, 1 = terminó, 2 = pasa a la pelotita
int FaceDisplay::RestStep(float dt, uint32_t now) {
    RestState& r = scr_->rest;
    const float T = r.T;
    switch (r.beh) {
        case RestBeh::Bird: {
            r.b_pt += dt;
            float y = 0, flap = sinf(T * 22);
            const float dir = static_cast<float>(r.b_dir);
            switch (r.b_ph) {
                case 0:  // oyó algo: mira hacia el borde por donde va a entrar
                    Look(r, dir > 0 ? 0 : 240, r.b_base);
                    r.bo.t = 0.4f;
                    r.by.t = -2;
                    y = -99;
                    if (r.b_pt > 0.7f) { r.b_ph = 1; r.b_pt = 0; }
                    break;
                case 1:  // vuela
                    r.b_x += dir * r.b_sp * dt;
                    y = r.b_base + sinf(T * 3.2f) * 9;
                    if (r.b_land && ((dir > 0 && r.b_x > r.b_lx) || (dir < 0 && r.b_x < r.b_lx))) {
                        r.b_ph = 2; r.b_pt = 0; r.b_ox = r.b_x; r.b_oy = y;
                    }
                    if (r.b_x < -40 || r.b_x > 280) { r.b_ph = 5; r.b_pt = 0; }
                    break;
                case 2: {  // se posa arriba de la cabeza
                    float k = std::min(1.0f, r.b_pt / 0.9f), e = 1 - powf(1 - k, 3);
                    r.b_x = r.b_ox + (r.b_lx + dir * 14 - r.b_ox) * e;
                    y = r.b_oy + (16 - r.b_oy) * e - sinf(k * kPi) * 18;
                    if (k >= 1) { r.b_ph = 3; r.b_pt = 0; r.b_hop = Rnd(0.8f, 1.6f); }
                    break;
                }
                case 3: {  // posado: lo mira bizco y sonríe
                    float hopping = (r.b_pt > r.b_hop && r.b_pt < r.b_hop + 0.45f) ? 8.0f : 0.0f;
                    y = 16 - std::max(0.0f, sinf((r.b_pt - r.b_hop) * 7)) * hopping;
                    flap = -0.2f;
                    r.cv.t = 5;
                    SetM(r, 2);
                    r.ck.t = 0.6f;
                    if (r.b_pt > r.b_perch) { r.b_ph = 4; r.b_pt = 0; r.b_ox = r.b_x; r.cv.t = 0; r.ck.t = 0; }
                    break;
                }
                case 4:  // se va volando
                    r.b_x += dir * 130 * dt;
                    y = 16 - r.b_pt * 50 + sinf(T * 3) * 4;
                    if (r.b_x < -40 || r.b_x > 280 || y < -30) { r.b_ph = 5; r.b_pt = 0; }
                    break;
                default:
                    break;
            }
            if (r.b_ph >= 1 && r.b_ph <= 4) {
                Flag(r.bird, false);
                Put(r.bird, r.b_x, y, 24, 15);
                float wh = std::max(1.0f, 10 * fabsf(flap * 0.9f));
                Put(r.bird_wing, r.b_dir > 0 ? 5 : 7, flap >= 0 ? 3 - wh : 3, 12, wh);
                Look(r, r.b_x + 12, y + 8);
                if (r.b_ph == 1) {
                    bool near = fabsf(r.b_x - 120) < 75;
                    r.bo.t = near ? 0.9f : 0.4f;
                    r.by.t = near ? -7 : -2;
                    SetM(r, near ? 1 : 0);
                }
            }
            if (r.b_ph == 2 || r.b_ph == 3) {
                r.bo.t = 0.9f;
                r.by.t = -8;
            }
            if (r.b_ph == 5) {
                Flag(r.bird, true);
                SetM(r, 0);
                r.bo.t = 0.3f;
                if (r.b_pt > 0.8f) return 1;
            }
            return 0;
        }
        case RestBeh::Plane: {
            r.a_pt += dt;
            const float dir = static_cast<float>(r.a_dir);
            if (r.a_ph == 0) {
                r.a_x += dir * r.a_sp * dt;
                float yy = r.a_y + sinf(T * 0.8f) * 2;
                Put(r.plane, r.a_x, yy, 34, 16);
                float a = dir > 0 ? r.a_s0 + 6 : r.a_x + 28;
                float b = dir > 0 ? r.a_x + 4 : r.a_s0 + 28;
                Put(r.trail, std::min(a, b), yy + 7, std::max(1.0f, fabsf(b - a)), 2);
                Look(r, r.a_x + 17, yy + 8);
                r.bo.t = 0.6f;
                r.by.t = -4;
                r.sl.t = 0.02f;
                SetM(r, fabsf(r.a_x - 120) < 50 ? 1 : 0);
                if (r.a_x < -50 || r.a_x > 290) { r.a_ph = 1; r.a_pt = 0; }
            } else {
                Show(r.trail, std::max(0.0f, 1 - r.a_pt / 1.4f) * 0.43f);
                Look(r, dir > 0 ? 240 : 0, 40);
                SetM(r, 0);
                if (r.a_pt > 1.5f) return 1;
            }
            return 0;
        }
        case RestBeh::Ball: {
            const float g = 640;
            const float eyes[2] = {76, 164};
            r.p_pt += dt;
            if (r.p_ph == 0 || r.p_ph == 1) {  // 0 = en el aire, 1 = se va
                r.p_vy += g * dt;
                r.p_x += r.p_vx * dt;
                r.p_y += r.p_vy * dt;
                r.p_rot += r.p_vx * dt * 5;
                float cx = r.p_x + 11, top = 68 + r.fy.x;
                if (r.p_ph == 0 && r.p_vy > 0 && r.p_y + 22 >= top && r.p_y + 22 < top + 22) {
                    bool hit_l = cx > 49 && cx < 103, hit_r = cx > 137 && cx < 191;
                    if (hit_l || hit_r) {  // cabeceo con el ojo
                        r.p_n++;
                        (hit_l ? r.sqL : r.sqR).x = 0.78f;
                        r.fy.v -= 2.5f;
                        r.bo.x = 0.9f;
                        r.by.x = -9;
                        if (r.p_n < r.p_max) {
                            float aim = Coin(0.85f) ? eyes[Coin(0.5f) ? 0 : 1] + Rnd(-14, 14) : Rnd(104, 136);
                            r.p_vy = -Rnd(330, 400);
                            float ta = 2 * -r.p_vy / g;
                            r.p_vx = (aim - cx) / ta;
                        } else {  // la manda afuera de un cabezazo
                            r.p_vy = -400;
                            r.p_vx = (cx < 120 ? -1 : 1) * Rnd(140, 170);
                            r.p_ph = 1;
                            if (r.p_n >= 4) { SetM(r, 2); r.ck.t = 0.7f; }  // se mantuvo: festeja
                        }
                    }
                }
                if (r.p_y >= 218) {
                    r.p_y = 218;
                    if (r.p_ph == 0 && !r.p_missed) {  // se le escapó: cara triste
                        r.p_missed = true;
                        SetM(r, 3);
                        r.bt.t = 1;
                        r.bo.t = 0.9f;
                    }
                    r.p_vy = -r.p_vy * 0.5f;
                    r.p_vx = r.p_vx == 0 ? Rnd(-90, 90) : r.p_vx * 0.85f;
                    if (fabsf(r.p_vy) < 70) { r.p_vy = 0; r.p_ph = 2; }
                }
                if (r.p_x < -40 || r.p_x > 280) { r.p_ph = 3; r.p_pt = 0; }
            } else if (r.p_ph == 2) {  // rueda por el piso
                r.p_x += r.p_vx * dt;
                r.p_rot += r.p_vx * dt * 5;
                r.p_vx *= 0.995f;
                if (r.p_x < -40 || r.p_x > 280) { r.p_ph = 3; r.p_pt = 0; }
            } else {
                Flag(r.ball, true);
                if (r.p_pt > 0.9f) { r.bt.t = 0; return 1; }
            }
            if (r.p_ph != 3) {
                Put(r.ball, r.p_x, r.p_y, kBallD, kBallD);
                Rot(r.ball, fmodf(r.p_rot, 360.0f));
                Look(r, r.p_x + 11, r.p_y + 11);
                if (r.p_ph == 0) {
                    r.bo.t = r.p_vy < 0 ? 0.8f : 0.4f;
                    r.by.t = r.p_vy < 0 ? -6 : -2;
                    if (!r.p_missed && r.mouth != 2 && r.mouth != 3) SetM(r, r.p_y < 50 ? 1 : 0);
                }
            }
            return 0;
        }
        case RestBeh::Clock: {
            r.c_pt += dt;
            if (r.c_pt < 0.5f) {
                Look(r, 120, 230);
            } else if (r.c_pt < 4) {
                if (r.clock_target == 0) {
                    time_t t = time(nullptr);
                    struct tm tm_now;
                    gmtime_r(&t, &tm_now);  // el reloj del cubo ya está en hora local
                    char h[8];
                    snprintf(h, sizeof(h), "%02d:%02d", tm_now.tm_hour, tm_now.tm_min);
                    SetText(r.clock, h);
                    r.clock_target = 1;
                    SetM(r, 4);
                }
                Look(r, 120 + sinf(r.c_pt * 1.2f) * 6, 235);
                r.bo.t = 0.5f;
                r.by.t = -3;
            } else {
                r.clock_target = 0;
                Look(r, 120, 110);
                SetM(r, 0);
                r.bo.t = 0;
                if (r.c_pt > 4.8f) return 1;
            }
            return 0;
        }
        case RestBeh::Sleep: {
            r.s_pt += dt;
            r.s_st += dt;
            if (r.s_idx >= r.s_n) return 1;
            float dur = r.s_dur[r.s_idx], target = r.s_target[r.s_idx];
            int tag = r.s_tag[r.s_idx];
            float k = std::min(1.0f, r.s_st / dur);
            r.sl.x = r.s_from + (target - r.s_from) * (1 - (1 - k) * (1 - k));
            r.sl.v = 0;
            r.sl.t = r.sl.x;
            if (tag == 1) {
                r.bo.t = 0.9f;
                r.by.t = -8;
            } else if (tag != 4) {
                r.bo.t = 0;
                r.by.t = 0;
            }
            if (tag == 2 && k > 0.5f) r.zz_target = 1;
            if (tag == 3) {
                r.fy.t = sinf(r.s_pt * 1.7f) * 2.2f;
                r.py.t = 6;
                r.px.t = 0;
            }
            if (tag == 4) {
                r.zz_target = 0;
                r.bo.t = 0.9f;
                r.by.t = -9;
                r.sc.t = 1.07f;
                r.fy.t = 0;
                r.py.t = 0;
            }
            if (r.sl.x > 0.8f) SetM(r, 0);
            if (k >= 1) {
                r.s_idx++;
                r.s_st = 0;
                r.s_from = r.sl.x;
                if (r.s_idx >= r.s_n) {
                    r.sc.t = 1;
                    r.next_blink = r.T + 0.2f;
                    r.dbl = true;
                    return 1;
                }
            }
            return 0;
        }
        case RestBeh::Invite: {
            r.i_pt += dt;
            auto say = [&](const char* text) {
                SetText(r.bub_small, text);
                r.bub_kind = 2;
                r.bub_target = 1;
            };
            switch (r.i_ph) {
                case 0:  // pregunta: la pelota pica, cachetes y sonrisa
                    r.i_yy = 198 - fabsf(sinf(r.i_pt * 4.2f)) * 30;
                    r.i_rot = r.i_pt * 90;
                    Look(r, r.i_bx + 11, r.i_yy + 11);
                    SetM(r, 2);
                    r.ck.t = 0.6f;
                    r.bo.t = 0.8f;
                    r.by.t = -6;
                    if (r.tap) {
                        r.i_ph = 1; r.i_pt = 0;
                        say("\xc2\xa1" "Dale!");
                        ESP_LOGI(TAG, "Invite accepted");
                    } else if (r.i_pt > 5.5f) {
                        r.i_pt = 0;
                        if (r.i_v < 0.35f) {
                            r.i_ph = 3;
                            say("Juego solo, entonces");
                        } else {
                            r.i_ph = 2;
                            say(r.i_v < 0.7f ? "Bueno, otro d\xc3\xad" "a" : "Otra vez ser\xc3\xa1");
                            r.i_vx = (Coin(0.5f) ? -1 : 1) * Rnd(55, 75);
                        }
                        ESP_LOGI(TAG, "Invite ignored");
                    }
                    break;
                case 1:  // aceptó: festeja y abre el menú
                    r.i_yy = 198 - fabsf(sinf(r.i_pt * 6)) * 36;
                    r.i_rot += dt * 300;
                    Look(r, r.i_bx + 11, r.i_yy);
                    r.sc.t = 1.06f;
                    r.ck.t = 0.9f;
                    r.by.t = -9;
                    SetM(r, 2);
                    if (r.i_pt > 1.6f) {
                        r.sc.t = 1;
                        r.bub_target = 0;
                        Flag(r.ball, true);
                        OpenPicker(now);
                        return 1;
                    }
                    break;
                case 2:  // no le contestaste: suspira y mira cómo se le va la pelota
                    r.i_yy = std::min(198.0f, r.i_yy + 60 * dt);
                    if (r.i_pt > 0.7f) {
                        r.i_bx += r.i_vx * dt;
                        r.i_rot += r.i_vx * dt * 5;
                    }
                    Look(r, r.i_bx + 11, r.i_yy + 30);
                    r.ck.t = 0;
                    r.bo.t = r.i_pt > 2.4f ? 0.8f : 0;
                    r.bt.t = 0.9f;
                    r.by.t = -2;
                    r.sl.t = 0.35f;
                    SetM(r, r.i_pt < 2.6f ? 3 : 0);
                    if (r.i_pt > 0.4f && r.i_pt < 1.2f) { r.fy.t = 4; r.sc.t = 0.97f; }
                    else { r.fy.t = 0; r.sc.t = 1; }
                    if (r.i_pt > 2.4f) r.bub_target = 0;
                    if (r.i_bx < -30 || r.i_bx > 270) Flag(r.ball, true);
                    if (r.i_pt > 4) {
                        r.bt.t = 0;
                        r.bo.t = 0;
                        r.sl.t = 0.12f;
                        return 1;
                    }
                    break;
                default:  // juega solo
                    Look(r, 120, 120);
                    SetM(r, 2);
                    r.ck.t = 0.3f;
                    if (r.i_pt > 1.6f) {
                        r.bub_target = 0;
                        return 2;
                    }
                    break;
            }
            if (r.i_ph != 3) {
                Put(r.ball, r.i_bx, r.i_yy, kBallD, kBallD);
                Rot(r.ball, fmodf(r.i_rot, 360.0f));
            }
            return 0;
        }
        default:
            return 0;
    }
}

// ---------------------------------------------------------------------------------------------
// Cuadro

void FaceDisplay::DrawRest(uint32_t now) {
    RestState& r = scr_->rest;
    float dt = r.last_ms == 0 ? 0.016f : std::min(0.05f, (now - r.last_ms) / 1000.0f);
    r.last_ms = now;
    if (dt <= 0) dt = 0.001f;
    r.T += dt;
    const float f = dt * 60;

    // Director
    if (r.beh != RestBeh::None) {
        bool was_invite = r.beh == RestBeh::Invite;
        int res = RestStep(dt, now);
        if (res == 2) {
            RestStart(static_cast<int>(RestBeh::Ball));  // "Juego solo, entonces"
        } else if (res == 1) {
            RestReset();
            r.idle_to = r.T + Rnd(20, 60);  // ratos de calma entre comportamientos
            if (was_invite) next_invite_ = now + 180000 + esp_random() % 180000;
            if (screen_ != Screen::Rest) return;  // aceptó: ya abrió el menú
        }
    } else {
        // Mirando alrededor: sacadas rápidas, respira apenas.
        if (r.T > r.next_sac) {
            float x = Rnd(0, 1);
            if (x < 0.55f) Look(r, 120 + Rnd(-25, 25), 106 + Rnd(-15, 15));
            else if (x < 0.8f) Look(r, Coin(0.5f) ? Rnd(0, 30) : Rnd(210, 240), Rnd(80, 140));
            else Look(r, 120, Rnd(170, 210));
            r.next_sac = r.T + Rnd(0.8f, 3.2f);
        }
        r.fy.t = sinf(r.T * 1.1f) * 1.2f;
        if (r.T > r.idle_to) {
            // El director: nunca repite seguido; la invitación solo cuando toca y poco seguido.
            time_t t = time(nullptr);
            struct tm tm_now;
            gmtime_r(&t, &tm_now);
            bool clock_ok = tm_now.tm_year + 1900 >= 2025;
            bool night = tm_now.tm_hour >= 22 || tm_now.tm_hour < 7;
            bool invite_ok = static_cast<int32_t>(now - next_invite_) >= 0;
            struct { RestBeh b; float w; } opts[] = {
                {RestBeh::Bird, 3}, {RestBeh::Plane, 2}, {RestBeh::Ball, 3},
                {RestBeh::Clock, clock_ok ? 2.0f : 0.0f}, {RestBeh::Sleep, night ? 5.0f : 1.5f},
                {RestBeh::Invite, invite_ok ? 4.0f : 0.0f}};
            float total = 0;
            for (auto& o : opts) {
                if (o.b == r.last) o.w = 0;
                total += o.w;
            }
            float pick = Rnd(0, total);
            RestBeh chosen = RestBeh::Bird;
            for (auto& o : opts) {
                pick -= o.w;
                if (o.w > 0 && pick <= 0) { chosen = o.b; break; }
            }
            ESP_LOGI(TAG, "Rest behavior %d", static_cast<int>(chosen));
            RestStart(static_cast<int>(chosen));
        }
    }

    // Parpadeo irregular (a veces doble)
    if (r.T > r.next_blink && r.sl.t < 0.7f) {
        r.blink_t = 0.001f;
        r.next_blink = r.dbl ? r.T + 0.28f : r.T + Rnd(1.8f, 5.5f);
        r.dbl = !r.dbl && Coin(0.2f);
    }
    float bk = 1;
    if (r.blink_t > 0) {
        r.blink_t += dt;
        float bp = r.blink_t / 0.17f;
        if (bp >= 1) r.blink_t = 0;
        else bk = std::max(0.06f, 1 - sinf(bp * kPi));
    }

    for (RestSpring* sp : {&r.px, &r.py, &r.cv, &r.sl, &r.bo, &r.by, &r.bt, &r.ck, &r.fy, &r.sqL,
                           &r.sqR, &r.sc}) {
        Up(*sp, f);
    }

    // Ojos: óvalos que se aplastan (parpadeo, sueño, cabezazos), con párpado negro.
    float s = Clamp(r.sl.x, 0, 1);
    float lid = std::min(0.62f, s);
    float ssc = s > 0.8f ? 1 - (s - 0.8f) / 0.2f * 0.93f : 1;
    for (int j = 0; j < 2; j++) {
        float sq = j ? r.sqR.x : r.sqL.x;
        float vs = std::max(0.06f, bk * ssc * sq * r.sc.x);
        float w = 54 * r.sc.x;
        float x0 = (j ? 137 : 49) + (54 - w) / 2;
        PlaceEye(r.eye[j], x0, 68 + r.fy.x, w, 76, 33, 0.46f,
                 r.px.x + (j ? -r.cv.x : r.cv.x), r.py.x + s * 6, vs);
        float hh = std::max(3.0f, 76 * vs);
        float lh = hh * lid;
        if (lh < 1) {
            Flag(r.lid[j], true);
        } else {
            Flag(r.lid[j], false);
            Put(r.lid[j], -2, 0, w + 4, lh);
        }
        // Cejas y cachetes
        Put(r.brow[j], j ? 147 : 59, 40 + r.fy.x + r.by.x, 34, 5);
        Rot(r.brow[j], (j ? 1 : -1) * r.bt.x * 16);
        Show(r.brow[j], Clamp01(r.bo.x));
        Show(r.cheek[j], Clamp01(r.ck.x));
    }

    // Boca
    float my = r.fy.x;
    bool bar = r.mouth == 0 || r.mouth == 1;
    Flag(r.m_bar, !bar);
    if (r.mouth == 1) {
        Put(r.m_bar, 112, 186 + my, 16, 16);
        SetRadius(r.m_bar, LV_RADIUS_CIRCLE);
    } else {
        Put(r.m_bar, 108, 186 + my, 24, 7);
        SetRadius(r.m_bar, 7);
    }
    Flag(r.m_smile, r.mouth != 2);
    if (r.mouth == 2) Put(r.m_smile, 102, 168 + my, 36, 36);
    Flag(r.m_frown, r.mouth != 3);
    if (r.mouth == 3) Put(r.m_frown, 107, 190 + my, 26, 26);

    // Hora, zZ y globo aparecen y se van con suavidad.
    r.clock_a += (r.clock_target - r.clock_a) * 0.2f;
    Show(r.clock, r.clock_a);
    r.zz_a += (r.zz_target - r.zz_a) * 0.15f;
    for (int i = 0; i < 2; i++) {
        float u = fmodf(r.T + (i ? 1.3f : 0.0f), 2.6f) / 2.6f;
        float op = u < 0.25f ? u / 0.25f : 1 - (u - 0.25f) / 0.75f;
        lv_obj_set_pos(r.zz[i], 200 + (i ? 6 : 0) + Px(10 * u), 26 + Px(14 - 32 * u));
        Show(r.zz[i], op * r.zz_a);
    }
    r.bub_a += (r.bub_target - r.bub_a) * 0.3f;
    lv_obj_t* bub = r.bub_kind == 1 ? r.bub_big : r.bub_small;
    Show(r.bub_big, r.bub_kind == 1 ? r.bub_a : 0);
    Show(r.bub_small, r.bub_kind == 2 ? r.bub_a : 0);
    if (r.bub_kind != 0) {
        lv_obj_update_layout(bub);
        Put(r.tail, 115, 14 + lv_obj_get_height(bub) - 5, 10, 10);
        Show(r.tail, r.bub_a);
    } else {
        Flag(r.tail, true);
    }
    if (r.bub_target == 0 && r.bub_a < 0.02f) r.bub_kind = 0;
}
