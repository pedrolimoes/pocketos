#include "pos/os.h"

#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "lvgl.h"

namespace pos {

static Hal *g_hal;
Hal &hal() { return *g_hal; }
void set_hal(Hal *h) { g_hal = h; }

// ---- dispatch ----
static std::mutex g_post_mutex;
static std::vector<std::function<void()>> g_posted;

void ui_post(std::function<void()> fn) {
    std::lock_guard<std::mutex> l(g_post_mutex);
    g_posted.push_back(std::move(fn));
}

void ui_drain() {
    std::vector<std::function<void()>> batch;
    {
        std::lock_guard<std::mutex> l(g_post_mutex);
        batch.swap(g_posted);
    }
    for (auto &f : batch) f();
}

// ---- event bus ----
namespace {
struct Handler { int id; Topic topic; std::function<void(const Event &)> fn; };
}
static std::vector<std::shared_ptr<Handler>> g_handlers;
static int g_next_handler = 1;

Subscription subscribe(Topic topic, std::function<void(const Event &)> fn) {
    int id = g_next_handler++;
    g_handlers.push_back(std::make_shared<Handler>(Handler{id, topic, std::move(fn)}));
    return Subscription(id);
}

void Subscription::reset() {
    if (!id_) return;
    for (size_t i = 0; i < g_handlers.size(); i++) {
        if (g_handlers[i]->id == id_) {
            g_handlers[i]->id = 0;  // a publish in progress skips it
            g_handlers.erase(g_handlers.begin() + i);
            break;
        }
    }
    id_ = 0;
}

void publish(Topic topic, const std::string &name, JsonRef data) {
    auto handlers = g_handlers;  // handlers may subscribe or unsubscribe while running
    Event e{topic, name, data};
    for (auto &h : handlers)
        if (h->id && h->topic == topic) h->fn(e);
}

// ---- settings ----
namespace settings {
static std::map<std::string, std::string> g_values;

static void save() {
    Json j;
    for (auto &kv : g_values) j.set(kv.first.c_str(), kv.second);
    if (!hal().kv_set("system", "settings", j.dump())) log(LogLevel::Error, "settings", "could not save settings");
}

void load() {
    g_values.clear();
    std::string raw;
    if (!hal().kv_get("system", "settings", raw)) return;
    Json j = Json::parse(raw);
    if (!j.valid()) { log(LogLevel::Error, "settings", "stored settings are damaged; using defaults"); return; }
    for (const cJSON *c = j.ref().raw()->child; c; c = c->next)
        if (cJSON_IsString(c)) g_values[c->string] = c->valuestring;
}

std::string get(const std::string &k, const std::string &fb) {
    auto it = g_values.find(k);
    return it == g_values.end() ? fb : it->second;
}
int get_int(const std::string &k, int fb) {
    auto it = g_values.find(k);
    return it == g_values.end() ? fb : atoi(it->second.c_str());
}
bool get_bool(const std::string &k, bool fb) { return get_int(k, fb) != 0; }

void set(const std::string &k, const std::string &v) {
    auto it = g_values.find(k);
    if (it != g_values.end() && it->second == v) return;
    g_values[k] = v;
    save();
    publish(Topic::Settings, k);
}
void set_int(const std::string &k, int v) { set(k, std::to_string(v)); }
void set_bool(const std::string &k, bool v) { set(k, v ? "1" : "0"); }
}  // namespace settings

// ---- files ----
namespace store {
static std::string path(const std::string &n) { return hal().data().path + "/" + n; }

bool read(const std::string &name, std::string &out) {
    FILE *f = fopen(path(name).c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[512];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    fclose(f);
    return true;
}

bool write(const std::string &name, const std::string &data) {
    std::string dst = path(name), tmp = dst + ".new";
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) { log(LogLevel::Error, "store", "cannot write %s", name.c_str()); return false; }
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fclose(f) == 0 && ok;
    if (ok) {
        ::remove(dst.c_str());  // rename does not replace on Windows or FAT
        ok = rename(tmp.c_str(), dst.c_str()) == 0;
    }
    if (!ok) log(LogLevel::Error, "store", "write of %s failed", name.c_str());
    return ok;
}

void remove(const std::string &name) { ::remove(path(name).c_str()); }
}  // namespace store

// ---- log ----
static std::mutex g_log_mutex;
static std::deque<LogLine> g_log;

void log(LogLevel level, const char *tag, const char *fmt, ...) {
    char buf[240];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    uint32_t t = g_hal ? hal().ms() : 0;
    std::lock_guard<std::mutex> l(g_log_mutex);
    g_log.push_back({t, level, tag, buf});
    if (g_log.size() > 120) g_log.pop_front();
    printf("[%6u.%03u] %c %s: %s\n", (unsigned)(t / 1000), (unsigned)(t % 1000), "DIWE"[(int)level], tag, buf);
    fflush(stdout);
}

std::vector<LogLine> log_snapshot() {
    std::lock_guard<std::mutex> l(g_log_mutex);
    return {g_log.begin(), g_log.end()};
}

// ---- notifications ----
namespace notifications {
static std::deque<Notification> g_list;
static int g_next = 1;

int push(const std::string &app, const std::string &title, const std::string &body, const std::string &level) {
    Notification n;
    n.id = g_next++;
    n.app = app;
    n.title = clip(clean_text(title), 80);
    n.body = clip(clean_text(body), 240);
    n.level = level;
    n.time = (int64_t)time(nullptr);
    g_list.push_front(n);
    if (g_list.size() > 30) g_list.pop_back();
    publish(Topic::Notifications, "new");
    return n.id;
}
const std::deque<Notification> &all() { return g_list; }
int unread() { int n = 0; for (auto &x : g_list) n += !x.read; return n; }
void mark_read() { for (auto &x : g_list) x.read = true; publish(Topic::Notifications, "read"); }
void dismiss(int id) {
    for (size_t i = 0; i < g_list.size(); i++)
        if (g_list[i].id == id) { g_list.erase(g_list.begin() + i); break; }
    publish(Topic::Notifications, "dismissed");
}
void clear() { g_list.clear(); publish(Topic::Notifications, "cleared"); }
}  // namespace notifications

// ---- background worker ----
namespace {
struct Job { std::function<void()> work, done; };
struct Worker { std::mutex m; std::condition_variable cv; std::deque<Job> q; };
}

void run_background(std::function<void()> work, std::function<void()> done) {
    static Worker *w = [] {
        auto *x = new Worker;
        hal().spawn("worker", 6144, 2, [x] {
            for (;;) {
                Job j;
                {
                    std::unique_lock<std::mutex> l(x->m);
                    x->cv.wait(l, [x] { return !x->q.empty(); });
                    j = std::move(x->q.front());
                    x->q.pop_front();
                }
                j.work();
                if (j.done) ui_post(std::move(j.done));
            }
        });
        return x;
    }();
    { std::lock_guard<std::mutex> l(w->m); w->q.push_back({std::move(work), std::move(done)}); }
    w->cv.notify_one();
}

// ---- timers ----
Timer::Timer(uint32_t period, std::function<void()> fn) {
    auto *f = new std::function<void()>(std::move(fn));
    t_ = lv_timer_create([](lv_timer_t *t) {
        auto copy = *(std::function<void()> *)lv_timer_get_user_data(t);  // the callback may stop its own timer
        copy();
    }, period, f);
}
void Timer::stop() {
    if (!t_) return;
    auto *t = (lv_timer_t *)t_;
    delete (std::function<void()> *)lv_timer_get_user_data(t);
    lv_timer_delete(t);
    t_ = nullptr;
}
void after(uint32_t ms, std::function<void()> fn) {
    lv_timer_t *t = lv_timer_create([](lv_timer_t *t) {
        auto *f = (std::function<void()> *)lv_timer_get_user_data(t);
        (*f)();
        delete f;
    }, ms, new std::function<void()>(std::move(fn)));
    lv_timer_set_repeat_count(t, 1);
}

// ---- clock ----
std::string clock_text() {
    if (!hal().time_valid()) return "--:--";
    time_t t = time(nullptr);
    tm *v = localtime(&t);
    if (settings::get_bool("clock24", true)) return format("%02d:%02d", v->tm_hour, v->tm_min);
    int h = v->tm_hour % 12;
    return format("%d:%02d", h ? h : 12, v->tm_min);
}

std::string date_text(bool year) {
    if (!hal().time_valid()) return "Clock not set";
    time_t t = time(nullptr);
    char b[40];
    strftime(b, sizeof b, year ? "%a, %b %d %Y" : "%a, %b %d", localtime(&t));
    return b;
}

void sound_play(int hz, int ms) {
    if (settings::get_bool("sound", true) && !hal().info().audio.empty()) hal().tone(hz, ms);
}
void sound_tap() {
    if (settings::get_bool("tap_sound", false)) sound_play(1800, 8);
}

}  // namespace pos
