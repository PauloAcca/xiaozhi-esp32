#include "calendar_reminders.h"

#include "application.h"
#include "assets/lang_config.h"
#include "board.h"
#include "mcp_server.h"
#include "reminder_speech.h"

#include <cJSON.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/idf_additions.h>

#include <algorithm>
#include <climits>
#include <cstring>

#define TAG "CalendarReminders"

namespace {

constexpr int64_t kSecond = 1000 * 1000;
constexpr int64_t kMinute = 60 * kSecond;
constexpr int64_t kFetchEvery = 5 * kMinute;
constexpr int64_t kRetryEvery = 1 * kMinute;
constexpr int64_t kBefore = 5 * kMinute;        // primer aviso: 5 min antes
constexpr int64_t kBeforeLatest = 1 * kMinute;  // si se pasó (cubo ocupado), hasta 1 min antes
constexpr int64_t kBeforeRepeat = 30 * kSecond; // sin confirmar: otra charla 30 s después
constexpr int64_t kStartGrace = 3 * kMinute;    // aviso de inicio: hasta 3 min tarde
constexpr int64_t kStartRepeat = 30 * kSecond;  // al empezar, sin confirmar: ídem...
constexpr int64_t kStartGiveUp = 6 * kMinute;   // ...hasta 6 min después (y se va la pantalla)
constexpr int64_t kChatTimeout = 20 * kSecond;  // si la charla no arrancó, reintentar igual
constexpr int64_t kNoAnswer = 12 * kSecond;     // sin respuesta tras el aviso: volver a preguntar
constexpr int kMaxReasks = 2;                   // en la misma charla; después se corta
constexpr int64_t kWaiting = INT64_MAX;         // esperando que termine la charla del aviso
constexpr int64_t kNever = INT64_MAX - 1;       // no se repite más (queda la pantalla)
constexpr size_t kMaxBody = 16 * 1024;
constexpr size_t kMaxTitles = 3;
constexpr uint8_t kFiredBefore = 1;
constexpr uint8_t kFiredStart = 2;
constexpr uint8_t kAnnouncedBefore = 4;         // el aviso previo se llegó a decir
constexpr int64_t kCloseDeadline = 8 * kSecond; // confirmado sin respuesta hablada: cortar igual
constexpr int kCloseNow = 3;                    // close_stage_: cancelado por toque, cortar ya

std::string Sanitize(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        out += c < 0x20 ? ' ' : static_cast<char>(c);
    }
    return out;
}

std::string JoinTitles(const std::vector<const std::string*>& titles) {
    std::string out;
    for (size_t i = 0; i < titles.size(); ++i) {
        if (i > 0) {
            out += (i + 1 == titles.size()) ? " y " : ", ";
        }
        out += *titles[i];
    }
    return out;
}

std::vector<std::vector<uint8_t>> SpeechPackets() {
    std::vector<std::vector<uint8_t>> packets;
    const uint8_t* data = kReminderSpeech;
    size_t size = sizeof(kReminderSpeech);
    for (size_t i = 0; i + 2 <= size;) {
        size_t len = data[i] | (data[i + 1] << 8);
        i += 2;
        if (i + len > size) {
            break;
        }
        packets.emplace_back(data + i, data + i + len);
        i += len;
    }
    return packets;
}

}  // namespace

CalendarReminders::CalendarReminders(std::string url, Hooks hooks)
    : url_(std::move(url)), hooks_(std::move(hooks)) {}

bool CalendarReminders::Start() {
    if (url_.empty() || task_ != nullptr) {
        return false;
    }
    // Pila en PSRAM: el handshake TLS necesita varios KB y la RAM interna es escasa.
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(TaskEntry, "cal_remind", 8192, this, 1, &task_,
                                                    tskNO_AFFINITY, MALLOC_CAP_SPIRAM);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "Could not create task");
        task_ = nullptr;
        return false;
    }
    return true;
}

void CalendarReminders::RegisterTools() {
    auto& mcp = McpServer::GetInstance();
    mcp.AddTool(
        "self.calendar.get_meeting_reminder",
        "Recordatorio de reunión del Google Calendar del usuario que el cubo está avisando en este "
        "momento (nombre de la reunión y cuánto falta), o sus próximas reuniones si no hay ninguno "
        "activo. Llamala SIEMPRE que el usuario pregunte por su recordatorio de reunión o por sus "
        "próximas reuniones del calendario, y respondé según lo que devuelve (campo que_hacer). "
        "Si te vuelven a preguntar '¿Cuál es mi recordatorio de reunión?', llamala DE NUEVO aunque "
        "ya sepas la respuesta: es el cubo insistiendo y el resultado cambia en cada aviso.",
        PropertyList(), [this](const PropertyList&) -> ReturnValue { return DescribeForAssistant(); });
    mcp.AddTool(
        "self.calendar.confirm_meeting_reminder",
        "Llamala solo cuando el usuario confirma claramente que escuchó el recordatorio de "
        "reunión ('ok', 'dale', 'sí', 'ya voy', 'listo', 'entendido'). Con frases que no se "
        "entienden o sin relación, no la llames. Deja de repetir el aviso.",
        PropertyList(), [this](const PropertyList&) -> ReturnValue {
            Confirm("asistente");
            return true;
        });
}

void CalendarReminders::TaskEntry(void* arg) {
    static_cast<CalendarReminders*>(arg)->Run();
}

void CalendarReminders::Run() {
    vTaskDelay(pdMS_TO_TICKS(20 * 1000));  // que termine de arrancar y conectarse
    auto& app = Application::GetInstance();
    int64_t next_fetch = 0;
    while (true) {
        int64_t now = esp_timer_get_time();
        // Solo en reposo: no competir con el audio de una conversación (y en reposo ya hay red).
        if (now >= next_fetch && app.GetDeviceState() == kDeviceStateIdle) {
            next_fetch = now + (Fetch() ? kFetchEvery : kRetryEvery);
        }
        now = esp_timer_get_time();
        bool announce = false;
        bool wake = false;
        bool reask = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            CheckDue(now);
            if (active_) {
                Step(now);
                announce = active_ && active_->announced_at == now;
            }
            wake = wake_pending_;
            wake_pending_ = false;
            reask = reask_pending_;
            reask_pending_ = false;
        }
        if (wake && hooks_.wake) {
            hooks_.wake();
        }
        if (announce) {
            Announce(now);
        }
        if (reask && !app.StartConversationWithAudio(SpeechPackets())) {
            ESP_LOGW(TAG, "Could not ask again");
        }
        CloseAfterConfirm(esp_timer_get_time());
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

std::optional<std::string> CalendarReminders::HttpGet(std::string url) {
    auto network = Board::GetInstance().GetNetwork();
    if (network == nullptr) {
        return std::nullopt;
    }
    // Apps Script responde /exec con un 302 a script.googleusercontent.com: seguirlo a mano.
    for (int hop = 0; hop < 4; ++hop) {
        auto http = network->CreateHttp(5);
        if (!http) {
            return std::nullopt;
        }
        http->SetTimeout(10000);
        if (auto opened = http->Open("GET", url); !opened) {
            ESP_LOGW(TAG, "GET failed: %s", opened.error().ToString().c_str());
            return std::nullopt;
        }
        auto status = http->GetStatusCode();
        if (!status) {
            http->Close();
            return std::nullopt;
        }
        if (*status == 301 || *status == 302 || *status == 303 || *status == 307 || *status == 308) {
            std::string location = http->GetResponseHeader("Location");
            http->Close();
            if (location.empty()) {
                return std::nullopt;
            }
            url = std::move(location);
            continue;
        }
        if (*status != 200) {
            ESP_LOGW(TAG, "HTTP %d", *status);
            http->Close();
            return std::nullopt;
        }
        std::string body;
        char buffer[512];
        while (body.size() < kMaxBody) {
            auto n = http->Read(buffer, sizeof(buffer));
            if (!n || *n <= 0) {
                break;
            }
            body.append(buffer, *n);
        }
        http->Close();
        return body;
    }
    ESP_LOGW(TAG, "Too many redirects");
    return std::nullopt;
}

bool CalendarReminders::Fetch() {
    int64_t sent_at = esp_timer_get_time();
    auto body = HttpGet(url_);
    if (!body) {
        return false;
    }
    // en_seg se calculó en el servidor más o menos a mitad del pedido.
    int64_t now = (sent_at + esp_timer_get_time()) / 2;

    cJSON* root = cJSON_Parse(body->c_str());
    if (root == nullptr) {
        ESP_LOGW(TAG, "Invalid JSON (%u bytes)", static_cast<unsigned>(body->size()));
        return false;
    }
    cJSON* ok = cJSON_GetObjectItem(root, "ok");
    cJSON* list = cJSON_GetObjectItem(root, "eventos");
    if (!cJSON_IsTrue(ok) || !cJSON_IsArray(list)) {
        cJSON* error = cJSON_GetObjectItem(root, "error");
        ESP_LOGW(TAG, "Script error: %s", cJSON_IsString(error) ? error->valuestring : "?");
        cJSON_Delete(root);
        return false;
    }

    std::vector<Event> events;
    cJSON* item;
    cJSON_ArrayForEach(item, list) {
        cJSON* id = cJSON_GetObjectItem(item, "id");
        cJSON* start = cJSON_GetObjectItem(item, "inicio");
        cJSON* in_secs = cJSON_GetObjectItem(item, "en_seg");
        cJSON* title = cJSON_GetObjectItem(item, "titulo");
        if (!cJSON_IsString(id) || !cJSON_IsNumber(start) || !cJSON_IsNumber(in_secs) ||
            !cJSON_IsString(title)) {
            continue;
        }
        events.push_back({
            .key = std::string(id->valuestring) + "@" +
                   std::to_string(static_cast<long long>(start->valuedouble)),
            .title = Sanitize(title->valuestring),
            .place = cJSON_IsString(cJSON_GetObjectItem(item, "lugar"))
                         ? Sanitize(cJSON_GetObjectItem(item, "lugar")->valuestring)
                         : std::string(),
            .start_us = now + static_cast<int64_t>(in_secs->valuedouble) * kSecond,
        });
    }
    cJSON_Delete(root);

    ESP_LOGI(TAG, "%u upcoming events", static_cast<unsigned>(events.size()));
    for (const auto& ev : events) {
        ESP_LOGI(TAG, "  in %lld s: %s", static_cast<long long>((ev.start_us - now) / kSecond),
                 ev.title.c_str());
    }

    std::lock_guard<std::mutex> lock(mutex_);
    events_ = std::move(events);
    // Olvidar avisos de reuniones que ya pasaron.
    fired_.erase(std::remove_if(fired_.begin(), fired_.end(),
                                [now](const Fired& f) { return f.start_us < now - 30 * kMinute; }),
                 fired_.end());
    return true;
}

uint8_t CalendarReminders::FiredMask(const std::string& key) const {
    for (const auto& f : fired_) {
        if (f.key == key) {
            return f.mask;
        }
    }
    return 0;
}

void CalendarReminders::MarkFired(const Event& ev, uint8_t bits) {
    for (auto& f : fired_) {
        if (f.key == ev.key) {
            f.mask |= bits;
            return;
        }
    }
    fired_.push_back({ev.key, ev.start_us, bits});
}

// Con mutex_ tomado.
void CalendarReminders::CheckDue(int64_t now) {
    std::vector<const Event*> starting;
    std::vector<const Event*> soon;
    for (const auto& ev : events_) {
        uint8_t mask = FiredMask(ev.key);
        if (!(mask & kFiredStart) && now >= ev.start_us) {
            if (now > ev.start_us + kStartGrace) {
                // Ya empezó hace rato (p. ej. el cubo recién arranca): no avisar.
                MarkFired(ev, kFiredBefore | kFiredStart);
            } else {
                starting.push_back(&ev);
            }
        } else if (!(mask & kFiredBefore) && now >= ev.start_us - kBefore) {
            if (now > ev.start_us - kBeforeLatest) {
                MarkFired(ev, kFiredBefore);  // ya casi empieza: queda el aviso de inicio
            } else {
                soon.push_back(&ev);
            }
        }
    }
    if (!starting.empty()) {
        for (auto* ev : starting) {
            MarkFired(*ev, kFiredBefore | kFiredStart);
        }
        Activate(starting, true, now);
    } else if (!soon.empty()) {
        for (auto* ev : soon) {
            MarkFired(*ev, kFiredBefore);
        }
        // Un aviso de inicio en curso tiene prioridad sobre el "en 5 minutos" de otra reunión.
        if (!(active_ && active_->at_start)) {
            Activate(soon, false, now);
        }
    }
}

// Con mutex_ tomado.
void CalendarReminders::Activate(const std::vector<const Event*>& events, bool at_start,
                                 int64_t now) {
    std::vector<const std::string*> titles;
    for (size_t i = 0; i < events.size() && i < kMaxTitles; ++i) {
        titles.push_back(&events[i]->title);
    }
    Active a;
    a.title = JoinTitles(titles);
    if (events.size() == 1) {
        a.place = events[0]->place;
    }
    for (auto* ev : events) {
        a.keys.push_back(ev->key);
        if (FiredMask(ev->key) & kAnnouncedBefore) {
            a.had_before = true;
        }
    }
    a.start_us = events[0]->start_us;
    a.at_start = at_start;
    a.next_at = now;
    active_ = a;
    ESP_LOGI(TAG, "Reminder %s: %s", at_start ? "start" : "before", a.title.c_str());
    if (hooks_.show) {
        hooks_.show(a.title, a.start_us, at_start, a.place);  // solo guarda datos: no toma el lock de LVGL
    }
    wake_pending_ = true;  // wake toca la pantalla: se llama afuera de mutex_
}

// Con mutex_ tomado. Decide si hay que avisar ahora (marca announced_at = now) o si se terminó.
void CalendarReminders::Step(int64_t now) {
    auto& a = *active_;
    auto state = Application::GetInstance().GetDeviceState();

    if (a.at_start ? now > a.start_us + kStartGiveUp : now >= a.start_us) {
        // Inicio sin confirmar hace rato, o el previo de una reunión que ya empezó (ahí manda
        // el aviso de inicio, que CheckDue activa aparte): sacar la pantalla.
        ESP_LOGI(TAG, "Reminder expired: %s", a.title.c_str());
        active_.reset();
        if (hooks_.hide) {
            hooks_.hide();
        }
        return;
    }
    if (state != kDeviceStateIdle) {
        if (a.announces > 0 && a.next_at == kWaiting) {
            a.saw_busy = true;
            auto& app = Application::GetInstance();
            if (state == kDeviceStateSpeaking || app.IsVoiceDetected()) {
                a.last_activity = now;
            } else if (state == kDeviceStateListening && a.last_activity != 0 &&
                       now - a.last_activity > kNoAnswer) {
                // Preguntó "¿me confirmás?" y no hubo respuesta: volver a preguntar en la misma
                // charla ("¿che, estás ahí?"). Después de kMaxReasks, cortar en silencio (si no,
                // el servidor se despide a los ~70 s) y volver con otra charla al rato.
                a.last_activity = 0;
                if (a.reasks < kMaxReasks) {
                    ESP_LOGI(TAG, "No answer; asking again");
                    a.reasks++;
                    a.announces++;
                    reask_pending_ = true;
                } else {
                    ESP_LOGI(TAG, "No answer; closing the conversation");
                    app.ToggleChatState();
                }
            }
        }
        return;
    }
    if (a.next_at == kWaiting) {
        // Terminó la charla del aviso (o nunca arrancó): programar la repetición.
        if (!a.saw_busy && now - a.announced_at < kChatTimeout) {
            return;
        }
        if (a.at_start) {
            a.next_at = now + kStartRepeat;  // hasta kStartGiveUp (arriba)
        } else {
            a.next_at = now + kBeforeRepeat;
            if (a.next_at > a.start_us - kBeforeLatest) {
                a.next_at = kNever;  // el siguiente aviso ya es el de inicio
            }
        }
        ESP_LOGI(TAG, "Not confirmed; next reminder in %lld s",
                 a.next_at >= kNever ? -1LL : static_cast<long long>((a.next_at - now) / kSecond));
    }
    if (now < a.next_at) {
        return;
    }
    a.announces++;
    a.announced_at = now;
    if (!a.at_start) {
        for (const auto& key : a.keys) {
            for (auto& f : fired_) {
                if (f.key == key) {
                    f.mask |= kAnnouncedBefore;
                }
            }
        }
    }
    a.next_at = kWaiting;
    a.saw_busy = false;
    a.last_activity = 0;
    a.reasks = 0;
}

// Sin mutex_: arranca la charla del aviso.
void CalendarReminders::Announce(int64_t now) {
    auto& app = Application::GetInstance();
    if (hooks_.wake) {
        hooks_.wake();
    }
    app.Schedule([]() { Application::GetInstance().PlaySound(Lang::Sounds::OGG_POPUP); });
    vTaskDelay(pdMS_TO_TICKS(700));  // que suene antes de abrir el micrófono
    {
        // ¿Lo confirmaste (tocando la pantalla) mientras sonaba? Entonces no arrancar la charla.
        std::lock_guard<std::mutex> lock(mutex_);
        if (!active_) {
            ESP_LOGI(TAG, "Reminder cancelled before speaking");
            return;
        }
    }
    if (app.StartConversationWithAudio(SpeechPackets())) {
        ESP_LOGI(TAG, "Reminder announced");
    } else {
        ESP_LOGW(TAG, "Device busy; will retry");
    }
}

void CalendarReminders::Confirm(const char* how) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_) {
        return;
    }
    ESP_LOGI(TAG, "Reminder confirmed (%s): %s", how, active_->title.c_str());
    last_confirmed_title_ = active_->title;
    last_confirmed_at_ = esp_timer_get_time();
    active_.reset();
    if (strcmp(how, "toque") == 0) {
        // Tocaste la pantalla: cortar ya, aunque el aviso todavía no haya empezado a hablar.
        // La frase que falta mandar se descarta, así el asistente no la recibe.
        Application::GetInstance().ClearInjectedAudio();
        close_stage_.store(kCloseNow);
    } else {
        // Cuando termine de contestar ("¡Dale!"), cortar la charla en vez de quedarse escuchando.
        close_deadline_.store(esp_timer_get_time() + kCloseDeadline);
        close_stage_.store(1);
    }
    if (hooks_.hide) {
        hooks_.hide();
    }
}

void CalendarReminders::CloseAfterConfirm(int64_t now) {
    int stage = close_stage_.load();
    if (stage == 0) {
        return;
    }
    auto& app = Application::GetInstance();
    auto state = app.GetDeviceState();
    if (stage >= kCloseNow) {
        // Por toque: cortar apenas se pueda. Conectando, esperar a que abra; hablando, cortar la
        // voz (una sola vez) y después cerrar.
        if (state == kDeviceStateListening) {
            ESP_LOGI(TAG, "Cancelled by touch; closing the conversation");
            close_stage_.store(0);
            app.ClearInjectedAudio();
            app.ToggleChatState();
        } else if (state == kDeviceStateSpeaking && stage == kCloseNow) {
            close_stage_.store(kCloseNow + 1);
            app.AbortSpeaking(kAbortReasonNone);
        } else if (state == kDeviceStateIdle) {
            close_stage_.store(0);
        }
        return;
    }
    if (state == kDeviceStateSpeaking) {
        close_stage_.store(2);  // está contestando: cortar cuando termine
    } else if (state == kDeviceStateListening &&
               (stage == 2 || now > close_deadline_.load()) && !app.IsVoiceDetected()) {
        ESP_LOGI(TAG, "Confirmed; closing the conversation");
        close_stage_.store(0);
        app.ToggleChatState();
    } else if (state == kDeviceStateIdle) {
        close_stage_.store(0);
    }
}

std::string CalendarReminders::DescribeForAssistant() {
    std::lock_guard<std::mutex> lock(mutex_);
    int64_t now = esp_timer_get_time();
    cJSON* root = cJSON_CreateObject();
    if (active_) {
        int64_t remaining = active_->start_us - now;
        cJSON_AddStringToObject(root, "reunion", active_->title.c_str());
        if (remaining > 30 * kSecond) {
            cJSON_AddNumberToObject(root, "empieza_en_minutos",
                                    static_cast<int>((remaining + kMinute - 1) / kMinute));
        } else if (remaining > -kMinute) {
            cJSON_AddStringToObject(root, "estado", "está empezando ahora");
        } else {
            cJSON_AddNumberToObject(root, "empezo_hace_minutos",
                                    static_cast<int>(-remaining / kMinute));
        }
        cJSON_AddNumberToObject(root, "aviso_numero", std::max(1, active_->announces));
        std::string what;
        bool repeat = active_->announces > 1;
        if (repeat) {
            what = active_->at_start
                ? "Ya le avisaste que su reunión empezaba y no te respondió. Arrancá con algo como "
                  "'¿Che, estás ahí?' y decile, con un poco más de insistencia, que la reunión ya "
                  "empezó (decí el nombre)."
                : "Ya le avisaste y no te respondió. Arrancá con algo como '¿Che, estás ahí?' y "
                  "recordale en una frase corta la reunión y cuánto falta.";
        } else if (active_->at_start && active_->had_before) {
            what = "Ya le habías avisado unos minutos antes. Decile algo como 'Te vuelvo a recordar: "
                   "ahora empieza tu reunión' con el nombre.";
        } else if (active_->at_start) {
            what = "Avisale en una frase corta que ahora empieza su reunión (decí el nombre).";
        } else {
            what = "Avisale en una frase corta con el nombre de la reunión y cuánto falta.";
        }
        what += " Terminá SIEMPRE preguntándole si lo escuchó. Solo cuando confirme claramente "
                "('ok', 'dale', 'sí', 'ya voy', 'listo', 'entendido', 'escuché') llamá a "
                "self.calendar.confirm_meeting_reminder y contestá con una palabra o dos (por "
                "ejemplo '¡Dale!'). Si no se entiende lo que dijo o no responde, NO la llames y no "
                "te despidas: el cubo vuelve a avisar solo. Si te vuelven a preguntar '¿Cuál es mi "
                "recordatorio de reunión?', es el cubo insistiendo porque no respondió: llamá otra "
                "vez a esta herramienta y seguí su que_hacer (no repitas la misma frase).";
        cJSON_AddStringToObject(root, "que_hacer", what.c_str());
    } else {
        cJSON_AddBoolToObject(root, "recordatorio_activo", false);
        if (!last_confirmed_title_.empty() && now - last_confirmed_at_ < 2 * kMinute) {
            // La frase del aviso llegó igual al servidor, pero ya confirmaste (p. ej. tocando la
            // pantalla): que no conteste "no tenés nada".
            cJSON_AddStringToObject(root, "recien_confirmado", last_confirmed_title_.c_str());
            cJSON_AddStringToObject(root, "que_hacer",
                                    "El usuario ya confirmó este recordatorio hace un momento "
                                    "(por ejemplo tocando la pantalla). No digas que no tiene "
                                    "reuniones: contestá solo '¡Listo!' y nada más.");
            char* text = cJSON_PrintUnformatted(root);
            std::string result = text != nullptr ? text : "{}";
            cJSON_free(text);
            cJSON_Delete(root);
            return result;
        }
        cJSON* list = cJSON_AddArrayToObject(root, "proximas_reuniones");
        int count = 0;
        for (const auto& ev : events_) {
            if (ev.start_us < now - 10 * kMinute || count >= 5) {
                continue;
            }
            cJSON* item = cJSON_CreateObject();
            cJSON_AddStringToObject(item, "titulo", ev.title.c_str());
            cJSON_AddNumberToObject(item, "empieza_en_minutos",
                                    static_cast<int>((ev.start_us - now) / kMinute));
            cJSON_AddItemToArray(list, item);
            count++;
        }
        cJSON_AddStringToObject(root, "que_hacer",
                                "No hay ningún aviso pendiente. Si el usuario preguntó por sus "
                                "reuniones, contale las próximas (son de las próximas 6 horas).");
    }
    char* text = cJSON_PrintUnformatted(root);
    std::string result = text != nullptr ? text : "{}";
    cJSON_free(text);
    cJSON_Delete(root);
    return result;
}
