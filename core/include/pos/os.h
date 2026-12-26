// Core services. Unless noted, everything here belongs to the UI thread.
#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "pos/util.h"
#include "pos_hal.h"

namespace pos {

inline constexpr const char *kVersion = "0.1.0";

// ---- UI-thread dispatch -------------------------------------------------
// The only way for another thread to touch application state.
void ui_post(std::function<void()> fn);  // thread-safe
void ui_drain();                         // called by the main loop

// ---- Event bus ----------------------------------------------------------
enum class Topic { Settings, Wifi, Battery, Clock, Notifications, Link, LinkEvent, Orientation, Theme, Apps };

struct Event {
    Topic topic;
    std::string name;  // settings key, link event name, ...
    JsonRef data;      // only valid during delivery
};

// Unsubscribes when destroyed, so a closed screen cannot receive events.
class Subscription {
public:
    Subscription() = default;
    explicit Subscription(int id) : id_(id) {}
    Subscription(Subscription &&o) noexcept : id_(o.id_) { o.id_ = 0; }
    Subscription &operator=(Subscription &&o) noexcept { if (this != &o) { reset(); id_ = o.id_; o.id_ = 0; } return *this; }
    ~Subscription() { reset(); }
    void reset();

private:
    int id_ = 0;
};

[[nodiscard]] Subscription subscribe(Topic topic, std::function<void(const Event &)> fn);
void publish(Topic topic, const std::string &name = "", JsonRef data = {});

// ---- Settings -----------------------------------------------------------
// Persisted on every change; reads come from memory.
namespace settings {
void load();
std::string get(const std::string &key, const std::string &fallback = "");
int get_int(const std::string &key, int fallback);
bool get_bool(const std::string &key, bool fallback);
void set(const std::string &key, const std::string &value);
void set_int(const std::string &key, int value);
void set_bool(const std::string &key, bool value);
}  // namespace settings

// ---- Files (internal storage) -------------------------------------------
namespace store {
bool read(const std::string &name, std::string &out);
bool write(const std::string &name, const std::string &data);  // atomic replace
void remove(const std::string &name);
}  // namespace store

// ---- Log ----------------------------------------------------------------
enum class LogLevel { Debug, Info, Warn, Error };
struct LogLine { uint32_t ms; LogLevel level; std::string tag, text; };
void log(LogLevel level, const char *tag, const char *fmt, ...)  // thread-safe
#if defined(__GNUC__)
    __attribute__((format(printf, 3, 4)))
#endif
    ;
std::vector<LogLine> log_snapshot();  // thread-safe

// ---- Notifications ------------------------------------------------------
struct Notification {
    int id = 0;
    std::string app, title, body, level;  // level: info success warning error
    int64_t time = 0;
    bool read = false;
};
namespace notifications {
int push(const std::string &app, const std::string &title, const std::string &body, const std::string &level = "info");
const std::deque<Notification> &all();
int unread();
void mark_read();
void dismiss(int id);
void clear();
}  // namespace notifications

// ---- Background work ----------------------------------------------------
// One low-priority worker thread; `done` runs on the UI thread.
void run_background(std::function<void()> work, std::function<void()> done = nullptr);

// ---- Timers -------------------------------------------------------------
// UI-thread timer that stops when destroyed.
class Timer {
public:
    Timer() = default;
    Timer(uint32_t period_ms, std::function<void()> fn);
    Timer(Timer &&o) noexcept : t_(o.t_) { o.t_ = nullptr; }
    Timer &operator=(Timer &&o) noexcept { if (this != &o) { stop(); t_ = o.t_; o.t_ = nullptr; } return *this; }
    ~Timer() { stop(); }
    void stop();
    bool active() const { return t_ != nullptr; }

private:
    void *t_ = nullptr;
};
void after(uint32_t ms, std::function<void()> fn);

// ---- Clock --------------------------------------------------------------
std::string clock_text();                   // "14:42", or "--:--" before the time is known
std::string date_text(bool with_year = false);

void sound_tap();
void sound_play(int hz, int ms);  // respects the sound setting

}  // namespace pos
