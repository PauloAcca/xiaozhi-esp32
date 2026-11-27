// Widgets y estado de las pantallas del cubo. Lo incluyen face_game.cc y face_reminder.cc.
#ifndef FACE_SCREENS_H
#define FACE_SCREENS_H

#include "face_display.h"
#include "face_widgets.h"

// Resorte del HTML: la mirada, los párpados y las cejas siguen su objetivo con un poco de rebote.
struct RestSpring {
    float x = 0, t = 0, v = 0, k = 0.1f, d = 0.75f;
};

enum class RestBeh { None, Bird, Plane, Ball, Clock, Sleep, Invite };

struct RestState {
    // Cara
    fw::Eye eye[2];
    lv_obj_t* lid[2] = {};
    lv_obj_t* brow[2] = {};
    lv_obj_t* cheek[2] = {};
    lv_obj_t* m_bar = nullptr;
    lv_obj_t* m_smile = nullptr;
    lv_obj_t* m_frown = nullptr;
    // Cosas que pasan
    lv_obj_t* trail = nullptr;
    lv_obj_t* plane = nullptr;
    lv_obj_t* plane_part[5] = {};
    lv_obj_t* bird = nullptr;
    lv_obj_t* bird_body = nullptr;
    lv_obj_t* bird_wing = nullptr;
    lv_obj_t* bird_eye = nullptr;
    lv_obj_t* bird_beak = nullptr;
    lv_obj_t* ball = nullptr;
    lv_obj_t* clock = nullptr;
    lv_obj_t* zz[2] = {};
    lv_obj_t* bub_big = nullptr;
    lv_obj_t* bub_small = nullptr;
    lv_obj_t* tail = nullptr;

    RestSpring px{0, 0, 0, 0.09f, 0.72f}, py{0, 0, 0, 0.09f, 0.72f}, cv{0, 0, 0, 0.08f, 0.75f};
    RestSpring sl{0.1f, 0.1f, 0, 0.05f, 0.8f}, bo{0, 0, 0, 0.1f, 0.75f}, by{0, 0, 0, 0.12f, 0.7f};
    RestSpring bt{0, 0, 0, 0.1f, 0.75f}, ck{0, 0, 0, 0.06f, 0.8f}, fy{0, 0, 0, 0.14f, 0.78f};
    RestSpring sqL{1, 1, 0, 0.25f, 0.6f}, sqR{1, 1, 0, 0.25f, 0.6f}, sc{1, 1, 0, 0.15f, 0.7f};

    float T = 0;                // segundos desde que se abrió la pantalla
    uint32_t last_ms = 0;
    float next_blink = 2, blink_t = 0, next_sac = 0, idle_to = 3;
    bool dbl = false;
    int mouth = 0;              // 0 normal, 1 "o", 2 sonrisa, 3 triste, 4 oculta
    RestBeh beh = RestBeh::None, last = RestBeh::None;
    bool tap = false;           // tocaron mientras preguntaba "¿Jugamos?"
    float clock_a = 0, clock_target = 0, zz_a = 0, zz_target = 0;
    float bub_a = 0, bub_target = 0;
    int bub_kind = 0;           // 0 nada, 1 "¿Jugamos?", 2 respuesta corta

    // pájaro
    int b_dir = 1, b_ph = 0;
    float b_x = 0, b_y = 0, b_base = 0, b_sp = 0, b_lx = 0, b_pt = 0, b_ox = 0, b_oy = 0, b_hop = 0,
          b_perch = 2.5f;
    bool b_land = false;
    // avión
    int a_dir = 1, a_ph = 0;
    float a_x = 0, a_y = 0, a_s0 = 0, a_sp = 0, a_pt = 0;
    // pelotita (también la de la invitación)
    float p_x = 0, p_y = 0, p_vx = 0, p_vy = 0, p_rot = 0, p_pt = 0;
    int p_n = 0, p_max = 3, p_ph = 0;
    bool p_missed = false;
    // hora
    float c_pt = 0;
    // sueño
    float s_dur[12] = {}, s_target[12] = {};
    int s_tag[12] = {};
    int s_idx = 0, s_n = 0;
    float s_st = 0, s_from = 0, s_pt = 0;
    // invitación
    int i_ph = 0;               // 0 pregunta, 1 aceptó, 2 triste, 3 juega solo
    float i_pt = 0, i_v = 0, i_yy = 198, i_bx = 172, i_vx = 0, i_rot = 0;
};

struct FaceDisplay::Screens {
    lv_obj_t* ov = nullptr;                 // capa opaca que tapa la cara
    lv_obj_t* layer[8] = {};                // una por Screen (índice = valor del enum)
    uint32_t since = 0;                     // desde cuándo está la pantalla actual

    // ---- Aviso de reunión (En 5 min) ----
    fw::Eye r_eye[2];
    lv_obj_t* r_brow[2] = {};
    lv_obj_t* r_pill = nullptr;
    lv_obj_t* r_title = nullptr;
    lv_obj_t* r_sub = nullptr;
    lv_obj_t* r_hint = nullptr;
    lv_obj_t* r_time = nullptr;             // hora de la reunión, grande
    lv_obj_t* r_frame[4] = {};              // marco pegado al borde que se vacía (arriba, der., abajo, izq.)
    // ---- Reunión empieza ya ----
    fw::Eye n_eye[2];
    lv_obj_t* n_brow[2] = {};
    lv_obj_t* n_dot = nullptr;
    lv_obj_t* n_ring = nullptr;             // anillo que late alrededor del punto
    lv_obj_t* n_text = nullptr;
    lv_obj_t* n_title = nullptr;
    lv_obj_t* n_frame[4] = {};              // marco rojo completo
    float n_dot_cx = 120, n_dot_cy = 130;   // centro del punto que late
    int rem_last_sec = -100000;
    uint32_t rem_last_draw = 0;

    // ---- Descanso (face_rest.cc) ----
    RestState rest;

    // ---- Menú de juegos ----
    lv_obj_t* m_ball[2] = {};
    lv_obj_t* m_label[2] = {};

    // ---- Penales ----
    lv_obj_t* p_goals = nullptr;
    lv_obj_t* p_shot = nullptr;
    lv_obj_t* p_keeper = nullptr;           // contenedor de 104 x 56 (cara con guantes)
    lv_obj_t* p_brow[2] = {};
    fw::Eye p_eye[2];
    lv_obj_t* p_mouth = nullptr;
    lv_obj_t* p_smile = nullptr;
    lv_obj_t* p_aim = nullptr;
    lv_obj_t* p_ball = nullptr;
    lv_obj_t* p_banner = nullptr;
    lv_point_precise_t p_aim_pts[2] = {{120, 193}, {120, 193}};
    int p_goals_shown = -1;
    int p_shot_shown = -1;
    int p_no = 1;                           // número de tiro (1..5)
    bool p_live = false;
    bool p_decided = false;
    uint32_t p_start = 0;
    float p_tx = 120, p_ty = 80;
    int p_zone = 0;
    int p_face_shown = 99;
    int p_face = 0;                         // cara del arquero: 0 normal, 1 festeja, -1 sorprendido
    uint32_t p_last_input = 0;
    // jugabilidad de penales: tiro por velocidad del dedo, arquero que se mueve solo
    int th_x[6] = {}, th_y[6] = {};
    uint32_t th_t[6] = {};
    int th_n = 0;
    uint32_t p_ms = 600, p_next_ok = 0;
    float p_curve = 0;
    int p_result = 0;                       // 1 gol, 2 atajada, 3 afuera, 4 palo
    float p_keeper_x = 120, p_keeper_t = 120;
    float p_bx = 120, p_by = 193, p_bs = 1;  // pelota: centro y escala

    // ---- Básquet con inclinación ----
    lv_obj_t* b_score = nullptr;
    lv_obj_t* b_timer = nullptr;
    fw::Eye b_eye[2];
    lv_obj_t* b_hoop = nullptr;
    lv_obj_t* b_ball = nullptr;
    lv_obj_t* b_banner = nullptr;
    lv_obj_t* b_hint = nullptr;
    int b_score_shown = -1;
    int b_left_shown = -1;
    float b_x = 108, b_y = 180, b_vx = 0, b_vy = 0, b_hx = 94, b_hy = 44;
    float b_tx = 0, b_ty = 0;
    float b_base[3] = {0, 0, 1};
    int b_left = 30;
    uint32_t b_acc = 0;
    bool b_started = false;
    uint32_t b_sink_at = 0;                 // 0 = jugando
    uint32_t b_time_up_at = 0;
    uint32_t b_banner_until = 0;

    // ---- Fin del partido ----
    lv_obj_t* e_title = nullptr;
    lv_obj_t* e_score = nullptr;
    lv_obj_t* e_unit = nullptr;
    lv_obj_t* e_pill = nullptr;
    lv_obj_t* e_btn[2] = {};
    int e_record = 0;
    int e_pressed = -1;

    // Banner de mensaje (¡Gol!, ¡Canasta!...), compartido por los dos juegos
    uint32_t banner_until = 0;
};

#endif  // FACE_SCREENS_H
