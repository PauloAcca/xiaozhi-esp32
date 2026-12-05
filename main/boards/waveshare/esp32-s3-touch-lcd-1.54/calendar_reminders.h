#ifndef CALENDAR_REMINDERS_H
#define CALENDAR_REMINDERS_H

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// Recordatorios de reuniones de Google Calendar. Cada 5 min (solo con el cubo en reposo) consulta
// la app web de Apps Script (recordatorios/calendario.gs) y avisa 5 min antes y al empezar.
//
// Cómo avisa: pantalla de recordatorio (cuenta regresiva) y una conversación que arranca sola.
// xiaozhi.me no acepta texto del dispositivo, así que el cubo le "dice" al servidor una frase
// grabada ("¿Cuál es mi recordatorio de reunión?", reminder_speech.h); el asistente consulta
// self.calendar.get_meeting_reminder y lo dice con su voz, con el nombre de la reunión.
// Se repite hasta que confirmes: diciéndole "ok"/"dale" al asistente (que llama a
// self.calendar.confirm_meeting_reminder) o tocando la pantalla.
//
// Los horarios se guardan relativos a esp_timer (segundos que faltan, según el script), así no
// depende del reloj del cubo ni de la zona horaria.
class CalendarReminders {
public:
    struct Hooks {
        std::function<void()> wake;  // sacar la pantalla del modo atenuado
        std::function<void(const std::string& title, int64_t start_us, bool at_start,
                           const std::string& place)> show;
        std::function<void()> hide;
    };

    CalendarReminders(std::string url, Hooks hooks);
    bool Start();
    void RegisterTools();

    // Se pueden llamar desde cualquier tarea, también con el lock de LVGL tomado (el toque de
    // pantalla): con mutex_ tomado nunca se toca la pantalla.
    void Confirm(const char* how);

private:
    struct Event {
        std::string key;    // id + inicio: identifica la reunión (si la mueven, es otra)
        std::string title;
        std::string place;  // "Google Meet", sala... (opcional)
        int64_t start_us;   // inicio en tiempo de esp_timer
    };
    struct Fired {
        std::string key;
        int64_t start_us;
        uint8_t mask;       // kFiredBefore | kFiredStart
    };
    // El recordatorio que se está avisando (hasta que lo confirmes o se dé por vencido).
    struct Active {
        std::string title;       // una o varias reuniones
        std::string place;       // solo si es una reunión
        int64_t start_us;
        bool at_start;
        int announces = 0;
        int64_t next_at = 0;     // próximo aviso (INT64_MAX = esperando que termine la charla)
        int64_t announced_at = 0;
        bool saw_busy = false;   // el cubo pasó a conversar después del último aviso
        int64_t last_activity = 0;  // última vez que habló el asistente o se oyó voz
        std::vector<std::string> keys;  // reuniones de este aviso
        bool had_before = false;  // aviso de inicio de una reunión que ya se avisó antes
        int reasks = 0;           // veces que volvió a preguntar en la charla actual
    };

    static void TaskEntry(void* arg);
    void Run();
    bool Fetch();
    std::optional<std::string> HttpGet(std::string url);
    void CheckDue(int64_t now_us);
    void Activate(const std::vector<const Event*>& events, bool at_start, int64_t now_us);
    void Step(int64_t now_us);
    void Announce(int64_t now_us);
    std::string DescribeForAssistant();
    void CloseAfterConfirm(int64_t now_us);
    uint8_t FiredMask(const std::string& key) const;
    void MarkFired(const Event& ev, uint8_t bits);

    std::string url_;
    Hooks hooks_;
    std::mutex mutex_;  // events_, fired_, active_
    std::vector<Event> events_;
    std::vector<Fired> fired_;
    std::optional<Active> active_;
    bool wake_pending_ = false;
    std::string last_confirmed_title_;   // para no contestar "no tenés nada" justo después
    int64_t last_confirmed_at_ = 0;
    bool reask_pending_ = false;
    // 1 = confirmado, 2 = ya contestó: cortar al terminar; 3/4 = cancelado por toque: cortar ya
    std::atomic<int> close_stage_{0};
    std::atomic<int64_t> close_deadline_{0};
    TaskHandle_t task_ = nullptr;
};

#endif  // CALENDAR_REMINDERS_H
