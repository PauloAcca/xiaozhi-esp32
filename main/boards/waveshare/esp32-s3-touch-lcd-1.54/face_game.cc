// Pantallas del cubo del roadmap (HTML "Pantallas del cubo", 240 x 240 px, mismas medidas):
//  - Aviso de reunión / La reunión empieza ahora (se llenan en face_reminder.cc)
//  - Invitación "¿Jugamos?"  -> toque -> Menú de juegos (8 s sin elegir: vuelve a la cara)
//  - Penales contra Jarvis (deslizar el dedo) y Básquet con inclinación (IMU, 30 s)
//  - Fin del partido (resultado, récord, "Otra" / "Salir"; sola a los 10 s)
//
// Cada pantalla es una capa opaca que tapa la cara (la cara se oculta mientras tanto, así no
// se redibuja por debajo). Reglas: una cosa importante por pantalla, botones de 80 px o más,
// animaciones solo en zonas chicas (para no entrecortar el audio) y vuelta sola a la cara.

#include "face_display.h"
#include "face_screens.h"

#include "application.h"
#include "assets/lang_config.h"
#include "imu_state.h"
#include "settings.h"

#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>

#include <algorithm>
#include <cmath>

#define TAG "FaceGame"

using namespace fw;

namespace {

constexpr float kScreen = 240;
constexpr int kShots = 5;                 // tiros por partido
constexpr int kBasketSeconds = 30;
constexpr uint32_t kMatchEndMs = 10000;   // "Fin del partido" sin tocar: vuelve a la cara
constexpr uint32_t kIdleQuitMs = 25000;   // juego sin tocar ni moverlo: vuelve a la cara
// Sensor: +x apunta a la izquierda de la pantalla (medido con el cubo parado).
constexpr float kSensorXRight = -1.0f;
constexpr float kGoalL = 28, kGoalR = 212, kGoalTop = 30;  // arco de la pantalla (HTML)
constexpr float kBallY = 193, kBallScaleEnd = 0.47f;
constexpr float kDeadZone = 0.015f;       // g
constexpr float kTiltToHtml = 0.88f;      // g -> "inclinación" del HTML (1 = máxima)

float Rand(float a, float b) { return a + (b - a) * ((esp_random() % 10000) / 10000.0f); }

void PlaySoundAsync(const std::string_view& sound) {
    Application::GetInstance().Schedule([sound]() {
        Application::GetInstance().PlaySound(sound);
    });
}

const char* RecordKey(int game) { return game == 0 ? "rec_bk" : "rec_fb"; }

int LoadRecord(int game) {
    Settings s("cubo_juegos", false);
    return s.GetInt(RecordKey(game), 0);
}

void SaveRecord(int game, int value) {
    Settings s("cubo_juegos", true);
    s.SetInt(RecordKey(game), value);
}

lv_obj_t* HudLabel(lv_obj_t* parent, bool right, const char* text) {
    lv_obj_t* l = Text(parent, &font_noto_sans_basic_16_4, kMute, 12, 5, 0, text);
    lv_label_set_recolor(l, true);
    lv_obj_set_style_text_align(l, right ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
    if (right) lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -12, 5);
    return l;
}

lv_obj_t* Banner(lv_obj_t* parent) {
    lv_obj_t* l = Text(parent, &font_noto_sans_basic_30_4, kOrange, 0, 118, kScreen, "");
    lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    return l;
}

void ShowBanner(lv_obj_t* banner, const char* text) {
    SetText(banner, text);
    Flag(banner, false);
}

// Marco de 6 px pegado a los cuatro bordes: 4 tramos (arriba, derecha, abajo, izquierda).
// Con track = true se dibuja también el fondo oscuro del marco.
void BuildFrame(lv_obj_t* L, lv_obj_t** out, uint32_t color, bool track) {
    if (track) {
        Box(L, kTrack, 0, 0, 0, 240, 6);
        Box(L, kTrack, 0, 234, 0, 6, 240);
        Box(L, kTrack, 0, 0, 234, 240, 6);
        Box(L, kTrack, 0, 0, 0, 6, 240);
    }
    for (int i = 0; i < 4; i++) {
        out[i] = Box(L, color, 0, 0, 0, 1, 1);
    }
}

lv_obj_t* Brow(lv_obj_t* parent, float x, float y, float w, float rot) {
    lv_obj_t* b = Box(parent, kWhite, 4, x, y, w, 4);
    Rot(b, rot);
    return b;
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Construcción de las pantallas

void FaceDisplay::CreateScreens() {
    scr_ = new Screens();
    Screens& s = *scr_;

    // Capa opaca arriba de todo; recibe el táctil cuando está visible.
    s.ov = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(s.ov);
    lv_obj_remove_flag(s.ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s.ov, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s.ov, 240, 240);
    lv_obj_set_pos(s.ov, 0, 0);
    lv_obj_set_style_bg_color(s.ov, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s.ov, LV_OPA_COVER, 0);
    lv_obj_add_flag(s.ov, LV_OBJ_FLAG_HIDDEN);
    for (int i = 1; i < 8; i++) {
        s.layer[i] = Layer(s.ov);
    }

    // ---- 1. Aviso de reunión (En 5 min): marco de progreso y hora grande ----
    {
        lv_obj_t* L = s.layer[static_cast<int>(Screen::Remind)];
        BuildFrame(L, s.r_frame, kOrange, true);
        s.r_brow[0] = Brow(L, 86, 10, 24, -8);
        s.r_brow[1] = Brow(L, 130, 10, 24, 8);
        s.r_eye[0] = MakeEye(L);
        s.r_eye[1] = MakeEye(L);
        s.r_pill = Pill(L, &font_noto_sans_basic_16_4, 60, "En 5 min");
        s.r_time = Text(L, &lv_font_montserrat_48, kWhite, 0, 86, kScreen, "");
        s.r_title = Text(L, &font_noto_sans_basic_20_4, kWhite, 18, 144, 204, "");
        s.r_sub = Text(L, &font_noto_sans_basic_16_4, kMute, 18, 170, 204, "");
        s.r_hint = Text(L, &font_noto_sans_basic_14_1, kMute, 0, 200, kScreen, "Toc\xc3\xa1 para cerrar");
    }

    // ---- 2. La reunión empieza ahora ----
    {
        lv_obj_t* L = s.layer[static_cast<int>(Screen::RemindNow)];
        BuildFrame(L, s.n_frame, 0xff6b6b, false);
        for (auto* f : s.n_frame) lv_obj_set_style_bg_color(f, lv_color_hex(0xff6b6b), 0);
        Brow(L, 83, 9, 28, 0);
        Brow(L, 129, 9, 28, 0);
        s.n_eye[0] = MakeEye(L);
        s.n_eye[1] = MakeEye(L);
        Box(L, kWhite, LV_RADIUS_CIRCLE, 112, 84, 16, 16);  // boca en "o"
        // Punto que late + "¡Empieza ya!", centrados juntos.
        lv_obj_t* text = Text(L, &font_noto_sans_basic_30_4, kOrange, 0, 112, 0, "\xc2\xa1" "Empieza ya!");
        lv_obj_update_layout(text);
        float tw = lv_obj_get_width(text), th = lv_obj_get_height(text);
        float total = 10 + 8 + tw;
        float x0 = (kScreen - total) / 2;
        lv_obj_set_pos(text, Px(x0 + 18), 112);
        s.n_dot_cx = x0 + 5;
        s.n_dot_cy = 112 + th / 2;
        s.n_ring = Box(L, kOrange, LV_RADIUS_CIRCLE, 0, 0, 10, 10);
        lv_obj_set_style_bg_opa(s.n_ring, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(s.n_ring, lv_color_hex(kOrange), 0);
        lv_obj_set_style_border_width(s.n_ring, 2, 0);
        lv_obj_set_style_border_opa(s.n_ring, LV_OPA_COVER, 0);
        s.n_dot = Box(L, kOrange, LV_RADIUS_CIRCLE, s.n_dot_cx - 5, s.n_dot_cy - 5, 10, 10);
        s.n_text = text;
        s.n_title = Text(L, &font_noto_sans_basic_20_4, kWhite, 18, 152, 204, "");
        Text(L, &font_noto_sans_basic_14_1, kMute, 0, 204, kScreen, "Tocá para cerrar");
    }

    // ---- 3. Descanso: la cara con todo lo que hace cuando no la usás (face_rest.cc) ----
    BuildRest(s.layer[static_cast<int>(Screen::Rest)]);

    // ---- 4. Menú de juegos ----
    {
        lv_obj_t* L = s.layer[static_cast<int>(Screen::Menu)];
        Text(L, &font_noto_sans_basic_20_4, kWhite, 0, 20, kScreen, "\xc2\xbf" "A qu\xc3\xa9 jugamos?");
        s.m_ball[0] = Basketball(L, 24, 62, 92);
        s.m_ball[1] = Football(L, 124, 62, 92);
        s.m_label[0] = Text(L, &font_noto_sans_basic_16_4, kWhite, 22, 164, 96, "B\xc3\xa1squet");
        s.m_label[1] = Text(L, &font_noto_sans_basic_16_4, kWhite, 122, 164, 96, "F\xc3\xbatbol");
        Text(L, &font_noto_sans_basic_14_1, kMute, 0, 208, kScreen, "Toc\xc3\xa1 afuera para volver");
    }

    // ---- 5. Penales contra Jarvis ----
    {
        lv_obj_t* L = s.layer[static_cast<int>(Screen::Penalty)];
        s.p_goals = HudLabel(L, false, "Goles #eaf3ff 0#");
        s.p_shot = HudLabel(L, true, "Tiro #eaf3ff 1/5#");
        // Arco (palos y travesaño) con la red como cuadrícula tenue.
        lv_obj_t* goal = Box(L, 0x000000, 4, 28, 30, 184, 92);
        lv_obj_set_style_bg_opa(goal, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(goal, lv_color_hex(kWhite), 0);
        lv_obj_set_style_border_width(goal, 4, 0);
        lv_obj_set_style_border_side(goal, static_cast<lv_border_side_t>(LV_BORDER_SIDE_TOP |
                                                                          LV_BORDER_SIDE_LEFT |
                                                                          LV_BORDER_SIDE_RIGHT), 0);
        lv_obj_set_style_border_opa(goal, LV_OPA_COVER, 0);
        for (int x = 42; x < 208; x += 10) {
            lv_obj_t* l = Box(L, kWhite, 0, x, 34, 1, 88);
            lv_obj_set_style_bg_opa(l, 33, 0);
        }
        for (int y = 44; y < 122; y += 10) {
            lv_obj_t* l = Box(L, kWhite, 0, 32, y, 176, 1);
            lv_obj_set_style_bg_opa(l, 33, 0);
        }
        Box(L, kTrack, 0, 8, 122, 224, 2);                   // línea de gol
        Box(L, 0x3a4652, LV_RADIUS_CIRCLE, 116, 208, 8, 4);   // punto penal

        // El arquero es Jarvis: cara con guantes naranjas.
        s.p_keeper = Layer(L);
        lv_obj_remove_flag(s.p_keeper, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(s.p_keeper, 104, 56);
        lv_obj_set_pos(s.p_keeper, 68, 56);
        lv_obj_t* K = s.p_keeper;
        s.p_brow[0] = Brow(K, 28, 1, 16, 0);
        s.p_brow[1] = Brow(K, 60, 1, 16, 0);
        s.p_eye[0] = MakeEye(K);
        s.p_eye[1] = MakeEye(K);
        PlaceEye(s.p_eye[0], 26, 8, 20, 28, 11, 0.5f);
        PlaceEye(s.p_eye[1], 58, 8, 20, 28, 11, 0.5f);
        for (float x : {0.0f, 87.0f}) {
            lv_obj_t* g = Box(K, kOrangeDeep, LV_RADIUS_CIRCLE, x, 20, 17, 17);
            lv_obj_set_style_bg_grad_color(g, lv_color_hex(0xcc5f12), 0);
            lv_obj_set_style_bg_grad_dir(g, LV_GRAD_DIR_VER, 0);
        }
        s.p_mouth = Box(K, kWhite, 4, 45, 42, 14, 4);
        s.p_smile = Arc(K, 44, 30, 16, 0, 180, 3, kWhite);
        Flag(s.p_smile, true);

        s.p_aim = lv_line_create(L);
        lv_obj_remove_flag(s.p_aim, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                               LV_OBJ_FLAG_SCROLLABLE));
        lv_line_set_points_mutable(s.p_aim, s.p_aim_pts, 2);
        lv_obj_set_style_line_width(s.p_aim, 3, 0);
        lv_obj_set_style_line_color(s.p_aim, lv_color_hex(kOrange), 0);
        lv_obj_set_style_line_dash_width(s.p_aim, 6, 0);
        lv_obj_set_style_line_dash_gap(s.p_aim, 5, 0);
        lv_obj_set_style_line_rounded(s.p_aim, true, 0);
        lv_obj_add_flag(s.p_aim, LV_OBJ_FLAG_HIDDEN);

        s.p_ball = Football(L, 107, 180, 26);
        s.p_banner = Banner(L);
        Text(L, &font_noto_sans_basic_14_1, kMute, 0, 218, kScreen, "Desliz\xc3\xa1 para patear");
    }

    // ---- 6. Básquet con inclinación ----
    {
        lv_obj_t* L = s.layer[static_cast<int>(Screen::Basket)];
        // Media cancha, apenas visible.
        lv_obj_t* circ = Box(L, 0x000000, LV_RADIUS_CIRCLE, 65, 65, 110, 110);
        lv_obj_set_style_bg_opa(circ, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(circ, lv_color_hex(0x141c23), 0);
        lv_obj_set_style_border_width(circ, 2, 0);
        lv_obj_set_style_border_opa(circ, LV_OPA_COVER, 0);
        Box(L, 0x141c23, 0, 0, 119, 240, 2);
        s.b_score = HudLabel(L, false, "Canastas #eaf3ff 0#");
        s.b_timer = HudLabel(L, true, "0:30");
        s.b_eye[0] = MakeEye(L);
        s.b_eye[1] = MakeEye(L);
        // Aro visto desde arriba: tablero y aro naranja con la red.
        s.b_hoop = Layer(L);
        lv_obj_remove_flag(s.b_hoop, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(s.b_hoop, 52, 58);
        Box(s.b_hoop, kWhite, 3, 0, 0, 52, 6);
        lv_obj_t* rim = Box(s.b_hoop, kWhite, LV_RADIUS_CIRCLE, 5, 13, 42, 42);
        lv_obj_set_style_bg_opa(rim, 40, 0);
        lv_obj_set_style_border_color(rim, lv_color_hex(kOrangeDeep), 0);
        lv_obj_set_style_border_width(rim, 5, 0);
        lv_obj_set_style_border_opa(rim, LV_OPA_COVER, 0);
        s.b_ball = Basketball(L, 0, 0, 24);
        s.b_banner = Banner(L);
        s.b_hint = Text(L, &font_noto_sans_basic_14_1, kMute, 0, 218, kScreen, "Inclinalo para mover la pelota");
    }

    // ---- 7. Fin del partido ----
    {
        lv_obj_t* L = s.layer[static_cast<int>(Screen::End)];
        Arc(L, 84, 16, 28, 180, 360, 4, kWhite);   // ojos contentos
        Arc(L, 128, 16, 28, 180, 360, 4, kWhite);
        s.e_title = Text(L, &font_noto_sans_basic_16_4, kMute, 0, 40, kScreen, "Fin del partido");
        s.e_score = Text(L, &lv_font_montserrat_48, kWhite, 0, 62, kScreen, "0");
        s.e_unit = Text(L, &font_noto_sans_basic_16_4, kWhite, 0, 122, kScreen, "canastas");
        s.e_pill = Pill(L, &font_noto_sans_basic_14_1, 148, "R\xc3\xa9" "cord: 0");
        for (int i = 0; i < 2; i++) {
            float x = i == 0 ? 20 : 128;
            lv_obj_t* b = Box(L, kOrange, 12, x, 182, 92, 40);
            if (i == 1) {
                lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
                lv_obj_set_style_border_color(b, lv_color_hex(0x3a4652), 0);
                lv_obj_set_style_border_width(b, 2, 0);
                lv_obj_set_style_border_opa(b, LV_OPA_COVER, 0);
            }
            lv_obj_t* t = Text(b, &font_noto_sans_basic_16_4, i == 0 ? kInk : kWhite, 0, 0, 0,
                               i == 0 ? "Otra" : "Salir");
            lv_obj_center(t);
            s.e_btn[i] = b;
        }
    }

    // Táctil: la cara y la capa reciben los toques (las partes sueltas no son clicables).
    lv_obj_add_flag(face_, LV_OBJ_FLAG_CLICKABLE);
    for (lv_obj_t* o : {face_, s.ov}) {
        lv_obj_add_event_cb(o, TouchEventCb, LV_EVENT_PRESSED, this);
        lv_obj_add_event_cb(o, TouchEventCb, LV_EVENT_PRESSING, this);
        lv_obj_add_event_cb(o, TouchEventCb, LV_EVENT_RELEASED, this);
    }
    lv_obj_update_layout(s.ov);
}

void FaceDisplay::DestroyScreens() {
    delete scr_;
    scr_ = nullptr;
}

// ---------------------------------------------------------------------------------------------
// Qué pantalla toca y cambio entre pantallas

FaceDisplay::Screen FaceDisplay::WantedScreen() const {
    if (reminder_on_.load()) {
        return reminder_at_start_.load() ? Screen::RemindNow : Screen::Remind;
    }
    if (!in_idle_) {
        return Screen::None;
    }
    switch (idle_phase_) {
        case IdlePhase::Awake:
        case IdlePhase::Skit:
        case IdlePhase::Invite:
            return Screen::Rest;
        case IdlePhase::Picker:
            return Screen::Menu;
        case IdlePhase::Game:
            if (game_over_) return Screen::End;
            return game_ == Game::Tilt ? Screen::Basket : Screen::Penalty;
        default:
            return Screen::None;
    }
}

void FaceDisplay::SwitchScreen(Screen next, uint32_t now) {
    Screens& s = *scr_;
    if (screen_ != Screen::None) {
        Flag(s.layer[static_cast<int>(screen_)], true);
    }
    screen_ = next;
    s.since = now;
    if (next == Screen::None) {
        Flag(s.ov, true);
        Flag(face_, false);
        return;
    }
    Flag(s.layer[static_cast<int>(next)], false);
    Flag(s.ov, false);
    Flag(face_, true);  // la cara no se dibuja mientras hay una pantalla encima
    if (next == Screen::Remind || next == Screen::RemindNow) {
        s.rem_last_sec = -100000;
    }
    if (next == Screen::Rest) {
        RestReset();
    }
}

void FaceDisplay::UpdateScreens(uint32_t now) {
    if (scr_ == nullptr) {
        return;
    }
    Screen want = WantedScreen();
    if (want != screen_) {
        SwitchScreen(want, now);
    }
    switch (screen_) {
        case Screen::Remind: DrawRemind(now, false); break;
        case Screen::RemindNow: DrawRemind(now, true); break;
        case Screen::Rest: DrawRest(now); break;
        case Screen::Menu: DrawMenu(now); break;
        case Screen::Penalty: DrawPenalty(now); break;
        case Screen::Basket: DrawBasket(now); break;
        case Screen::End: DrawEnd(now); break;
        default: break;
    }
}

// ---------------------------------------------------------------------------------------------
// Táctil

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

int FaceDisplay::PickerHit(int x, int y) {
    if (x < 18 || x > 222 || y < 58 || y > 184) {
        return -1;
    }
    return x < 120 ? 0 : 1;
}

void FaceDisplay::OnTouch(lv_event_code_t code, int x, int y) {
    uint32_t now = lv_tick_get();
    touch_x_ = x;
    touch_y_ = y;
    if (scr_ != nullptr) scr_->p_last_input = now;
    if ((code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) && scr_ != nullptr) {
        Screens& h = *scr_;
        if (code == LV_EVENT_PRESSED) h.th_n = 0;
        int i = h.th_n % 6;
        h.th_x[i] = x;
        h.th_y[i] = y;
        h.th_t[i] = now;
        h.th_n++;
    }
    if (code == LV_EVENT_PRESSED) {
        touching_ = true;
        press_x_ = x;
        press_y_ = y;
        if (screen_ == Screen::Menu && pick_choice_ < 0) {
            pick_pressed_ = PickerHit(x, y);
        }
        if (screen_ == Screen::End && scr_ != nullptr) {
            scr_->e_pressed = (y >= 174 && y <= 230) ? (x < 120 ? 0 : 1) : -1;
        }
    }
    if (code != LV_EVENT_RELEASED) {
        return;
    }
    touching_ = false;

    // Con un aviso de reunión en pantalla, tocar = "ya lo vi".
    if (reminder_on_.load() && on_reminder_touch_) {
        on_reminder_touch_();
        return;
    }
    // Mientras habla, tocar la pantalla lo interrumpe (como el botón): corta y queda escuchando.
    if (Application::GetInstance().GetDeviceState() == kDeviceStateSpeaking) {
        Application::GetInstance().ToggleChatState();
        return;
    }
    if (!in_idle_) {
        return;
    }
    float dist = hypotf(static_cast<float>(x - press_x_), static_cast<float>(y - press_y_));

    switch (screen_) {
        case Screen::Rest: {
            RestState& r = scr_->rest;
            if (r.beh == RestBeh::Invite) {
                if (r.i_ph == 0) r.tap = true;  // aceptó: festeja y abre el menú
            } else {
                OpenPicker(now);                // un toque cualquiera: elegir a qué jugar
            }
            break;
        }
        case Screen::Menu: {
            if (pick_choice_ >= 0) break;
            int hit = PickerHit(x, y);
            if (hit >= 0 && hit == pick_pressed_) {
                pick_choice_ = hit;
                pick_chosen_at_ = now;
                ESP_LOGI(TAG, "Picked %d", hit);
            } else if (hit < 0 && pick_pressed_ < 0 && dist < 25) {
                idle_phase_ = IdlePhase::Awake;  // tocó afuera: volver a la cara
                idle_phase_until_ = now + 4000;
            }
            pick_pressed_ = -1;
            break;
        }
        case Screen::Penalty: {
            // Velocidad del dedo en los últimos ~140 ms (como en el juego de antes).
            Screens& s = *scr_;
            if (s.th_n < 2) break;
            int newest = (s.th_n - 1) % 6, oldest = newest;
            for (int k = 1; k < std::min(s.th_n, 6); k++) {
                int i = (s.th_n - 1 - k) % 6;
                if (now - s.th_t[i] > 140) break;
                oldest = i;
            }
            if (oldest == newest) break;
            float dt = std::max<uint32_t>(1, s.th_t[newest] - s.th_t[oldest]) / 1000.0f;
            Shoot(now, (s.th_x[newest] - s.th_x[oldest]) / dt, (s.th_y[newest] - s.th_y[oldest]) / dt);
            break;
        }
        case Screen::End: {
            Screens& s = *scr_;
            int hit = (y >= 174 && y <= 230) ? (x < 120 ? 0 : 1) : -1;
            if (hit >= 0 && hit == s.e_pressed) {
                if (hit == 0) {
                    StartGame(game_, now);  // otra
                } else {
                    EndGame(now);           // salir
                }
            }
            s.e_pressed = -1;
            break;
        }
        case Screen::None:
            // Un toque en la cara en reposo: elegir a qué jugar.
            if (dist < 25 && idle_phase_ != IdlePhase::Doze) {
                OpenPicker(now);
            }
            break;
        default:
            break;
    }
}

// ---------------------------------------------------------------------------------------------
// Invitación, menú, inicio y fin

void FaceDisplay::OpenPicker(uint32_t now) {
    idle_phase_ = IdlePhase::Picker;
    skit_ = Skit::None;
    pick_start_ = now;
    pick_choice_ = -1;
    pick_pressed_ = -1;
    PlaySoundAsync(Lang::Sounds::OGG_POPUP);
    ESP_LOGI(TAG, "Picker");
}

void FaceDisplay::StartGame(Game game, uint32_t now) {
    Screens& s = *scr_;
    game_ = game;
    last_game_ = game;
    idle_phase_ = IdlePhase::Game;
    skit_ = Skit::None;
    game_start_ = now;
    last_game_tick_ = now;
    score_ = 0;
    game_over_ = false;
    s.p_last_input = now;
    s.banner_until = 0;
    s.e_record = LoadRecord(game == Game::Tilt ? 0 : 1);
    if (game == Game::Tilt) {
        s.b_base[0] = imu_state::ax.load();
        s.b_base[1] = imu_state::ay.load();
        s.b_base[2] = imu_state::az.load();
        s.b_x = 108;
        s.b_y = 180;
        s.b_vx = s.b_vy = 0;
        s.b_hx = 94;
        s.b_hy = 44;
        s.b_left = kBasketSeconds;
        s.b_acc = 0;
        s.b_started = false;
        s.b_sink_at = 0;
        s.b_time_up_at = 0;
        s.b_banner_until = 0;
        s.b_score_shown = -1;
        s.b_left_shown = -1;
        Flag(s.b_banner, true);
        Show(s.b_hint, 1);
        Put(s.b_hoop, s.b_hx, s.b_hy, 52, 58);
        Scale(s.b_ball, 1);
        Show(s.b_ball, 1);
    } else {
        s.p_no = 1;
        s.p_live = false;
        s.p_decided = false;
        s.p_face = 0;
        s.p_face_shown = 99;  // fuerza a dibujar la cara
        s.p_keeper_x = s.p_keeper_t = 120;
        s.p_bx = 120;
        s.p_by = kBallY;
        s.p_bs = 1;
        s.p_next_ok = now + 900;
        s.th_n = 0;
        s.p_goals_shown = -1;
        s.p_shot_shown = -1;
        Flag(s.p_banner, true);
        Flag(s.p_aim, true);
        Put(s.p_ball, 107, 180, 26, 26);
        Scale(s.p_ball, 1);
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

// Termina el partido: pantalla de resultado y, si hay récord nuevo, lo guarda y lo festeja.
void FaceDisplay::FinishMatch(uint32_t now) {
    Screens& s = *scr_;
    int game = game_ == Game::Tilt ? 0 : 1;
    if (score_ > s.e_record) {
        s.e_record = score_;
        SaveRecord(game, score_);
        PlaySoundAsync(Lang::Sounds::OGG_SUCCESS);
        ESP_LOGI(TAG, "New record %d", score_);
    }
    game_over_ = true;
    game_end_ = now + kMatchEndMs;
    s.e_pressed = -1;
}

void FaceDisplay::UpdateGame(uint32_t now) {
    if (game_over_) {
        if (static_cast<int32_t>(now - game_end_) >= 0) {
            EndGame(now);
        }
        return;
    }
    if (game_ == Game::Tilt) {
        UpdateBasket(now);
    } else if (game_ == Game::Penalty) {
        UpdatePenalty(now);
    }
}

// ---------------------------------------------------------------------------------------------
// Penales: lógica

void FaceDisplay::Shoot(uint32_t now, float vx, float vy) {
    Screens& s = *scr_;
    if (s.p_live || game_over_ || static_cast<int32_t>(now - s.p_next_ok) < 0) {
        return;
    }
    if (vy > -250) {
        return;  // hay que deslizar hacia arriba
    }
    float power = Clamp01((-vy - 250) / 1600.0f);
    s.p_tx = Clamp(120 + vx * 0.22f, 10, 230);
    s.p_ty = 120 - power * 70;                          // más fuerte = más alto
    s.p_curve = Clamp(vx * 0.03f, -25, 25);
    s.p_ms = static_cast<uint32_t>(Clamp(700 + vy * 0.12f, 380, 700));
    s.p_start = now;
    s.p_live = true;
    s.p_decided = false;
    s.p_result = 0;
    // El arquero adivina con un error al azar (a veces se tira mal) y no cubre todo el arco.
    s.p_keeper_t = Clamp(s.p_tx + Rand(-30, 30), 72, 168);
    ESP_LOGI(TAG, "Shot vx=%.0f vy=%.0f -> x=%.0f y=%.0f", vx, vy, s.p_tx, s.p_ty);
}

void FaceDisplay::UpdatePenalty(uint32_t now) {
    Screens& s = *scr_;
    float dt = Clamp((now - last_game_tick_) / 1000.0f, 0, 0.05f);
    last_game_tick_ = now;
    uint32_t t = now - s.p_start;

    if (!s.p_live) {
        s.p_keeper_t = 120 + 26 * sinf((now - game_start_) / 700.0f);  // atento en la línea
        s.p_bx = 120;
        s.p_by = kBallY;
        s.p_bs = 1;
        if (now - s.p_last_input > kIdleQuitMs) {
            EndGame(now);  // nadie patea: vuelve a la cara
            return;
        }
    }
    float max_step = (s.p_live ? 300.0f : 120.0f) * dt;
    if (s.p_live && t < 170) max_step = 0;  // tiempo de reacción
    s.p_keeper_x += Clamp(s.p_keeper_t - s.p_keeper_x, -max_step, max_step);
    if (!s.p_live) {
        return;
    }

    float sph = t / static_cast<float>(s.p_ms);
    if (sph < 1) {
        s.p_bx = Lerp(120, s.p_tx, sph) + s.p_curve * sinf(kPi * sph);
        s.p_by = Lerp(kBallY, s.p_ty, EaseOut(sph));
        s.p_bs = Lerp(1, kBallScaleEnd, sph);
    } else if (!s.p_decided) {
        // Llegó a la línea: ¿gol, atajada, palo o afuera?
        s.p_decided = true;
        float near_post = std::min(fabsf(s.p_tx - kGoalL), fabsf(s.p_tx - kGoalR));
        bool inside = s.p_tx > kGoalL + 3 && s.p_tx < kGoalR - 3 && s.p_ty > kGoalTop + 3;
        float reach = fabsf(s.p_tx - s.p_keeper_x);
        bool saved = inside && reach < 26 && !(s.p_ty < kGoalTop + 18 && reach > 12);
        if (near_post < 5 || (fabsf(s.p_ty - kGoalTop) < 4 && s.p_tx > kGoalL && s.p_tx < kGoalR)) {
            s.p_result = 4;
            ShowBanner(s.p_banner, "\xc2\xa1" "Palo!");
            s.p_face = 1;
        } else if (!inside) {
            s.p_result = 3;
            ShowBanner(s.p_banner, "\xc2\xa1" "Afuera!");
            s.p_face = 1;
        } else if (saved) {
            s.p_result = 2;
            ShowBanner(s.p_banner, "\xc2\xa1" "Ataj\xc3\xb3!");
            s.p_face = 1;
        } else {
            s.p_result = 1;
            score_++;
            ShowBanner(s.p_banner, "\xc2\xa1" "Gol!");
            s.p_face = -1;
            PlaySoundAsync(Lang::Sounds::OGG_SUCCESS);
        }
    } else {
        // Después del tiro: queda en la red, la ataja y rebota, se va o pega en el palo.
        float a = (t - s.p_ms) / 1000.0f;
        switch (s.p_result) {
            case 1: s.p_by = s.p_ty - 8 * Clamp01(a * 4); break;
            case 2:
                s.p_by = s.p_ty + 90 * EaseOut(a);
                s.p_bx += (s.p_bx > 120 ? 40 : -40) * dt;
                s.p_bs = Lerp(kBallScaleEnd, 0.73f, Clamp01(a));
                break;
            case 3: s.p_by -= 120 * dt; s.p_bs = std::max(0.2f, s.p_bs - 0.25f * dt); break;
            case 4:
                s.p_bx += (s.p_tx < 120 ? -90 : 90) * dt;
                s.p_by += 60 * dt;
                break;
        }
        if (a > 1.5f) {
            s.p_live = false;
            s.p_face = 0;
            Flag(s.p_banner, true);
            s.p_next_ok = now + 500;
            if (s.p_no >= kShots) {
                FinishMatch(now);
            } else {
                s.p_no++;
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Básquet con inclinación: lógica (el mismo modelo del HTML, a 60 cuadros por segundo "virtuales")

void FaceDisplay::UpdateBasket(uint32_t now) {
    Screens& s = *scr_;
    float dt_ms = std::min(50.0f, static_cast<float>(now - last_game_tick_));
    last_game_tick_ = now;
    if (dt_ms <= 0) {
        return;
    }

    // Tiempo agotado: mensaje y a la pantalla de resultado.
    if (s.b_time_up_at != 0) {
        if (static_cast<int32_t>(now - s.b_time_up_at) >= 0) {
            s.b_time_up_at = 0;
            Flag(s.b_banner, true);
            FinishMatch(now);
        }
        return;
    }

    // Inclinación relativa a cómo lo tenías al empezar (parado o acostado).
    float tx = 0, ty = 0;
    float g0x = s.b_base[0], g0y = s.b_base[1], g0z = s.b_base[2];
    float n0 = sqrtf(g0x * g0x + g0y * g0y + g0z * g0z);
    float gx = imu_state::ax.load(), gy = imu_state::ay.load(), gz = imu_state::az.load();
    float n1 = sqrtf(gx * gx + gy * gy + gz * gz);
    if (n0 > 0.3f && n1 > 0.3f) {
        g0x /= n0; g0y /= n0; g0z /= n0;
        gx /= n1; gy /= n1; gz /= n1;
        float rx = kSensorXRight, ry = 0, rz = 0;  // "derecha" ortogonal a la gravedad inicial
        float d = rx * g0x;
        rx -= d * g0x; ry -= d * g0y; rz -= d * g0z;
        float rn = sqrtf(rx * rx + ry * ry + rz * rz);
        if (rn > 0.2f) {
            rx /= rn; ry /= rn; rz /= rn;
            float vx = g0y * rz - g0z * ry;  // profundidad = g0 x derecha
            float vy = g0z * rx - g0x * rz;
            float vz = g0x * ry - g0y * rx;
            float dx = gx - g0x, dy = gy - g0y, dz = gz - g0z;
            tx = -(dx * rx + dy * ry + dz * rz);
            ty = dx * vx + dy * vy + dz * vz;
        }
    }
    if (fabsf(tx) < kDeadZone) tx = 0;
    if (fabsf(ty) < kDeadZone) ty = 0;
    // Con inclinaciones muy grandes no acelerar más (si no, se estrella contra el borde).
    tx = Clamp(tx, -0.55f, 0.55f) * kTiltToHtml;
    ty = Clamp(ty, -0.55f, 0.55f) * kTiltToHtml;
    s.b_tx = tx;
    s.b_ty = ty;

    if (!s.b_started) {
        if (fabsf(tx) > 0.04f || fabsf(ty) > 0.04f) {
            s.b_started = true;  // arranca el reloj al primer movimiento
            s.p_last_input = now;
        } else if (now - s.p_last_input > kIdleQuitMs) {
            EndGame(now);
            return;
        }
    }

    // Reloj de 30 s.
    if (s.b_started) {
        s.b_acc += static_cast<uint32_t>(dt_ms);
        if (s.b_acc >= 1000) {
            s.b_acc -= 1000;
            s.b_left--;
            if (s.b_left <= 0) {
                s.b_left = 0;
                char msg[32];
                snprintf(msg, sizeof(msg), "\xc2\xa1" "Tiempo! %d", score_);
                ShowBanner(s.b_banner, msg);
                s.b_time_up_at = now + 1900;
                return;
            }
        }
    }

    // Cayendo en el aro: después de 700 ms el aro cambia de lugar.
    if (s.b_sink_at != 0) {
        if (now - s.b_sink_at >= 700) {
            s.b_sink_at = 0;
            float nx, ny;
            int tries = 0;
            do {
                nx = Rand(10, 178);
                ny = Rand(32, 152);
                tries++;
            } while (hypotf(nx + 26 - s.b_x - 12, ny + 34 - s.b_y - 12) < 90 && tries < 30);
            s.b_hx = nx;
            s.b_hy = ny;
            Put(s.b_hoop, s.b_hx, s.b_hy, 52, 58);
            Scale(s.b_ball, 1);
            Show(s.b_ball, 1);
        }
        return;
    }
    if (s.b_banner_until != 0 && static_cast<int32_t>(now - s.b_banner_until) >= 0) {
        s.b_banner_until = 0;
        Flag(s.b_banner, true);
    }

    // Física: aceleración por inclinación, rozamiento y rebote en los bordes.
    float f = dt_ms / 16.0f;
    float damp = powf(0.985f, f);
    s.b_vx = (s.b_vx + tx * 0.32f * f) * damp;
    s.b_vy = (s.b_vy + ty * 0.32f * f) * damp;
    s.b_x += s.b_vx * f;
    s.b_y += s.b_vy * f;
    if (s.b_x < 0) { s.b_x = 0; s.b_vx = -s.b_vx * 0.55f; }
    if (s.b_x > 216) { s.b_x = 216; s.b_vx = -s.b_vx * 0.55f; }
    if (s.b_y < 26) { s.b_y = 26; s.b_vy = -s.b_vy * 0.55f; }
    if (s.b_y > 216) { s.b_y = 216; s.b_vy = -s.b_vy * 0.55f; }

    float cx = s.b_hx + 26, cy = s.b_hy + 34;
    float d = hypotf(s.b_x + 12 - cx, s.b_y + 12 - cy);
    float sp = hypotf(s.b_vx, s.b_vy);
    if (s.b_started && d < 14 && sp < 3.6f) {
        // Adentro: la pelota cae en el aro y suma una canasta.
        s.b_x = cx - 12;
        s.b_y = cy - 12;
        s.b_vx = s.b_vy = 0;
        s.b_sink_at = now;
        score_++;
        ShowBanner(s.b_banner, "\xc2\xa1" "Canasta!");
        s.b_banner_until = now + 900;
        PlaySoundAsync(Lang::Sounds::OGG_SUCCESS);
    } else if (d < 26 && d > 0.1f) {
        float nx = (s.b_x + 12 - cx) / d, ny = (s.b_y + 12 - cy) / d;
        if (sp >= 3.6f) {
            // Demasiado rápida: pega en el aro y rebota hacia afuera.
            float dot = s.b_vx * nx + s.b_vy * ny;
            if (dot < 0 && d >= 14) {
                s.b_vx -= 1.6f * dot * nx;
                s.b_vy -= 1.6f * dot * ny;
            }
        } else {
            // Lenta: el aro la "chupa" hacia el centro y entra.
            s.b_vx -= nx * 0.12f * f;
            s.b_vy -= ny * 0.12f * f;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Dibujo de cada pantalla

void FaceDisplay::DrawMenu(uint32_t now) {
    Screens& s = *scr_;
    float out = pick_choice_ >= 0 ? Clamp01((now - pick_chosen_at_) / 380.0f) : 0;
    for (int i = 0; i < 2; i++) {
        // Cada tanto pegan un saltito (la de fútbol, un rato después).
        float u = ((now + (i == 1 ? 1500 : 0)) % 3000) / 3000.0f;
        float hop = 0;
        if (u > 0.7f && u < 0.8f) hop = (u - 0.7f) / 0.1f;
        else if (u >= 0.8f && u < 0.9f) hop = 1 - (u - 0.8f) / 0.1f;
        float x = i == 0 ? 24 : 124;
        float scale = 1;
        float fade = 1;
        if (pick_choice_ == i) {
            scale = 1 + 0.12f * Smooth(out);
            fade = 1 - Smooth(out);
        } else if (pick_choice_ >= 0) {
            fade = 1 - Smooth(out * 1.5f);
        } else if (pick_pressed_ == i) {
            scale = 0.9f;
        }
        Put(s.m_ball[i], x, 62 - 6 * hop, 92, 92);
        Scale(s.m_ball[i], scale);
        Show(s.m_ball[i], fade);
        Show(s.m_label[i], fade);
    }
}

void FaceDisplay::DrawPenalty(uint32_t now) {
    Screens& s = *scr_;
    if (s.p_goals_shown != score_) {
        s.p_goals_shown = score_;
        char buf[32];
        snprintf(buf, sizeof(buf), "Goles #eaf3ff %d#", score_);
        lv_label_set_text(s.p_goals, buf);
    }
    if (s.p_shot_shown != s.p_no) {
        s.p_shot_shown = s.p_no;
        char buf[32];
        snprintf(buf, sizeof(buf), "Tiro #eaf3ff %d/%d#", s.p_no, kShots);
        lv_label_set_text(s.p_shot, buf);
        lv_obj_align(s.p_shot, LV_ALIGN_TOP_RIGHT, -12, 5);
    }

    // Pelota y arquero siguen la física de UpdatePenalty.
    PutC(s.p_ball, s.p_bx, s.p_by, 26, 26);
    Scale(s.p_ball, s.p_bs);
    float kdx = s.p_keeper_x - 120;
    Put(s.p_keeper, 68 + kdx, 56, 104, 56);
    Rot(s.p_keeper, s.p_live ? Clamp(kdx * 0.35f, -25, 25) : 0);

    // Cara del arquero: normal, festeja (atajó o falló) o se sorprende (gol).
    if (s.p_face_shown != s.p_face) {
        s.p_face_shown = s.p_face;
        float ty = s.p_face == 0 ? 0 : -3;
        float lrot = s.p_face == 1 ? -12 : (s.p_face == -1 ? 18 : 0);
        float rrot = s.p_face == 1 ? 12 : (s.p_face == -1 ? -18 : 0);
        Put(s.p_brow[0], 28, 1 + ty, 16, 4);
        Put(s.p_brow[1], 60, 1 + ty, 16, 4);
        Rot(s.p_brow[0], lrot);
        Rot(s.p_brow[1], rrot);
        Flag(s.p_smile, s.p_face != 1);
        Flag(s.p_mouth, s.p_face == 1);
        if (s.p_face == -1) {
            Put(s.p_mouth, 47, 39, 10, 10);
            lv_obj_set_style_radius(s.p_mouth, LV_RADIUS_CIRCLE, 0);
        } else {
            Put(s.p_mouth, 45, 42, 14, 4);
            lv_obj_set_style_radius(s.p_mouth, 4, 0);
        }
    }

    // Línea de puntos: del balón hacia donde deslizás el dedo.
    float dx = static_cast<float>(touch_x_ - press_x_), dy = static_cast<float>(touch_y_ - press_y_);
    if (touching_ && !s.p_live && !game_over_ && dy < -6) {
        float len = std::min(hypotf(dx, dy), 90.0f);
        float a = atan2f(dy, dx);
        s.p_aim_pts[1].x = 120 + cosf(a) * len;
        s.p_aim_pts[1].y = 193 + sinf(a) * len;
        lv_line_set_points_mutable(s.p_aim, s.p_aim_pts, 2);
        Flag(s.p_aim, false);
    } else {
        Flag(s.p_aim, true);
    }
}

void FaceDisplay::DrawBasket(uint32_t now) {
    Screens& s = *scr_;
    if (s.b_score_shown != score_) {
        s.b_score_shown = score_;
        char buf[40];
        snprintf(buf, sizeof(buf), "Canastas #eaf3ff %d#", score_);
        lv_label_set_text(s.b_score, buf);
    }
    if (s.b_left_shown != s.b_left) {
        s.b_left_shown = s.b_left;
        char buf[16];
        snprintf(buf, sizeof(buf), "%d:%02d", s.b_left / 60, s.b_left % 60);
        lv_label_set_text(s.b_timer, buf);
        lv_obj_align(s.b_timer, LV_ALIGN_TOP_RIGHT, -12, 5);
    }

    // Pelota (con el efecto de caer en el aro).
    float sink = s.b_sink_at != 0 ? Clamp01((now - s.b_sink_at) / 300.0f) : 0;
    Put(s.b_ball, s.b_x, s.b_y, 24, 24);
    Scale(s.b_ball, 1 - 0.65f * sink);
    Show(s.b_ball, 1 - sink);

    // Los ojitos de Jarvis, arriba, siguen la pelota.
    float ex = (s.b_x + 12 - 120) / 120 * 3;
    float ey = (s.b_y + 12 - 14) / 226 * 4;
    float blink = BlinkAt(now);
    PlaceEye(s.b_eye[0], 104, 6, 12, 16, 7, 0.5f, ex, ey, blink);
    PlaceEye(s.b_eye[1], 124, 6, 12, 16, 7, 0.5f, ex, ey, blink);

    // La pista se esconde al primer movimiento.
    if (s.b_started) Show(s.b_hint, 0);
}

void FaceDisplay::DrawEnd(uint32_t now) {
    Screens& s = *scr_;
    (void)now;
    char buf[48];
    snprintf(buf, sizeof(buf), "%d", score_);
    SetText(s.e_score, buf);
    bool tilt = game_ == Game::Tilt;
    SetText(s.e_unit, tilt ? (score_ == 1 ? "canasta" : "canastas") : (score_ == 1 ? "gol" : "goles"));
    snprintf(buf, sizeof(buf), "R\xc3\xa9" "cord: %d", s.e_record);
    SetText(s.e_pill, buf);
    for (int i = 0; i < 2; i++) {
        Scale(s.e_btn[i], s.e_pressed == i ? 0.94f : 1.0f);
    }
}
