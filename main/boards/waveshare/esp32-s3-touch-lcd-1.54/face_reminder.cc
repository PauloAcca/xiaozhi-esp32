// Avisos de reunión, con el diseño de las pantallas del cubo:
//  - "En 5 min": ojos que miran arriba, "En N min", nombre de la reunión, hora y lugar, y una
//    barra naranja que se va vaciando hasta que empieza.
//  - "¡Empieza ya!": cara de sorpresa, un punto naranja que late y el nombre.
// Los widgets se crean en CreateScreens (face_game.cc). Acá solo se llenan y se actualizan.
//
// Rendimiento (ver la regla de la cara): mientras el cubo habla solo se mueve la barra (un
// pedazo de 180 x 6 px, cinco veces por segundo) y el punto que late (34 px).

#include "face_display.h"
#include "face_screens.h"

#include <esp_timer.h>

#include <cmath>
#include <cstdio>
#include <ctime>

namespace {
constexpr int64_t kWindowUs = 5LL * 60 * 1000 * 1000;  // la barra representa 5 minutos
// Marco al borde: `len` px del perímetro (960), empezando arriba a la izquierda en sentido horario.
void SetFrame(lv_obj_t** seg, float len) {
    using namespace fw;
    float l[4];
    for (int i = 0; i < 4; i++) {
        l[i] = Clamp(len - 240.0f * i, 0, 240);
        Flag(seg[i], l[i] < 1);
    }
    if (l[0] >= 1) Put(seg[0], 0, 0, l[0], 6);
    if (l[1] >= 1) Put(seg[1], 234, 0, 6, l[1]);
    if (l[2] >= 1) Put(seg[2], 240 - l[2], 234, l[2], 6);
    if (l[3] >= 1) Put(seg[3], 0, 240 - l[3], 6, l[3]);
}

}  // namespace

void FaceDisplay::ShowReminder(const std::string& title, int64_t start_us, bool at_start,
                               const std::string& place) {
    {
        std::lock_guard<std::mutex> lock(reminder_mutex_);
        reminder_title_ = title;
        reminder_place_ = place;
    }
    reminder_start_us_.store(start_us);
    reminder_at_start_.store(at_start);
    reminder_version_.fetch_add(1);
    reminder_on_.store(true);
}

void FaceDisplay::HideReminder() {
    reminder_on_.store(false);
}

void FaceDisplay::DrawRemind(uint32_t now, bool at_start) {
    using namespace fw;
    Screens& s = *scr_;

    // Datos nuevos: título y "10:30 · Google Meet".
    uint32_t version = reminder_version_.load();
    if (version != reminder_shown_version_) {
        reminder_shown_version_ = version;
        std::string title, place;
        {
            std::lock_guard<std::mutex> lock(reminder_mutex_);
            title = reminder_title_;
            place = reminder_place_;
        }
        SetText(s.r_title, title.c_str());
        SetText(s.n_title, title.c_str());
        // Hora de inicio: el reloj del cubo ya está en hora local (disfrazada de UTC).
        int64_t rem_s = (reminder_start_us_.load() - esp_timer_get_time()) / 1000000;
        // Las reuniones empiezan en minutos redondos: redondear al minuto más cercano (si no,
        // "ahora + lo que falta" truncado da 19:39:59 para una reunión de las 19:40).
        time_t t = time(nullptr) + rem_s + 30;
        t -= t % 60;
        struct tm tm_start;
        gmtime_r(&t, &tm_start);
        char clock[8] = "";
        if (tm_start.tm_year + 1900 >= 2025) {
            snprintf(clock, sizeof(clock), "%02d:%02d", tm_start.tm_hour, tm_start.tm_min);
        }
        SetText(s.r_time, clock);
        SetText(s.r_sub, place.c_str());
        s.rem_last_sec = -100000;
    }

    int64_t remaining_us = reminder_start_us_.load() - esp_timer_get_time();
    int remaining_s = static_cast<int>((remaining_us + 999999) / 1000000);
    float blink = BlinkAt(now);

    if (!at_start) {
        // Ojos mirando arriba, con parpadeo.
        PlaceEye(s.r_eye[0], 74, 18, 28, 36, 13, 0.34f, 0, 0, blink);
        PlaceEye(s.r_eye[1], 138, 18, 28, 36, 13, 0.34f, 0, 0, blink);

        // Texto y barra: cinco veces por segundo alcanza.
        if (now - s.rem_last_draw >= 200 || s.rem_last_sec == -100000) {
            s.rem_last_draw = now;
            char text[24];
            if (remaining_s >= 60) {
                snprintf(text, sizeof(text), "En %d min", (remaining_s + 59) / 60);
            } else {
                snprintf(text, sizeof(text), "En %d s", remaining_s > 0 ? remaining_s : 0);
            }
            SetText(s.r_pill, text);
            float frac = remaining_us > 0
                             ? std::fmin(1.0f, static_cast<float>(remaining_us) / kWindowUs)
                             : 0.0f;
            SetFrame(s.r_frame, 960.0f * frac);
            s.rem_last_sec = remaining_s;
        }
    } else {
        SetFrame(s.n_frame, 960.0f);  // marco rojo completo
        // Sorpresa: ojos grandes con pupila chica, boca en "o" y un punto naranja que late.
        PlaceEye(s.n_eye[0], 62, 24, 34, 50, 10, 0.5f, 0, 0, blink);
        PlaceEye(s.n_eye[1], 144, 24, 34, 50, 10, 0.5f, 0, 0, blink);
        // Anillo del punto: se expande y se desvanece cada 1,4 s (box-shadow del HTML).
        float p = (now % 1400) / 1400.0f;
        float d = 10 + 24 * p;
        PutC(s.n_ring, s.n_dot_cx, s.n_dot_cy, d, d);
        Show(s.n_ring, 0.75f * (1 - p));
    }
}
