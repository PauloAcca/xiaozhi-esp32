#include "face_display.h"

#include "application.h"
#include "display/lvgl_display/lvgl_theme.h"
#include "lip_sync.h"

#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <algorithm>
#include <cmath>
#include <cstring>

#define TAG "FaceDisplay"

namespace {

// Medidas de la "Cara v2" (HTML de 176 px) escaladas x1.36 para la pantalla de 240x240.
constexpr float kScale = 1.36f;
constexpr float S(float css_px) { return css_px * kScale; }

constexpr int kScreen = 240;
constexpr float kCenter = kScreen / 2.0f;
constexpr float kPi = 3.14159265f;
constexpr float kDeg = kPi / 180.0f;

constexpr uint32_t kColorEye = 0xeaf3ff;
constexpr uint32_t kColorPupil = 0x0d1114;
constexpr uint32_t kColorPupilRim = 0x3fa97b;
constexpr uint32_t kColorAccent = 0xffb26b;
constexpr uint32_t kColorCheek = 0xff9bb5;
constexpr uint32_t kColorStar = 0xffd25a;
constexpr uint32_t kColorTear = 0x7cc8ff;

constexpr float kEyeLeftEdge = S(36);             // .e2.l { left: 36px }
constexpr float kEyeRightEdge = kScreen - S(36);  // .e2.r { right: 36px }
constexpr float kBrowW = S(26), kBrowH = S(5);
constexpr float kBrowLeftEdge = S(34);            // .f2 .brow.l { left: 34px }
constexpr float kBrowRightEdge = kScreen - S(34);
constexpr float kCheekW = S(22), kCheekH = S(12), kCheekTop = S(108), kCheekSide = S(20);
constexpr float kMouthBottom = kScreen - S(28);   // .m2 { bottom: 28px }
constexpr float kEqBottom = kScreen - S(14);      // .eq { bottom: 14px }
constexpr float kEqBarW = S(6), kEqGap = S(4);
constexpr float kEqMinH = S(5), kEqMaxH = S(20);
constexpr float kDot = S(7), kDotGap = S(5), kDotsTop = S(20), kDotsRight = kScreen - S(22);
constexpr float kArcEyeD = S(40), kArcEyeTop = S(70);  // feliz: arco de 40 px, top 70
constexpr float kSmileD = S(36);
constexpr float kSpiralD = S(36), kSpiralTop = S(58);  // mareado: espiral de 36 px, top 58
constexpr float kSpiralInD = S(18);
constexpr float kStarSize = 14, kStarOrbit = 96;      // estrellitas dentro de la pantalla
constexpr float kFrownD = S(30);                      // triste: arco ∩ de 30 px
constexpr float kTearW = S(7), kTearH = S(11), kTearFall = S(40);
constexpr uint32_t kTearMs = 1400;

constexpr uint32_t kGeomMs = 380;    // transición de forma, con rebote
constexpr uint32_t kFadeMs = 300;    // aparición/desaparición de detalles
constexpr uint32_t kWakeMs = 700;    // despertar: animación "pop" del CSS
constexpr uint32_t kPingMs = 800;    // anillo que se expande al despertar
constexpr uint32_t kEmotionMs = 2500;   // mínimo que se ve una emoción
constexpr uint32_t kLingerMs = 1500;    // al terminar de hablar, la emoción se queda un poco
constexpr uint32_t kDwellMs = 2500;     // una emoción no cambia a otra antes de esto (sin tics)
constexpr uint32_t kAgitatedMs = 1300;  // shake(): agitado 1300 ms...
constexpr uint32_t kDizzyMs = 3800;     // ...y mareado 3800 ms

const char* const kDizzyPhrases[] = {
    "¡Uy, uy! Qué mareo...",
    "Pará, pará, que me desarmás.",
    "Me diste vueltas la cabeza.",
    "Ya está, no me agites más.",
};

float Clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
float Lerp(float a, float b, float t) { return a + (b - a) * t; }

// Equivalente aproximado a cubic-bezier(.34,1.7,.64,1): se pasa un poco y vuelve.
float EaseOutBack(float t) {
    const float s = 2.2f;
    t = Clamp01(t) - 1.0f;
    return t * t * ((s + 1) * t + s) + 1.0f;
}
float EaseIn(float t) { return t * t; }
float EaseInOut(float t) { return 0.5f - 0.5f * cosf(kPi * Clamp01(t)); }
// Onda 0->1->0 en un período (keyframes "50% { ... }")
float Wave(uint32_t now, uint32_t period, uint32_t delay = 0) {
    float u = ((now + period - (delay % period)) % period) / static_cast<float>(period);
    return 0.5f - 0.5f * cosf(2.0f * kPi * u);
}

lv_opa_t Opa(float v) { return static_cast<lv_opa_t>(Clamp01(v) * 255.0f + 0.5f); }
int Px(float v) { return static_cast<int>(lroundf(v)); }

// Los setters de estilo de LVGL invalidan siempre; estos solo escriben si cambió algo.
void SetOpa(lv_obj_t* obj, float opa) {
    lv_opa_t o = Opa(opa);
    if (o == LV_OPA_TRANSP) {
        if (!lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if (lv_obj_get_style_opa(obj, LV_PART_MAIN) != o) lv_obj_set_style_opa(obj, o, 0);
}
void SetRadius(lv_obj_t* obj, float r) {
    int v = Px(r);
    if (lv_obj_get_style_radius(obj, LV_PART_MAIN) != v) lv_obj_set_style_radius(obj, v, 0);
}
void SetRotation(lv_obj_t* obj, float deg) {
    int v = Px(deg * 10.0f);
    if (lv_obj_get_style_transform_rotation(obj, LV_PART_MAIN) != v) {
        lv_obj_set_style_transform_pivot_x(obj, lv_pct(50), 0);
        lv_obj_set_style_transform_pivot_y(obj, lv_pct(50), 0);
        lv_obj_set_style_transform_rotation(obj, v, 0);
    }
}
void SetArcRotation(lv_obj_t* arc, float deg) {
    int v = static_cast<int>(deg) % 360;
    if (v < 0) v += 360;
    if (lv_arc_get_rotation(arc) != v) lv_arc_set_rotation(arc, v);
}
// Posiciona por el centro; lv_obj_set_pos/size ya ignoran valores iguales.
void PlaceCenter(lv_obj_t* obj, float cx, float cy, float w, float h) {
    int iw = std::max(1, Px(w));
    int ih = std::max(1, Px(h));
    lv_obj_set_size(obj, iw, ih);
    lv_obj_set_pos(obj, Px(cx - iw / 2.0f), Px(cy - ih / 2.0f));
}

// Mapeo de las 21 emociones del servidor a una cara (-1 = sin cara propia: queda la del estado).
int FaceForEmotion(const char* e) {
    static const char* kHappy[] = {"happy",  "laughing", "funny", "loving", "confident",
                                   "delicious", "kissy", "winking", "cool", "relaxed",
                                   "silly", "embarrassed"};
    static const char* kThink[] = {"thinking", "confused"};
    static const char* kWake[] = {"surprised", "shocked"};
    for (auto n : kHappy) if (strcmp(e, n) == 0) return 5;  // FaceState::Happy
    for (auto n : kThink) if (strcmp(e, n) == 0) return 3;  // FaceState::Think
    for (auto n : kWake) if (strcmp(e, n) == 0) return 1;   // FaceState::Wake
    if (strcmp(e, "sad") == 0) return 8;                     // FaceState::Sad
    if (strcmp(e, "crying") == 0) return 9;                  // FaceState::Cry
    if (strcmp(e, "angry") == 0) return 10;                  // FaceState::Angry
    return -1;  // neutral y sleepy: la cara del estado
}

}  // namespace

FaceDisplay::FaceDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                         int width, int height, int offset_x, int offset_y, bool mirror_x,
                         bool mirror_y, bool swap_xy)
    : SpiLcdDisplay(panel_io, panel, width, height, offset_x, offset_y, mirror_x, mirror_y,
                    swap_xy) {
    // La cara es negra: el tema oscuro mantiene legibles los avisos.
    if (auto dark = LvglThemeManager::GetInstance().GetTheme("dark")) {
        current_theme_ = dark;
    }
}

FaceDisplay::~FaceDisplay() {
    if (timer_ != nullptr) {
        lv_timer_delete(timer_);
    }
    DestroyScreens();
}

lv_obj_t* FaceDisplay::MakeBox(lv_obj_t* parent, uint32_t color) {
    lv_obj_t* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                       LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    return obj;
}

lv_obj_t* FaceDisplay::MakeArc(lv_obj_t* parent, int start_angle, int end_angle, float width) {
    lv_obj_t* arc = lv_arc_create(parent);
    lv_obj_remove_style_all(arc);
    lv_obj_remove_flag(arc, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                       LV_OBJ_FLAG_SCROLLABLE));
    lv_arc_set_rotation(arc, 0);
    lv_arc_set_bg_angles(arc, start_angle, end_angle);
    lv_arc_set_angles(arc, start_angle, end_angle);
    lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_color_hex(kColorEye), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(arc, Px(width), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
    lv_obj_add_flag(arc, LV_OBJ_FLAG_HIDDEN);
    return arc;
}

void FaceDisplay::SetupUI() {
    LcdDisplay::SetupUI();

    DisplayLockGuard lock(this);
    lv_obj_t* screen = lv_screen_active();

    // Fondo de la cara, en lugar del emoji y debajo de los avisos.
    face_ = MakeBox(screen, 0x000000);
    lv_obj_set_size(face_, kScreen, kScreen);
    lv_obj_set_pos(face_, 0, 0);
    if (emoji_box_ != nullptr) {
        lv_obj_move_to_index(face_, lv_obj_get_index(emoji_box_));
        lv_obj_add_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
    }
    // Sin barra de Wi-Fi/batería ni texto de estado ("Escuchando..."): solo la cara.
    // Los avisos temporales (volumen, etc.) siguen apareciendo arriba.
    if (top_bar_ != nullptr) {
        lv_obj_add_flag(top_bar_, LV_OBJ_FLAG_HIDDEN);
    }
    if (status_label_ != nullptr) {
        // Por opacidad y no con HIDDEN: el código base vuelve a mostrarlo tras cada aviso.
        lv_obj_set_style_opa(status_label_, LV_OPA_TRANSP, 0);
    }
    // Los subtítulos tapaban la boca: se ocultan (el texto sigue en el log).
    SetHideSubtitle(true);

    // Anillo naranja del "ping" al despertar (f2::before)
    ring_ = lv_obj_create(face_);
    lv_obj_remove_style_all(ring_);
    lv_obj_remove_flag(ring_, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                         LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_set_style_border_color(ring_, lv_color_hex(kColorAccent), 0);
    lv_obj_set_style_border_width(ring_, Px(S(2)), 0);
    lv_obj_set_style_border_opa(ring_, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ring_, Px(S(42)), 0);
    lv_obj_add_flag(ring_, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < 2; i++) {
        cheek_[i] = MakeBox(face_, kColorCheek);
        lv_obj_set_style_radius(cheek_[i], LV_RADIUS_CIRCLE, 0);

        eye_[i] = MakeBox(face_, kColorEye);
        pupil_[i] = MakeBox(eye_[i], kColorPupil);
        lv_obj_set_style_radius(pupil_[i], LV_RADIUS_CIRCLE, 0);
        // box-shadow: inset 0 -5px 0 #3fa97b -> borde inferior verde
        lv_obj_set_style_border_color(pupil_[i], lv_color_hex(kColorPupilRim), 0);
        lv_obj_set_style_border_width(pupil_[i], Px(S(5)), 0);
        lv_obj_set_style_border_side(pupil_[i], LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_opa(pupil_[i], LV_OPA_COVER, 0);
        lv_obj_t* shine = MakeBox(pupil_[i], 0xffffff);
        lv_obj_set_style_radius(shine, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_size(shine, Px(S(8)), Px(S(8)));
        lv_obj_align(shine, LV_ALIGN_TOP_RIGHT, -Px(S(5)), Px(S(4)));

        arc_eye_[i] = MakeArc(face_, 180, 360, S(5));  // ∩
        // Espiral de mareado: anillo sin el cuarto izquierdo + anillo chico sin el derecho
        spiral_out_[i] = MakeArc(face_, 225, 135, S(4));
        spiral_in_[i] = MakeArc(face_, 45, 315, S(3));

        // Párpado negro en diagonal (enojado): tapa la parte de adentro del ojo
        lids_[i] = MakeBox(face_, 0x000000);
        lv_obj_add_flag(lids_[i], LV_OBJ_FLAG_HIDDEN);

        // Lágrima celeste (llorando)
        tears_[i] = MakeBox(face_, kColorTear);
        lv_obj_set_style_radius(tears_[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_add_flag(tears_[i], LV_OBJ_FLAG_HIDDEN);

        brow_[i] = MakeBox(face_, kColorEye);
        lv_obj_set_style_radius(brow_[i], LV_RADIUS_CIRCLE, 0);
    }

    mouth_ = MakeBox(face_, kColorEye);
    smile_ = MakeArc(face_, 0, 180, S(5));    // U
    frown_ = MakeArc(face_, 180, 360, S(5));  // ∩

    // "zZ" naranja de dormido. Fuente compilada en el firmware: la fuente del tema se
    // reemplaza (y se libera) al cargar los assets, así que no se puede guardar su puntero.
    for (int i = 0; i < 2; i++) {
        zz_[i] = lv_label_create(face_);
        lv_label_set_text(zz_[i], i == 0 ? "z" : "Z");
        lv_obj_set_style_text_color(zz_[i], lv_color_hex(kColorAccent), 0);
        lv_obj_set_style_text_font(zz_[i], &lv_font_montserrat_14, 0);
    }
    for (int i = 0; i < 5; i++) {
        eq_[i] = MakeBox(face_, kColorAccent);
        lv_obj_set_style_radius(eq_[i], Px(S(3)), 0);
    }
    for (int i = 0; i < 3; i++) {
        dots_[i] = MakeBox(face_, kColorAccent);
        lv_obj_set_style_radius(dots_[i], LV_RADIUS_CIRCLE, 0);

        // Estrellitas de mareado: rombos amarillos (la fuente no trae el carácter ★)
        stars_[i] = MakeBox(face_, kColorStar);
        lv_obj_set_size(stars_[i], Px(kStarSize * 0.72f), Px(kStarSize * 0.72f));
        lv_obj_set_style_radius(stars_[i], 2, 0);
        SetRotation(stars_[i], 45);
        lv_obj_add_flag(stars_[i], LV_OBJ_FLAG_HIDDEN);
    }
    CreateIdleObjects();          // pelota, avión, pájaro y notas (adelante de la cara)
    CreateScreens();              // pantallas del cubo (recordatorios, juegos), arriba de todo
    lv_obj_update_layout(face_);  // fija el tamaño de las letras una sola vez

    uint32_t now = lv_tick_get();
    state_ = FaceState::Sleep;
    current_ = PoseFor(state_);
    from_ = current_;
    state_since_ = now - kGeomMs;
    next_blink_ = now + 2000;
    ApplyPose(current_, 1.0f, now);

    timer_ = lv_timer_create(TimerCb, 33, this);
    ESP_LOGI(TAG, "Face v2 ready");
}

bool FaceDisplay::SetEmotion(const char* emotion) {
    if (emotion == nullptr) {
        return false;
    }
    int face = FaceForEmotion(emotion);
    if (strcmp(emotion, "neutral") != 0) {
        ESP_LOGI(TAG, "Emotion: %s -> face %d", emotion, face);
    }
    uint32_t now = lv_tick_get();
    if (face >= 0) {
        // Llega al principio de cada respuesta: dura toda la respuesta (y al menos 2,5 s).
        // A veces llegan varias seguidas (contento, sorprendido, contento en medio segundo):
        // si la actual es reciente, la nueva espera su turno y se queda la última.
        int cur = emotion_face_.load();
        bool recent = cur >= 0 && now - emotion_set_at_.load() < kDwellMs;
        if (cur == face) {
            pending_face_.store(-1);
        } else if (recent) {
            pending_face_.store(face);
        } else {
            emotion_face_.store(face);
            emotion_set_at_.store(now);
            pending_face_.store(-1);
        }
        emotion_until_.store(now + kEmotionMs);
        emotion_hold_.store(true);
    } else if (emotion_face_.load() >= 0) {
        // "neutral" (lo manda la app al cambiar de estado): no cortar de golpe,
        // la expresión se queda un momento y vuelve suave a la cara normal.
        emotion_hold_.store(false);
        uint32_t until = emotion_until_.load();
        if (static_cast<int32_t>(until - (now + kLingerMs)) < 0) {
            emotion_until_.store(now + kLingerMs);
        }
    }
    return true;  // nunca se dibuja el emoji original
}

void FaceDisplay::SetChatMessage(const char* role, const char* content) {
    LcdDisplay::SetChatMessage(role, content);
    // La transcripción de lo que dijiste marca el paso de "escuchando" a "pensando".
    if (role != nullptr && strcmp(role, "user") == 0 && content != nullptr && content[0] != '\0') {
        user_spoke_.store(true);
    }
}

void FaceDisplay::OnShake() {
    uint32_t now = lv_tick_get();
    shake_at_.store(now == 0 ? 1 : now);
}

void FaceDisplay::TimerCb(lv_timer_t* timer) {
    static_cast<FaceDisplay*>(lv_timer_get_user_data(timer))->Tick();
}

FaceDisplay::Pose FaceDisplay::PoseFor(FaceState state) {
    // Base: valores comunes de .f2 (.e2 40x56 top 50, .p2 24 px, .brow top 26, .m2 18x8)
    Pose p{};
    p.eye_w = S(40);
    p.eye_h = S(56);
    p.eye_top = S(50);
    p.eye_radius = 200;  // óvalo (LVGL lo limita a min(w,h)/2)
    p.eye_opa = 1;
    p.pupil = S(24);
    p.pupil_opa = 1;
    p.brow_y = S(26);
    p.mouth_w = S(18);
    p.mouth_h = S(8);

    switch (state) {
        case FaceState::Sleep:  // ojos como líneas finas, sin pupila, "zZ"
            p.eye_h = S(5);
            p.eye_top = S(82);
            p.eye_radius = S(5);
            p.pupil_opa = 0;
            p.zz_opa = 1;
            break;
        case FaceState::Wake:  // ojos grandes con "pop", boca redonda, cejas arriba
            p.eye_h = S(62);
            p.eye_top = S(44);
            p.brow_y = S(26) - S(8);
            p.brow_opa = 0.9f;
            p.mouth_w = S(14);
            p.mouth_h = S(14);
            p.mouth_opa = 1;
            break;
        case FaceState::Listen:  // ojos y pupilas grandes, inclinada, ecualizador
            p.eye_w = S(44);
            p.eye_h = S(64);
            p.eye_top = S(44);
            p.pupil = S(28);
            p.brow_y = S(26) - S(5);
            p.brow_opa = 0.9f;
            p.tilt = 1;
            p.eq_opa = 1;
            break;
        case FaceState::Think:  // pupilas que miran a los costados, una ceja arriba, puntitos
            p.eye_top = S(48);
            p.brow_l_dy = -S(8);
            p.brow_l_rot = -12;
            p.brow_r_dy = S(2);
            p.brow_opa = 0.9f;
            p.dots_opa = 1;
            p.look_amt = 1;
            break;
        case FaceState::Speak:  // ojos que se achican, boca que habla, cachetes
            p.brow_opa = 0.8f;
            p.brow_wave_amt = 0.15f;  // casi todo el movimiento lo da el énfasis de la voz
            p.cheek_opa = 0.4f;
            p.mouth_opa = 1;
            p.talk_amt = 1;
            p.squash_amt = 0.3f;
            // Sin rebote de toda la cara: obligaba a redibujar casi toda la pantalla en cada
            // cuadro mientras se reproduce el audio.
            p.bob_amt = 0;
            break;
        case FaceState::Happy:  // ojos en arco, sonrisa en U, cachetes
            p.eye_h = S(20);
            p.eye_top = S(70);
            p.eye_opa = 0;
            p.arc_opa = 1;
            p.pupil_opa = 0;
            p.cheek_opa = 0.65f;
            p.smile_opa = 1;
            break;
        case FaceState::Agitated:  // tiembla, ojos enormes, pupilas chiquitas, boca en "O"
            p.eye_w = S(46);
            p.eye_h = S(66);
            p.eye_top = S(42);
            p.pupil = S(12);
            p.brow_y = S(26) - S(9);
            p.brow_opa = 0.9f;
            p.mouth_w = S(14);
            p.mouth_h = S(14);
            p.mouth_opa = 1;
            p.shake_amt = 1;
            break;
        case FaceState::Dizzy:  // ojos en espiral, boca ondulada, cejas torcidas, estrellas
            p.eye_w = S(36);
            p.eye_h = S(36);
            p.eye_top = S(58);
            p.eye_opa = 0;
            p.spiral_opa = 1;
            p.pupil_opa = 0;
            p.brow_l_dy = -S(4);
            p.brow_r_dy = -S(4);
            p.brow_l_rot = 10;
            p.brow_r_rot = -10;
            p.brow_opa = 0.9f;
            p.mouth_w = S(22);
            p.mouth_h = S(10);
            p.mouth_opa = 1;
            p.wobble_amt = 1;
            p.sway_amt = 1;
            p.star_opa = 1;
            break;
        case FaceState::Idle:  // despierto en reposo: ojos abiertos, sonrisita, cejas suaves
            p.brow_opa = 0.5f;
            p.mouth_w = S(16);
            p.mouth_h = S(7);
            p.mouth_opa = 1;
            break;
        case FaceState::Dance:  // bailando: ojos contentos, cachetes y sonrisa
            p.eye_h = S(20);
            p.eye_top = S(70);
            p.eye_opa = 0;
            p.arc_opa = 1;
            p.pupil_opa = 0;
            p.cheek_opa = 0.6f;
            p.smile_opa = 1;
            break;
        case FaceState::Sad:  // ojos más chicos y bajos, mirada abajo, cejas preocupadas, ∩
            p.eye_h = S(46);
            p.eye_top = S(58);
            p.pupil_dy = S(8);
            p.brow_y = S(30);
            p.brow_l_rot = -16;  // punta de adentro levantada
            p.brow_r_rot = 16;
            p.brow_opa = 0.9f;
            p.frown_opa = 1;
            break;
        case FaceState::Cry:  // como triste, más entrecerrado, lágrimas y sollozo
            p.eye_h = S(38);
            p.eye_top = S(60);
            p.pupil_dy = S(6);
            p.brow_y = S(30);
            p.brow_l_rot = -20;
            p.brow_r_rot = 20;
            p.brow_opa = 0.9f;
            p.frown_opa = 1;
            p.tear_opa = 1;
            p.bob_amt = 0.6f;  // sollozo
            break;
        case FaceState::Angry:  // párpado en diagonal, cejas en "V", boca apretada
            p.eye_h = S(46);
            p.eye_top = S(54);
            p.pupil = S(20);
            p.pupil_dy = S(4);
            p.lid_opa = 1;
            p.lid_rot = 18;
            p.brow_y = S(34);
            p.brow_l_rot = 22;   // punta de adentro hacia abajo
            p.brow_r_rot = -22;
            p.brow_opa = 0.95f;
            p.mouth_w = S(24);
            p.mouth_h = S(6);
            p.mouth_opa = 1;
            break;
    }
    return p;
}

FaceDisplay::Pose FaceDisplay::Blend(const Pose& a, const Pose& b, float g, float f) {
    Pose p{};
    p.eye_w = Lerp(a.eye_w, b.eye_w, g);
    p.eye_h = Lerp(a.eye_h, b.eye_h, g);
    p.eye_top = Lerp(a.eye_top, b.eye_top, g);
    p.eye_radius = Lerp(a.eye_radius, b.eye_radius, Clamp01(g));
    p.pupil = Lerp(a.pupil, b.pupil, g);
    p.brow_y = Lerp(a.brow_y, b.brow_y, g);
    p.brow_l_dy = Lerp(a.brow_l_dy, b.brow_l_dy, g);
    p.brow_r_dy = Lerp(a.brow_r_dy, b.brow_r_dy, g);
    p.brow_l_rot = Lerp(a.brow_l_rot, b.brow_l_rot, g);
    p.brow_r_rot = Lerp(a.brow_r_rot, b.brow_r_rot, g);
    p.mouth_w = Lerp(a.mouth_w, b.mouth_w, g);
    p.mouth_h = Lerp(a.mouth_h, b.mouth_h, g);
    p.tilt = Lerp(a.tilt, b.tilt, g);
    p.eye_opa = Lerp(a.eye_opa, b.eye_opa, f);
    p.arc_opa = Lerp(a.arc_opa, b.arc_opa, f);
    p.spiral_opa = Lerp(a.spiral_opa, b.spiral_opa, f);
    p.pupil_opa = Lerp(a.pupil_opa, b.pupil_opa, f);
    p.brow_opa = Lerp(a.brow_opa, b.brow_opa, f);
    p.cheek_opa = Lerp(a.cheek_opa, b.cheek_opa, f);
    p.mouth_opa = Lerp(a.mouth_opa, b.mouth_opa, f);
    p.smile_opa = Lerp(a.smile_opa, b.smile_opa, f);
    p.zz_opa = Lerp(a.zz_opa, b.zz_opa, f);
    p.eq_opa = Lerp(a.eq_opa, b.eq_opa, f);
    p.dots_opa = Lerp(a.dots_opa, b.dots_opa, f);
    p.star_opa = Lerp(a.star_opa, b.star_opa, f);
    p.look_amt = Lerp(a.look_amt, b.look_amt, f);
    p.squash_amt = Lerp(a.squash_amt, b.squash_amt, f);
    p.bob_amt = Lerp(a.bob_amt, b.bob_amt, f);
    p.talk_amt = Lerp(a.talk_amt, b.talk_amt, f);
    p.brow_wave_amt = Lerp(a.brow_wave_amt, b.brow_wave_amt, f);
    p.shake_amt = Lerp(a.shake_amt, b.shake_amt, f);
    p.sway_amt = Lerp(a.sway_amt, b.sway_amt, f);
    p.wobble_amt = Lerp(a.wobble_amt, b.wobble_amt, f);
    p.pupil_dy = Lerp(a.pupil_dy, b.pupil_dy, g);
    p.lid_rot = Lerp(a.lid_rot, b.lid_rot, Clamp01(g));
    p.frown_opa = Lerp(a.frown_opa, b.frown_opa, f);
    p.tear_opa = Lerp(a.tear_opa, b.tear_opa, f);
    p.lid_opa = Lerp(a.lid_opa, b.lid_opa, f);
    return p;
}

FaceDisplay::Pose FaceDisplay::TalkOverlay(const Pose& base, FaceState state) {
    Pose p = base;
    // Cuánto abre la boca al hablar según la emoción.
    float amount = 0.9f;
    switch (state) {
        case FaceState::Happy: amount = 1.0f; break;
        case FaceState::Angry: amount = 1.0f; break;
        case FaceState::Sad: amount = 0.55f; break;
        case FaceState::Cry: amount = 0.65f; break;
        case FaceState::Think: amount = 0.75f; break;
        default: break;
    }
    p.mouth_opa = 1;
    p.talk_amt = amount;
    p.smile_opa = 0;   // la boca que habla reemplaza a la sonrisa / al arco triste
    p.frown_opa = 0;
    p.brow_wave_amt = std::max(p.brow_wave_amt, 0.1f);  // el resto lo da el énfasis
    return p;
}

FaceDisplay::FaceState FaceDisplay::PickState(uint32_t now) {
    DeviceState ds = Application::GetInstance().GetDeviceState();
    bool left_speaking = last_ds_ == kDeviceStateSpeaking && ds != kDeviceStateSpeaking;
    last_ds_ = ds;
    if (ds != kDeviceStateListening) {
        user_spoke_.store(false);
    }
    if (left_speaking && emotion_hold_.load()) {
        // Terminó la respuesta: la expresión se queda un momento y después se relaja.
        emotion_hold_.store(false);
        emotion_until_.store(now + kLingerMs);
    }

    // Sacudida: agitado y después mareado, por encima de cualquier otro estado.
    uint32_t shake = shake_at_.load();
    if (shake != 0) {
        uint32_t t = now - shake;
        if (t < kAgitatedMs) {
            return FaceState::Agitated;
        }
        if (t < kAgitatedMs + kDizzyMs) {
            return FaceState::Dizzy;
        }
        shake_at_.compare_exchange_strong(shake, 0);
    }

    bool awake = ds == kDeviceStateConnecting || ds == kDeviceStateListening ||
                 ds == kDeviceStateSpeaking || ds == kDeviceStateNotifying;
    if (!awake && reminder_on_.load()) {
        // Recordatorio en pantalla: atento, sin juegos ni animaciones de reposo.
        was_asleep_ = true;
        wake_until_ = 0;
        in_idle_ = false;
        skit_ = Skit::None;
        game_ = Game::None;
        idle_phase_ = IdlePhase::Awake;
        return FaceState::Listen;
    }
    if (!awake) {
        was_asleep_ = true;
        wake_until_ = 0;
        emotion_face_.store(-1);
        pending_face_.store(-1);
        // En reposo: despierto mirando, jugando o durmiendo un rato (face_idle.cc).
        return UpdateIdle(now);
    }
    in_idle_ = false;
    skit_ = Skit::None;
    game_ = Game::None;  // si hablás en medio de un juego, el juego se corta
    idle_phase_ = IdlePhase::Awake;
    if (was_asleep_) {  // acaba de despertar ("Jarvis")
        was_asleep_ = false;
        wake_since_ = now;
        wake_until_ = now + kWakeMs;
    }
    if (now < wake_until_) {
        return FaceState::Wake;
    }

    int pending = pending_face_.load();
    if (pending >= 0 && now - emotion_set_at_.load() >= kDwellMs) {
        emotion_face_.store(pending);
        emotion_set_at_.store(now);
        pending_face_.store(-1);
    }

    int emo = emotion_face_.load();
    if (emo >= 0) {
        bool held = emotion_hold_.load() && ds == kDeviceStateSpeaking;
        if (held || static_cast<int32_t>(emotion_until_.load() - now) > 0) {
            return static_cast<FaceState>(emo);
        }
    }

    switch (ds) {
        case kDeviceStateConnecting:
            return FaceState::Wake;
        case kDeviceStateListening:
            return user_spoke_.load() ? FaceState::Think : FaceState::Listen;
        default:  // speaking / notifying
            return FaceState::Speak;
    }
}

void FaceDisplay::EnterState(FaceState state, uint32_t now) {
    if (state == state_) {
        return;
    }
    from_ = current_;  // parte de donde está, aunque la transición anterior no haya terminado
    state_ = state;
    state_since_ = now;
    blink_until_ = 0;
    double_blink_at_ = 0;
    next_blink_ = now + 1500 + esp_random() % 2000;
    if (state == FaceState::Dizzy) {
        // Globito del HTML: una frase al azar como aviso arriba (mutex de LVGL recursivo).
        ShowNotification(kDizzyPhrases[esp_random() % 4], kDizzyMs);
    }
}

void FaceDisplay::Tick() {
    uint32_t now = lv_tick_get();
    EnterState(PickState(now), now);

    uint32_t elapsed = now - state_since_;
    float geom_t = elapsed >= kGeomMs ? 1.0f : EaseOutBack(elapsed / static_cast<float>(kGeomMs));
    float fade_t = Clamp01(elapsed / static_cast<float>(kFadeMs));
    current_ = Blend(from_, PoseFor(state_), geom_t, fade_t);

    // Hablar con la expresión puesta: si el cubo está hablando y la cara es una emoción
    // (no la de "hablando" común ni agitado/mareado), la boca se mueve con esa expresión.
    // talk_mix_ se acerca suave a su objetivo (~150 ms) para que no salte de golpe.
    bool emotional = state_ != FaceState::Speak && state_ != FaceState::Sleep &&
                     state_ != FaceState::Listen && state_ != FaceState::Agitated &&
                     state_ != FaceState::Dizzy;
    float want_talk = (emotional && last_ds_ == kDeviceStateSpeaking) ? 1.0f : 0.0f;
    talk_mix_ += (want_talk - talk_mix_) * 0.3f;
    if (talk_mix_ > 0.01f) {
        current_ = Blend(current_, TalkOverlay(current_, state_), talk_mix_, talk_mix_);
    }

    // Boca sincronizada con el audio: nivel medido en el codec cada 20 ms. Abre rápido y
    // cierra un poco más lento para que no tiemble; sin audio reciente, se cierra.
    float raw = 0;
    if (esp_timer_get_time() - lip_sync::updated_us.load() < 120 * 1000) {
        raw = lip_sync::open.load();
    }
    mouth_env_ += (raw - mouth_env_) * (raw > mouth_env_ ? 0.65f : 0.35f);

    // Énfasis: cuando la voz sube de golpe por encima de su promedio (palabra acentuada).
    bool talking = last_ds_ == kDeviceStateSpeaking;

    // Mientras reproduce audio (con cualquier cara) o mientras se mueve toda la cara
    // (agitado/mareado/llorando): 20 fps. El resto: 30 fps.
    uint32_t want_period = (talking || state_ == FaceState::Agitated ||
                            state_ == FaceState::Dizzy || state_ == FaceState::Cry) ? 50 : 33;
    if (want_period != period_) {
        lv_timer_set_period(timer_, want_period);
        period_ = want_period;
    }
    speech_slow_ += (mouth_env_ - speech_slow_) * 0.06f;
    if (talking && mouth_env_ - speech_slow_ > 0.16f && now - last_emph_ > 320) {
        emph_ = 1.0f;
        last_emph_ = now;
    }
    emph_ *= 0.86f;

    // Pausas al hablar (fin de frase): ahí la gente parpadea.
    if (talking && mouth_env_ < 0.08f) {
        if (quiet_since_ == 0) quiet_since_ = now;
    } else {
        quiet_since_ = 0;
    }
    bool pause_blink = quiet_since_ != 0 && now - quiet_since_ > 280 && now - last_blink_ > 1500;

    // Cuánta "vida" (cabeza y mirada que se mueven): nada dormido o en las caras con
    // movimiento propio, la mitad escuchando, completa hablando.
    bool still = state_ == FaceState::Sleep || state_ == FaceState::Agitated ||
                 state_ == FaceState::Dizzy || state_ == FaceState::Wake;
    float alive_target = still ? 0.0f
                       : ((talking || skit_ != Skit::None || game_ != Game::None ||
                           idle_phase_ == IdlePhase::Picker) ? 1.0f : 0.5f);
    alive_ += (alive_target - alive_) * 0.08f;

    // Mirada: saltitos rápidos (sacadas). Casi siempre a vos; a veces a un costado o
    // arriba (como recordando). Triste mira más abajo; enojado te mira fijo.
    // Jugando: sigue con la mirada la pelota, el avión o el pájaro.
    float target_x, target_y;
    if (SkitTarget(now, target_x, target_y)) {
        gaze_tx_ = std::max(-S(9), std::min(S(9), (target_x - kCenter) * 0.09f));
        gaze_ty_ = std::max(-S(9), std::min(S(9), (target_y - 115.0f) * 0.09f));
        next_gaze_ = now + 400;
    } else if (now >= next_gaze_) {
        uint32_t r = esp_random() % 10;
        float jx = ((esp_random() % 100) / 100.0f - 0.5f) * S(3);
        float jy = ((esp_random() % 100) / 100.0f - 0.5f) * S(2);
        if (r < 6 || state_ == FaceState::Angry) {
            gaze_tx_ = jx;
            gaze_ty_ = jy;
        } else if (r < 8) {
            gaze_tx_ = (esp_random() % 2 ? 1 : -1) * S(6);
            gaze_ty_ = jy;
        } else if (r < 9) {
            gaze_tx_ = (esp_random() % 2 ? 1 : -1) * S(4);
            gaze_ty_ = -S(4);
        } else {
            gaze_tx_ = jx;
            gaze_ty_ = S(3);
        }
        if (state_ == FaceState::Sad || state_ == FaceState::Cry) {
            gaze_ty_ += S(3);
        }
        next_gaze_ = now + (talking ? 600 : 1000) + esp_random() % (talking ? 1700 : 2500);
    }
    gaze_x_ += (gaze_tx_ - gaze_x_) * 0.45f;
    gaze_y_ += (gaze_ty_ - gaze_y_) * 0.45f;

    // Ajustes de la cara según el juego de reposo ("¡oh!" al ver el avión, etc.)
    TweakSkitPose(current_, now);

    // Parpadeo irregular (no dormido, contento, agitado ni mareado), y también en las pausas.
    float blink = 1.0f;
    bool can_blink = state_ != FaceState::Sleep && state_ != FaceState::Happy &&
                     state_ != FaceState::Agitated && state_ != FaceState::Dizzy &&
                     state_ != FaceState::Dance;
    if (can_blink) {
        if (pause_blink && esp_random() % 10 < 6) {
            next_blink_ = now;
        }
        if (pause_blink) {
            last_blink_ = now;  // una sola chance por pausa
        }
        if (now >= next_blink_) {
            last_blink_ = now;
            blink_until_ = now + 110;
            double_blink_at_ = (esp_random() % 4 == 0) ? now + 260 : 0;
            next_blink_ = now + 1800 + esp_random() % 2800;
        }
        if (double_blink_at_ != 0 && now >= double_blink_at_) {
            blink_until_ = now + 110;
            double_blink_at_ = 0;
        }
        if (now < blink_until_) {
            blink = 0.1f;
        }
    }

    ApplyPose(current_, blink, now);
    UpdateScreens(now);
}

void FaceDisplay::ApplyPose(const Pose& pose, float blink, uint32_t now) {
    // Movimiento de toda la cara: desplazamiento (face_dx/dy) y giro (angle, en grados CSS).
    float face_dx = 0, face_dy = 0;
    float angle = -3.0f * pose.tilt;  // escuchando: rotate(-3deg)

    uint32_t since_wake = now - wake_since_;
    if (wake_since_ != 0 && since_wake < kWakeMs) {
        // keyframes pop: 35% -> -12px, 70% -> +2px, 100% -> 0
        float u = since_wake / static_cast<float>(kWakeMs);
        if (u < 0.35f) face_dy = Lerp(0, -S(12), EaseInOut(u / 0.35f));
        else if (u < 0.7f) face_dy = Lerp(-S(12), S(2), EaseInOut((u - 0.35f) / 0.35f));
        else face_dy = Lerp(S(2), 0, EaseInOut((u - 0.7f) / 0.3f));
    }
    face_dy += -S(3) * Wave(now, 600) * pose.bob_amt;  // bob .6s

    if (pose.shake_amt > 0.01f) {
        // keyframes shake .22s: (0,0,0) (-9,3,-5) (8,-3,5) (-8,2,-4) (9,-2,4) (0,0,0)
        static const float kX[] = {0, -9, 8, -8, 9, 0};
        static const float kY[] = {0, 3, -3, 2, -2, 0};
        static const float kR[] = {0, -5, 5, -4, 4, 0};
        float u = (now % 220) / 220.0f * 5.0f;
        int seg = std::min(4, static_cast<int>(u));
        float su = u - seg;
        face_dx += S(Lerp(kX[seg], kX[seg + 1], su)) * pose.shake_amt;
        face_dy += S(Lerp(kY[seg], kY[seg + 1], su)) * pose.shake_amt;
        angle += Lerp(kR[seg], kR[seg + 1], su) * pose.shake_amt;
    }
    if (pose.sway_amt > 0.01f) {
        // keyframes sway 1.8s: translateX(-7) rotate(-8) <-> translateX(7) rotate(8)
        float s = -cosf(2.0f * kPi * (now % 1800) / 1800.0f);
        face_dx += S(7) * s * pose.sway_amt;
        angle += 8.0f * s * pose.sway_amt;
    }

    // Cabeza viva: balanceo lento con frecuencias que no se repiten igual. Solo cuando NO
    // está reproduciendo audio (escuchando, o con la emoción después de hablar): mover la
    // cabeza obliga a redibujar toda la cara, y mientras habla eso entrecortaba el audio.
    const float e = emph_ * alive_;
    head_amt_ += ((last_ds_ == kDeviceStateSpeaking ? 0.0f : alive_) - head_amt_) * 0.05f;
    if (head_amt_ > 0.02f) {
        float t = now / 1000.0f;
        angle += head_amt_ * (1.3f * sinf(t * 0.83f) + 0.6f * sinf(t * 2.1f + 1.3f));
        face_dx += head_amt_ * S(2.2f) * sinf(t * 0.61f + 0.5f);
        face_dy += head_amt_ * S(1.5f) * sinf(t * 1.27f);
    }
    // Juegos de reposo: bailar al ritmo, girar la cabeza hacia lo que mira, o ir hacia
    // atrás / adelante (profundidad: fs < 1 es más lejos, fs > 1 más cerca).
    float fs = 1.0f;
    SkitHeadMotion(now, face_dx, face_dy, angle, fs);

    const float ca = cosf(angle * kDeg), sa = sinf(angle * kDeg);
    auto tx = [&](float x, float y) {
        return kCenter + ((x - kCenter) * ca - (y - kCenter) * sa) * fs + face_dx;
    };
    auto ty = [&](float x, float y) {
        return kCenter + ((x - kCenter) * sa + (y - kCenter) * ca) * fs + face_dy;
    };

    // Ojos (hablando: se achican y agrandan desde arriba, 56 -> 44 px)
    const float eye_w = std::max(2.0f, pose.eye_w);
    // Al acentuar una palabra los ojos se achinan apenas (como al sonreír con la mirada).
    const float eye_h = std::max(2.0f, (pose.eye_h - S(12) * Wave(now, 2000) * pose.squash_amt) *
                                           (1.0f - 0.12f * e));
    const float eye_cy = pose.eye_top + eye_h / 2.0f;
    const float shown_h = std::max(2.0f, eye_h * blink);
    const float eye_cx[2] = {kEyeLeftEdge + eye_w / 2.0f, kEyeRightEdge - eye_w / 2.0f};

    // Pupilas que miran de lado a lado (look 2.4s alternate: -9 <-> +9, y -9)
    float look_u = (now % 4800) / 2400.0f;
    float look_x = Lerp(-S(9), S(9), EaseInOut(look_u <= 1.0f ? look_u : 2.0f - look_u));
    // Mirada viva (sacadas) sumada; en "pensando" manda la animación propia.
    float gaze_w = alive_ * (1.0f - pose.look_amt);
    float look_dx = look_x * pose.look_amt + gaze_x_ * gaze_w;
    float look_dy = -S(9) * pose.look_amt + gaze_y_ * gaze_w;

    for (int i = 0; i < 2; i++) {
        PlaceCenter(eye_[i], tx(eye_cx[i], eye_cy), ty(eye_cx[i], eye_cy), eye_w * fs,
                    shown_h * fs);
        SetRadius(eye_[i], pose.eye_radius * fs);
        SetOpa(eye_[i], pose.eye_opa);

        float pd = std::max(2.0f, pose.pupil * fs);
        float pcx = (eye_w / 2.0f + look_dx) * fs;
        float pcy = (shown_h * 0.42f + (look_dy + pose.pupil_dy) * blink) * fs;
        lv_obj_set_size(pupil_[i], Px(pd), Px(pd));
        lv_obj_set_pos(pupil_[i], Px(pcx - pd / 2.0f), Px(pcy - pd / 2.0f));
        SetOpa(pupil_[i], pose.pupil_opa);

        // Ojos en arco (contento): círculo de 40 px del que se dibuja la mitad de arriba
        float acx = i == 0 ? kEyeLeftEdge + kArcEyeD / 2.0f : kEyeRightEdge - kArcEyeD / 2.0f;
        float acy = kArcEyeTop + kArcEyeD / 2.0f;
        PlaceCenter(arc_eye_[i], tx(acx, acy), ty(acx, acy), kArcEyeD * fs, kArcEyeD * fs);
        SetOpa(arc_eye_[i], pose.arc_opa);

        // Espirales (mareado): el anillo grande gira (.9s) y el chico al revés (.6s)
        if (pose.spiral_opa > 0.01f) {
            float scx = i == 0 ? kEyeLeftEdge + kSpiralD / 2.0f : kEyeRightEdge - kSpiralD / 2.0f;
            float scy = kSpiralTop + kSpiralD / 2.0f;
            PlaceCenter(spiral_out_[i], tx(scx, scy), ty(scx, scy), kSpiralD * fs, kSpiralD * fs);
            PlaceCenter(spiral_in_[i], tx(scx, scy), ty(scx, scy), kSpiralInD * fs, kSpiralInD * fs);
            SetArcRotation(spiral_out_[i], 360.0f * (now % 900) / 900.0f);
            SetArcRotation(spiral_in_[i], -360.0f * (now % 600) / 600.0f);
        }
        SetOpa(spiral_out_[i], pose.spiral_opa);
        SetOpa(spiral_in_[i], pose.spiral_opa);

        // Cejas (hablando: suben y bajan, bw 1.2s alternate)
        float wave = -S(4) * Wave(now, 2400) * pose.brow_wave_amt;
        // Énfasis en las cejas: suben al acentuar; enojado las baja más; triste levanta
        // la punta de adentro.
        float emph_dy = -S(5) * e;
        float emph_rot = 0;
        if (state_ == FaceState::Angry) {
            emph_dy = S(2.5f) * e;
            emph_rot = (i == 0 ? 6.0f : -6.0f) * e;
        } else if (state_ == FaceState::Sad || state_ == FaceState::Cry) {
            emph_dy = -S(3) * e;
            emph_rot = (i == 0 ? -8.0f : 8.0f) * e;
        }
        // Las cejas acompañan un poco la mirada hacia arriba
        emph_dy += std::min(0.0f, gaze_y_ * gaze_w) * 0.5f;
        float bcx = i == 0 ? kBrowLeftEdge + kBrowW / 2.0f : kBrowRightEdge - kBrowW / 2.0f;
        float bcy = pose.brow_y + kBrowH / 2.0f + (i == 0 ? pose.brow_l_dy : pose.brow_r_dy) + wave +
                    emph_dy;
        PlaceCenter(brow_[i], tx(bcx, bcy), ty(bcx, bcy), kBrowW * fs, kBrowH * fs);
        SetRotation(brow_[i], (i == 0 ? pose.brow_l_rot : pose.brow_r_rot) + emph_rot + angle);
        SetOpa(brow_[i], pose.brow_opa);

        // Cachetes
        float ccx = i == 0 ? kCheekSide + kCheekW / 2.0f : kScreen - kCheekSide - kCheekW / 2.0f;
        float ccy = kCheekTop + kCheekH / 2.0f;
        PlaceCenter(cheek_[i], tx(ccx, ccy), ty(ccx, ccy), kCheekW * fs, kCheekH * fs);
        SetOpa(cheek_[i], pose.cheek_opa);

        // Párpado (enojado): rectángulo negro girado que corta la parte de adentro del ojo.
        if (pose.lid_opa > 0.01f) {
            float inner = i == 0 ? 1.0f : -1.0f;
            float lcx = eye_cx[i] + inner * S(6);
            float lcy = pose.eye_top - S(6);
            PlaceCenter(lids_[i], tx(lcx, lcy), ty(lcx, lcy), (eye_w + S(16)) * fs, S(24) * fs);
            SetRotation(lids_[i], inner * pose.lid_rot + angle);
        }
        SetOpa(lids_[i], pose.lid_opa);

        // Lágrima (llorando): cae desde el borde de adentro del ojo y se desvanece.
        if (pose.tear_opa > 0.01f) {
            float u = ((now + i * (kTearMs / 2)) % kTearMs) / static_cast<float>(kTearMs);
            float tcx = eye_cx[i] + (i == 0 ? S(8) : -S(8));
            float tcy = pose.eye_top + eye_h - S(4) + kTearFall * EaseIn(u);
            float o = u < 0.15f ? u / 0.15f : (u > 0.7f ? (1.0f - u) / 0.3f : 1.0f);
            PlaceCenter(tears_[i], tx(tcx, tcy), ty(tcx, tcy), kTearW * fs, kTearH * fs);
            SetOpa(tears_[i], o * pose.tear_opa);
        } else {
            SetOpa(tears_[i], 0);
        }
    }

    // Boca (hablando: sigue el volumen real del audio; mareado: "qz" de 1.1s).
    // Abierta = más alta y angosta (vocal fuerte); casi cerrada = ancha y baja. Un vaivén
    // lento del ancho evita que todas las sílabas se vean iguales.
    {
        float env = mouth_env_;
        float th = S(Lerp(6, 24, env));
        float tw = S(Lerp(32, 20, env)) + S(4) * sinf(now * 0.0047f) * env;
        float mw = Lerp(pose.mouth_w, tw, pose.talk_amt);
        float mh = Lerp(pose.mouth_h, th, pose.talk_amt);
        float q = Wave(now, 1100) * pose.wobble_amt;  // qz: 50% -> 28x14, redonda
        mw += S(6) * q;
        mh += S(4) * q;
        float mcy = kMouthBottom - mh / 2.0f;
        PlaceCenter(mouth_, tx(kCenter, mcy), ty(kCenter, mcy), mw * fs, mh * fs);
        SetRadius(mouth_, std::min(mw, mh) * fs / 2.0f);
        SetOpa(mouth_, pose.mouth_opa);

        // Sonrisa en U (contento): mitad de abajo de un círculo de 36 px
        float scy = kMouthBottom - kSmileD / 2.0f;
        PlaceCenter(smile_, tx(kCenter, scy), ty(kCenter, scy), kSmileD * fs, kSmileD * fs);
        SetOpa(smile_, pose.smile_opa);

        // Boca triste ∩: mitad de arriba de un círculo de 30 px, apoyada abajo
        float fcy = kMouthBottom - S(2);
        PlaceCenter(frown_, tx(kCenter, fcy), ty(kCenter, fcy), kFrownD * fs, kFrownD * fs);
        SetOpa(frown_, pose.frown_opa);
    }

    // "zZ": suben flotando en 3 s, el segundo desfasado 1.5 s (keyframes zf del CSS).
    for (int i = 0; i < 2; i++) {
        if (pose.zz_opa <= 0.01f) {
            SetOpa(zz_[i], 0);
            continue;
        }
        float u = ((now + (i == 1 ? 1500 : 0)) % 3000) / 3000.0f;
        float e = EaseIn(u);
        float o = u < 0.25f ? (u / 0.25f) * 0.9f : 0.9f * (1.0f - (u - 0.25f) / 0.75f);
        int w = lv_obj_get_width(zz_[i]);
        int h = lv_obj_get_height(zz_[i]);
        float right = kScreen - S(26);  // .zz { right: 26px; top: 26px }
        float top = S(26) + (i == 0 ? S(6) : 0);
        lv_obj_set_pos(zz_[i], Px(right - w + Lerp(0, S(8), e)),
                       Px(top - h / 2.0f + Lerp(S(12), -S(22), e)));
        SetOpa(zz_[i], o * pose.zz_opa);
    }

    // Ecualizador: barras que suben y bajan (.8 s) con desfasajes como en el CSS.
    static const uint32_t kEqDelays[5] = {0, 150, 300, 100, 250};
    // Nivel de la voz que entra por el micrófono: sube rápido y baja más lento.
    static float mic_env = 0;
    float mic_raw = 0;
    if (esp_timer_get_time() - lip_sync::mic_us.load() < 200 * 1000) mic_raw = lip_sync::mic.load();
    mic_env += (mic_raw - mic_env) * (mic_raw > mic_env ? 0.7f : 0.25f);
    const float eq_total = 5 * kEqBarW + 4 * kEqGap;
    for (int i = 0; i < 5; i++) {
        if (pose.eq_opa <= 0.01f) {
            SetOpa(eq_[i], 0);
            continue;
        }
        // Cada barra sigue la voz, con su propio vaivén para que no suban todas iguales.
        float h = Lerp(kEqMinH, kEqMaxH,
                       std::min(1.0f, mic_env * (0.6f + 0.4f * Wave(now, 360, kEqDelays[i]))));
        float cx = kCenter - eq_total / 2.0f + i * (kEqBarW + kEqGap) + kEqBarW / 2.0f;
        // Anclada abajo: se rota el pie de la barra y se sube media altura.
        float bx = tx(cx, kEqBottom), by = ty(cx, kEqBottom);
        PlaceCenter(eq_[i], bx, by - h * fs / 2.0f, kEqBarW * fs, h * fs);
        SetOpa(eq_[i], pose.eq_opa);
    }

    // Puntitos de "pensando": rebotan (db 1s: 30% sube 6px) con desfasajes.
    static const uint32_t kDotDelays[3] = {0, 150, 300};
    for (int i = 0; i < 3; i++) {
        if (pose.dots_opa <= 0.01f) {
            SetOpa(dots_[i], 0);
            continue;
        }
        float u = ((now + 1000 - kDotDelays[i]) % 1000) / 1000.0f;
        float jump = u < 0.3f ? EaseInOut(u / 0.3f) : (u < 0.6f ? 1.0f - EaseInOut((u - 0.3f) / 0.3f) : 0);
        float cx = kDotsRight - (2 - i) * (kDot + kDotGap) - kDot / 2.0f;
        float cy = kDotsTop + kDot / 2.0f - S(6) * jump;
        PlaceCenter(dots_[i], tx(cx, cy), ty(cx, cy), kDot * fs, kDot * fs);
        SetOpa(dots_[i], pose.dots_opa);
    }

    // Estrellitas de "mareado": giran alrededor de la cabeza (spin 2s), a 120° entre sí.
    for (int i = 0; i < 3; i++) {
        if (pose.star_opa <= 0.01f) {
            SetOpa(stars_[i], 0);
            continue;
        }
        float a = (360.0f * (now % 2000) / 2000.0f + 120.0f * i) * kDeg;
        // Órbita achatada por encima de la cabeza, como en los dibujos animados.
        float sx = kCenter + kStarOrbit * 0.75f * cosf(a) + face_dx;
        float sy = 22.0f + 12.0f * sinf(a) + face_dy;
        lv_obj_set_pos(stars_[i], Px(sx - kStarSize * 0.36f), Px(sy - kStarSize * 0.36f));
        SetOpa(stars_[i], pose.star_opa);
    }

    // Anillo "ping" al despertar: crece de 1 a 1.4 y se desvanece en .8 s.
    if (wake_since_ != 0 && since_wake < kPingMs) {
        float u = since_wake / static_cast<float>(kPingMs);
        float size = Lerp(S(150), S(150) * 1.4f, EaseIn(u) * 0.5f + u * 0.5f);
        PlaceCenter(ring_, kCenter, kCenter + face_dy, size, size);
        SetOpa(ring_, 0.9f * (1.0f - u));
    } else {
        SetOpa(ring_, 0);
    }

    // Pelota, avión, pájaro o notas del juego de reposo (face_idle.cc)
    DrawSkit(now);
}
