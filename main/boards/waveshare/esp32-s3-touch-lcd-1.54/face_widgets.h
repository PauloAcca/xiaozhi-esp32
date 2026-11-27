// Piezas comunes de las pantallas del cubo (recordatorios y juegos), en el estilo de la cara v2:
// fondo negro, blanco azulado, naranja de acento y cachetes rosados. Todo en coordenadas de la
// pantalla de 240 x 240 px (las mismas del HTML de diseño del roadmap).
#ifndef FACE_WIDGETS_H
#define FACE_WIDGETS_H

#include <lvgl.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

// Fuentes compiladas en el firmware (con ¿ ¡ y acentos).
LV_FONT_DECLARE(font_noto_sans_basic_14_1);
LV_FONT_DECLARE(font_noto_sans_basic_16_4);
LV_FONT_DECLARE(font_noto_sans_basic_20_4);
LV_FONT_DECLARE(font_noto_sans_basic_30_4);
LV_FONT_DECLARE(lv_font_montserrat_48);

namespace fw {

constexpr uint32_t kWhite = 0xeaf3ff;     // blanco azulado
constexpr uint32_t kOrange = 0xffb26b;    // acento
constexpr uint32_t kOrangeDeep = 0xff7a1a;
constexpr uint32_t kMute = 0x8ea0b2;      // texto secundario
constexpr uint32_t kInk = 0x1a0d05;       // texto oscuro sobre naranja
constexpr uint32_t kCheek = 0xff9bb5;
constexpr uint32_t kTrack = 0x1f2830;

constexpr float kPi = 3.14159265f;

inline float Clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
inline float Clamp(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float Lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float Smooth(float t) { t = Clamp01(t); return t * t * (3 - 2 * t); }
inline float EaseOut(float t) { t = Clamp01(t); return 1 - (1 - t) * (1 - t) * (1 - t); }
// Se pasa un poco y vuelve (como el cubic-bezier(.3,1.4,.6,1) del HTML).
inline float EaseOutBack(float t) {
    const float c1 = 1.2f, c3 = c1 + 1.0f;
    t = Clamp01(t) - 1.0f;
    return 1 + c3 * t * t * t + c1 * t * t;
}
inline int Px(float v) { return static_cast<int>(lroundf(v)); }

inline void Flag(lv_obj_t* obj, bool hidden) {
    bool now = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if (hidden && !now) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if (!hidden && now) lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

// Opacidad 0..1; con 0 se oculta (LVGL no dibuja lo oculto). Solo escribe si cambió.
inline void Show(lv_obj_t* obj, float opa) {
    lv_opa_t o = static_cast<lv_opa_t>(Clamp01(opa) * 255.0f + 0.5f);
    if (o == LV_OPA_TRANSP) {
        Flag(obj, true);
        return;
    }
    Flag(obj, false);
    if (lv_obj_get_style_opa(obj, LV_PART_MAIN) != o) lv_obj_set_style_opa(obj, o, 0);
}

// Posición y tamaño por la esquina de arriba a la izquierda.
inline void Put(lv_obj_t* obj, float x, float y, float w, float h) {
    lv_obj_set_size(obj, std::max(1, Px(w)), std::max(1, Px(h)));
    lv_obj_set_pos(obj, Px(x), Px(y));
}
// Lo mismo pero por el centro.
inline void PutC(lv_obj_t* obj, float cx, float cy, float w, float h) {
    Put(obj, cx - Px(w) / 2.0f, cy - Px(h) / 2.0f, w, h);
}

inline void Rot(lv_obj_t* obj, float deg) {
    int v = Px(deg * 10.0f);
    if (lv_obj_get_style_transform_rotation(obj, LV_PART_MAIN) != v) {
        lv_obj_set_style_transform_pivot_x(obj, lv_pct(50), 0);
        lv_obj_set_style_transform_pivot_y(obj, lv_pct(50), 0);
        lv_obj_set_style_transform_rotation(obj, v, 0);
    }
}

inline void Scale(lv_obj_t* obj, float scale) {
    int v = Px(256 * scale);
    if (lv_obj_get_style_transform_scale_x(obj, LV_PART_MAIN) != v) {
        lv_obj_set_style_transform_pivot_x(obj, lv_pct(50), 0);
        lv_obj_set_style_transform_pivot_y(obj, lv_pct(50), 0);
        lv_obj_set_style_transform_scale(obj, v, 0);
    }
}

inline void SetText(lv_obj_t* label, const char* text) {
    const char* cur = lv_label_get_text(label);
    if (cur == nullptr || strcmp(cur, text) != 0) lv_label_set_text(label, text);
}

inline void Plain(lv_obj_t* obj) {
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                       LV_OBJ_FLAG_SCROLLABLE));
}

// Caja de color (radio LV_RADIUS_CIRCLE = círculo/óvalo).
inline lv_obj_t* Box(lv_obj_t* parent, uint32_t color, int radius, float x, float y, float w,
                     float h) {
    lv_obj_t* obj = lv_obj_create(parent);
    Plain(obj);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    Put(obj, x, y, w, h);
    return obj;
}

// Contenedor transparente de pantalla completa (oculto).
inline lv_obj_t* Layer(lv_obj_t* parent) {
    lv_obj_t* obj = lv_obj_create(parent);
    Plain(obj);
    lv_obj_set_size(obj, 240, 240);
    lv_obj_set_pos(obj, 0, 0);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    return obj;
}

// Arco de circunferencia (ángulos de LVGL: 0 = derecha, crece en sentido horario).
inline lv_obj_t* Arc(lv_obj_t* parent, float x, float y, float d, int a0, int a1, float width,
                     uint32_t color) {
    lv_obj_t* arc = lv_arc_create(parent);
    Plain(arc);
    lv_arc_set_rotation(arc, 0);
    lv_arc_set_bg_angles(arc, a0, a1);
    lv_arc_set_angles(arc, a0, a1);
    lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_color_hex(color), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(arc, Px(width), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, false, LV_PART_INDICATOR);
    Put(arc, x, y, d, d);
    return arc;
}

// Texto de una línea centrado en un ancho dado. Con ancho 0 el label se ajusta al contenido.
inline lv_obj_t* Text(lv_obj_t* parent, const lv_font_t* font, uint32_t color, float x, float y,
                      float w, const char* text = "") {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_remove_flag(label, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                         LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    if (w > 0) {
        lv_obj_set_width(label, Px(w));
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    }
    lv_obj_set_pos(label, Px(x), Px(y));
    lv_label_set_text(label, text);
    return label;
}

// Etiqueta con fondo redondeado ("En 5 min", "Récord: 9").
inline lv_obj_t* Pill(lv_obj_t* parent, const lv_font_t* font, float y, const char* text) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_remove_flag(label, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                         LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(kInk), 0);
    lv_obj_set_style_bg_color(label, lv_color_hex(kOrange), 0);
    lv_obj_set_style_bg_opa(label, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(label, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(label, 12, 0);
    lv_obj_set_style_pad_ver(label, 3, 0);
    lv_label_set_text(label, text);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, Px(y));
    return label;
}

// ---- Ojos: óvalo blanco con pupila oscura (borde verde abajo) y brillo ----
struct Eye {
    lv_obj_t* eye = nullptr;
    lv_obj_t* pupil = nullptr;
    lv_obj_t* shine = nullptr;
};

inline Eye MakeEye(lv_obj_t* parent) {
    Eye e;
    e.eye = Box(parent, kWhite, LV_RADIUS_CIRCLE, 0, 0, 10, 10);
    lv_obj_set_style_clip_corner(e.eye, true, 0);
    e.pupil = Box(e.eye, 0x0d1114, LV_RADIUS_CIRCLE, 0, 0, 10, 10);
    lv_obj_set_style_border_color(e.pupil, lv_color_hex(0x3fa97b), 0);
    lv_obj_set_style_border_side(e.pupil, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_opa(e.pupil, LV_OPA_COVER, 0);
    e.shine = Box(e.pupil, 0xffffff, LV_RADIUS_CIRCLE, 0, 0, 3, 3);
    return e;
}

// (x, y, w, h) del ojo; pd = diámetro de la pupila; pt = altura del centro de la pupila
// (0..1 del alto del ojo); lx/ly = hacia dónde mira; blink 1 = abierto, 0.1 = cerrado.
inline void PlaceEye(Eye& e, float x, float y, float w, float h, float pd, float pt,
                     float lx = 0, float ly = 0, float blink = 1.0f) {
    float hh = std::max(3.0f, h * blink);
    float yy = y + (h - hh) / 2;
    Put(e.eye, x, yy, w, hh);
    Put(e.pupil, (w - pd) / 2 + lx, h * pt + ly - (h - hh) / 2 - pd / 2, pd, pd);
    int bw = std::max(2, Px(pd * 0.2f));
    if (lv_obj_get_style_border_width(e.pupil, LV_PART_MAIN) != bw) {
        lv_obj_set_style_border_width(e.pupil, bw, 0);
    }
    float sh = std::max(2.0f, pd * 0.32f);
    Put(e.shine, pd * 0.82f - sh, pd * 0.18f, sh, sh);
}

// Parpadeo del HTML: una vez cada 4,6 s, ~140 ms.
inline float BlinkAt(uint32_t now, uint32_t offset = 0) {
    uint32_t t = (now + offset) % 4600;
    return (t > 4280 && t < 4420) ? 0.1f : 1.0f;
}

// ---- Pelotas ----
inline lv_obj_t* Basketball(lv_obj_t* parent, float x, float y, float d) {
    lv_obj_t* b = Box(parent, 0xff8a2a, LV_RADIUS_CIRCLE, x, y, d, d);
    lv_obj_set_style_bg_grad_color(b, lv_color_hex(0xc4601a), 0);
    lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_clip_corner(b, true, 0);
    float t = std::max(2.0f, d / 30.0f);  // grosor de las costuras
    Box(b, kInk, 1, d / 2 - t / 2, 0, t, d);
    Box(b, kInk, 1, 0, d / 2 - t / 2, d, t);
    // Dos curvas laterales: arcos de una circunferencia grande que sale por los costados.
    float R = 0.963f * d;
    float L = Px(R * 2);
    lv_obj_t* l = Arc(b, -1.686f * d, -0.463f * d, L, 329, 31, t, kInk);
    lv_obj_t* r = Arc(b, 0.76f * d, -0.463f * d, L, 149, 211, t, kInk);
    (void)l;
    (void)r;
    return b;
}

inline lv_obj_t* Football(lv_obj_t* parent, float x, float y, float d) {
    lv_obj_t* b = Box(parent, 0xf4f7fb, LV_RADIUS_CIRCLE, x, y, d, d);
    lv_obj_set_style_bg_grad_color(b, lv_color_hex(0xc3ccd6), 0);
    lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_clip_corner(b, true, 0);
    const uint32_t patch = 0x111111;
    float c = d / 2;
    float lw = std::max(1.0f, d / 46.0f);
    for (int k = 0; k < 5; k++) {
        float a = (-90 + 72 * k) * kPi / 180.0f;
        // línea fina del parche central al del borde
        float len = d * 0.30f;
        float mid = d * 0.15f + len / 2;
        lv_obj_t* line = Box(b, 0x8a96a3, 0, c + cosf(a) * mid - len / 2, c + sinf(a) * mid - lw / 2,
                             len, lw);
        Rot(line, -90 + 72 * k);
        float ps = d * 0.28f;
        Box(b, patch, Px(ps * 0.35f), c + cosf(a) * d * 0.49f - ps / 2,
            c + sinf(a) * d * 0.49f - ps / 2, ps, ps);
    }
    float cs = d * 0.34f;
    Box(b, patch, Px(cs * 0.4f), c - cs / 2, c - cs / 2, cs, cs);
    return b;
}

}  // namespace fw

#endif  // FACE_WIDGETS_H
