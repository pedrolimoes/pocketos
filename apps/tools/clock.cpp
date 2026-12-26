// Clock, alarms, timer and stopwatch. The service below runs from start-up, so
// alarms and the timer ring while the app is closed, over any screen.
#include <algorithm>

#include "tools.h"

namespace pos {
using namespace ui;

namespace {
constexpr int kMaxAlarms = 20, kSnoozeMin = 5, kMaxLaps = 99;
constexpr uint32_t kRingLimit = 5 * 60 * 1000;  // an unattended alarm gives up after this

struct Alarm {
    int id = 0, hour = 7, minute = 0;
    int days = 0;  // bit 0 = Monday; 0 = once
    bool on = true;
    uint32_t snooze_at = 0;  // hal().ms(); 0 = not snoozed. Not stored.
};

struct Ringing { std::string title, text; int alarm; };  // alarm 0 = the timer

uint32_t now_ms() { return hal().ms(); }
bool reached(uint32_t t) { return (int32_t)(now_ms() - t) >= 0; }

const char *const kDays[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};

std::string days_text(int d) {
    if (d == 0) return "Once";
    if (d == 127) return "Every day";
    if (d == 31) return "Weekdays";
    if (d == 96) return "Weekends";
    std::string s;
    for (int i = 0; i < 7; i++) if (d >> i & 1) s += (s.empty() ? "" : ", ") + std::string(kDays[i]);
    return s;
}

struct Service {
    std::vector<Alarm> alarms;
    MinuteWatch minutes;
    Timer tick;
    Subscription theme;
    std::function<void()> changed;  // set by the visible clock screen

    // Timer
    int timer_set = 300;        // seconds, the last chosen length
    uint32_t timer_left = 0;    // ms, while paused
    uint32_t timer_end = 0;     // hal().ms(), while running
    enum { Idle, Running, Paused } timer = Idle;

    // Stopwatch
    bool sw_running = false;
    uint32_t sw_start = 0, sw_sum = 0;
    std::vector<uint32_t> laps;  // total time at each lap

    // Alert
    std::vector<Ringing> ringing;
    lv_obj_t *alert = nullptr;
    uint32_t ring_start = 0, ring_next = 0;

    void load() {
        std::string raw;
        if (!store::read("clock.json", raw)) return;
        Json j = Json::parse(raw);
        if (!j.valid()) { log(LogLevel::Error, "clock", "stored alarms are damaged"); return; }
        timer_set = LV_CLAMP(1, (int)j["timer"].num(300), 86399);
        j["alarms"].each([this](JsonRef a) {
            Alarm x;
            x.id = (int)a["id"].num();
            x.hour = LV_CLAMP(0, (int)a["h"].num(), 23);
            x.minute = LV_CLAMP(0, (int)a["m"].num(), 59);
            x.days = (int)a["days"].num() & 127;
            x.on = a["on"].boolean(true);
            if (x.id > 0 && (int)alarms.size() < kMaxAlarms) alarms.push_back(x);
        });
    }
    bool save() {
        Json j, a = Json::array();
        for (auto &x : alarms) { Json e; e.set("id", x.id).set("h", x.hour).set("m", x.minute).set("days", x.days).set("on", x.on); a.push(std::move(e)); }
        j.set("timer", timer_set).set("alarms", std::move(a));
        bool ok = store::write("clock.json", j.dump());
        if (!ok) toast("Could not save", ICON_CIRCLE_ALERT);
        return ok;
    }
    void sort() { std::sort(alarms.begin(), alarms.end(), [](const Alarm &a, const Alarm &b) { return a.hour * 60 + a.minute < b.hour * 60 + b.minute; }); }
    Alarm *find(int id) { for (auto &a : alarms) if (a.id == id) return &a; return nullptr; }
    void notify() { if (changed) changed(); }

    uint32_t timer_ms() const {
        if (timer == Paused) return timer_left;
        if (timer != Running) return 0;
        int32_t d = (int32_t)(timer_end - now_ms());
        return d > 0 ? d : 0;
    }
    void timer_start(uint32_t ms) { timer = Running; timer_end = now_ms() + ms; }
    uint32_t sw_ms() const { return sw_sum + (sw_running ? now_ms() - sw_start : 0); }

    // Next time the alarm rings as unix time, or 0.
    static int64_t next(const Alarm &a, int64_t from) {
        tm n = local_time(from);
        for (int i = 0; i <= 7; i++) {
            int64_t t = day_start(n.tm_year + 1900, n.tm_mon + 1, n.tm_mday + i);
            tm d = local_time(t);
            d.tm_hour = a.hour;
            d.tm_min = a.minute;
            d.tm_isdst = -1;
            t = (int64_t)mktime(&d);
            if (t > from && (!a.days || a.days >> ((d.tm_wday + 6) % 7) & 1)) return t;
        }
        return 0;
    }

    void poll() {
        bool dirty = false;
        minutes.poll([&](int64_t t) {
            tm n = local_time(t);
            for (auto &a : alarms) {
                if (!a.on || a.hour != n.tm_hour || a.minute != n.tm_min) continue;
                if (a.days && !(a.days >> ((n.tm_wday + 6) % 7) & 1)) continue;
                if (!a.days) a.on = false;  // a one-time alarm is used up
                a.snooze_at = 0;
                dirty = true;
                ring({"Alarm", time_label(a.hour, a.minute), a.id});
            }
        });
        if (dirty) { save(); notify(); }
        for (auto &a : alarms)
            if (a.snooze_at && reached(a.snooze_at)) { a.snooze_at = 0; ring({"Alarm", time_label(a.hour, a.minute), a.id}); notify(); }
        if (timer == Running && reached(timer_end)) {
            timer = Idle;
            ring({"Time is up", "Timer " + fmt(timer_set), 0});
            notify();
        }
        if (!alert) return;
        if (now_ms() - ring_start > kRingLimit) {
            Ringing r = ringing.front();
            notifications::push("clock", r.alarm ? "Missed alarm" : "Timer finished", r.text, "warning");
            stop();
        } else if (reached(ring_next)) {
            ring_next = now_ms() + 1000;
            os::user_activity();  // keeps the display on
            static bool high;
            high = !high;
            sound_play(high ? 1175 : 880, 350);
        }
    }

    static std::string fmt(int s) { return s >= 3600 ? format("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60) : format("%02d:%02d", s / 60, s % 60); }

    void ring(Ringing r) {
        for (auto &x : ringing) if (x.alarm == r.alarm) return;
        ringing.push_back(std::move(r));
        ring_start = ring_next = now_ms();
        if (!alert) show_alert();
    }

    void stop() {
        if (!ringing.empty()) ringing.erase(ringing.begin());
        ring_start = ring_next = now_ms();
        show_alert();
        notify();
    }

    void show_alert() {
        if (alert) { lv_obj_add_flag(alert, LV_OBJ_FLAG_HIDDEN); lv_obj_delete_async(alert); alert = nullptr; }
        if (ringing.empty()) return;
        const Ringing &r = ringing.front();
        // The system layer is above the lock screen, dialogs and the status bar.
        alert = column(lv_layer_sys(), 10);
        lv_obj_set_size(alert, lv_pct(100), lv_pct(100));
        lv_obj_set_flex_align(alert, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_all(alert, 20, 0);
        lv_obj_set_style_bg_color(alert, pal().bg, 0);
        lv_obj_set_style_bg_opa(alert, LV_OPA_COVER, 0);
        lv_obj_set_style_text_color(alert, pal().text, 0);
        lv_obj_set_style_text_font(alert, font(Font::Body), 0);
        lv_obj_add_flag(alert, LV_OBJ_FLAG_CLICKABLE);
        color(icon(alert, r.alarm ? ICON_ALARM_CLOCK : ICON_TIMER, 28), pal().accent);
        label(alert, r.title, Font::Big);
        muted(alert, r.text, Font::Title);
        lv_obj_t *b = line(alert, 10);
        lv_obj_set_style_max_width(b, 260, 0);
        lv_obj_set_style_margin_top(b, 20, 0);
        lv_obj_t *later = button(b, r.alarm ? "Snooze" : "+1 min", [this] {
            if (ringing.empty()) return;
            int id = ringing.front().alarm;
            if (Alarm *a = find(id)) { a->snooze_at = now_ms() + kSnoozeMin * 60000; if (!a->snooze_at) a->snooze_at = 1; toast(format("Rings again in %d minutes", kSnoozeMin), ICON_ALARM_CLOCK); }
            else if (!id) timer_start(60000);
            stop();
        });
        lv_obj_t *halt = button(b, "Stop", [this] { stop(); }, Btn::Primary);
        for (lv_obj_t *x : {later, halt}) { lv_obj_set_height(x, 56); grow(x); }
    }

    void start() {
        load();
        sort();
        tick = Timer(200, [this] { poll(); });
        theme = subscribe(Topic::Theme, [this](const Event &) { if (alert) show_alert(); });
    }
};

Service &svc() { static Service *s = new Service; return *s; }

lv_obj_t *wide_button(lv_obj_t *p, const std::string &t, Fn fn, Btn kind, const char *glyph = nullptr) {
    lv_obj_t *b = button(p, t, std::move(fn), kind, glyph);
    lv_obj_set_height(b, 40);
    grow(b);
    return b;
}

void sound_hint(lv_obj_t *p) {
    const char *t = hal().info().audio.empty() ? "This device has no speaker. Alarms only light up the screen." :
                    !settings::get_bool("sound", true) ? "Sound is off. Alarms only light up the screen." : nullptr;
    if (t) lv_obj_set_width(muted(p, t), lv_pct(100));
}

std::string until_text(int64_t s) {
    int m = (int)((s + 59) / 60);
    if (m >= 1440) return format("in %d d %d h", m / 1440, m % 1440 / 60);
    if (m >= 60) return format("in %d h %d min", m / 60, m % 60);
    return format("in %d min", m);
}

// ---- alarm editor ----
ScreenPtr alarm_screen(int id) {
    auto a = std::make_shared<Alarm>();
    auto t = std::make_shared<TimeValue>();
    if (Alarm *x = svc().find(id)) *a = *x;
    t->hour = a->hour;
    t->minute = a->minute;
    return simple([id, a, t](SimpleScreen *, lv_obj_t *root) {
        Page p = page(root, id ? "Edit alarm" : "New alarm", id ? ICON_TRASH_2 : nullptr, [id] {
            confirm("Delete alarm?", "", "Delete", Btn::Danger, [id] {
                auto &v = svc().alarms;
                v.erase(std::remove_if(v.begin(), v.end(), [id](const Alarm &x) { return x.id == id; }), v.end());
                svc().save();
                nav::back();
            });
        });
        time_picker(p.body, t);
        lv_obj_t *days = box(p.body);
        lv_obj_set_width(days, lv_pct(100));
        lv_obj_set_flex_flow(days, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_style_pad_gap(days, 4, 0);
        int cols = landscape() ? 7 : 4, w = ((landscape() ? 300 : 220) + 4) / cols - 4;
        for (int i = 0; i < 7; i++) {
            lv_obj_t *b = button(days, kDays[i], nullptr);
            lv_obj_set_size(b, w, 36);
            lv_obj_set_style_pad_hor(b, 0, 0);
            lv_obj_set_style_bg_color(b, pal().text, LV_STATE_CHECKED);
            lv_obj_set_style_text_color(b, pal().bg, LV_STATE_CHECKED);
            if (a->days >> i & 1) lv_obj_add_state(b, LV_STATE_CHECKED);
            on_click(b, [b, a, i] {
                a->days ^= 1 << i;
                (a->days >> i & 1 ? lv_obj_add_state : lv_obj_remove_state)(b, LV_STATE_CHECKED);
            });
        }
        lv_obj_t *l = line(p.body, 0);
        wide_button(l, "Save alarm", [id, a, t] {
            auto &s = svc();
            a->hour = t->hour;
            a->minute = t->minute;
            a->on = true;
            a->snooze_at = 0;
            if (Alarm *x = s.find(id)) *x = *a;
            else {
                a->id = 1;
                for (auto &x : s.alarms) a->id = std::max(a->id, x.id + 1);
                s.alarms.push_back(*a);
            }
            s.sort();
            if (s.save() && hal().time_valid()) {
                int64_t now = (int64_t)time(nullptr);
                toast("Rings " + until_text(Service::next(*a, now) - now), ICON_ALARM_CLOCK);
            }
            nav::back();
        }, Btn::Primary);
    });
}

// ---- main screen ----
class Clock : public Screen {
public:
    void build(lv_obj_t *root) override {
        big_ = extra_ = bar_ = nullptr;
        Page p = page(root, "Clock");
        header_ = p.header;
        body_ = p.body;
        lv_obj_set_style_pad_row(body_, 6, 0);
        lv_obj_t *tabs = segments(body_, {"Clock", "Alarm", "Timer", "Stopwatch"}, tab_, [this](int i) { tab_ = i; fill(); lv_obj_scroll_to_y(body_, 0, LV_ANIM_OFF); });
        for (int i = 0; i < 4; i++) lv_obj_set_flex_grow(lv_obj_get_child(tabs, i), i == 3 ? 3 : 2);  // the last name is longer
        content_ = column(body_, 6);
        events_ = subscribe(Topic::Clock, [this](const Event &) { if (tab_ == 0) refill(); });
        settings_ = subscribe(Topic::Settings, [this](const Event &) { stale_ = true; });
        fill();
    }
    void on_show() override {
        svc().changed = [this] { refill(); };
        tick_ = Timer(100, [this] { update(); });
        refill();
    }
    void on_hide() override { svc().changed = nullptr; tick_.stop(); }
    ~Clock() override { if (tick_.active()) svc().changed = nullptr; }

private:
    // Never inside an event of the widgets that fill() deletes.
    void refill() {
        std::weak_ptr<int> alive = alive_;
        ui_post([this, alive] { if (!alive.expired()) fill(); });
    }

    void fill() {
        lv_obj_clean(content_);
        big_ = extra_ = bar_ = nullptr;
        while (lv_obj_get_child_count(header_) > 2) lv_obj_delete(lv_obj_get_child(header_, 2));
        switch (tab_) {
            case 0: fill_clock(); break;
            case 1: fill_alarms(); break;
            case 2: fill_timer(); break;
            default: fill_stopwatch();
        }
        update();
    }

    lv_obj_t *digits(const std::string &t, int top) {
        big_ = label(content_, t, Font::Clock);
        lv_obj_set_width(big_, lv_pct(100));
        lv_obj_set_style_text_align(big_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_margin_top(big_, top, 0);
        return big_;
    }
    lv_obj_t *centered(const std::string &t, Font f = Font::Body) {
        lv_obj_t *l = muted(content_, t, f);
        lv_obj_set_width(l, lv_pct(100));
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        return l;
    }

    void fill_clock() {
        auto &s = svc();
        if (!hal().time_valid()) {
            empty_state(content_, ICON_CLOCK, "The time is not set", "Connect to Wi-Fi to set it. Timer and stopwatch work without it.", "Open settings", [] { nav::open("settings"); });
            return;
        }
        digits(clock_text(), landscape() ? 0 : 22);
        std::string date = date_text(true);
        if (!settings::get_bool("clock24", true)) date = std::string(local_time((int64_t)time(nullptr)).tm_hour < 12 ? "AM" : "PM") + ", " + date;
        centered(date);
        int64_t now = (int64_t)time(nullptr), best = 0;
        for (auto &a : s.alarms) if (a.on) { int64_t t = Service::next(a, now); if (t && (!best || t < best)) best = t; }
        lv_obj_t *gap = box(content_);
        lv_obj_set_height(gap, landscape() ? 0 : 10);
        tm n = local_time(best);
        if (best) row(content_, ICON_ALARM_CLOCK, format("%s %s", kDays[(n.tm_wday + 6) % 7], time_label(n.tm_hour, n.tm_min).c_str()), "Next alarm, " + until_text(best - now));
        else row(content_, ICON_ALARM_CLOCK, "No alarm set");
        if (s.timer != Service::Idle) {
            Row t = row(content_, ICON_TIMER, "Timer", "", " ");
            extra_ = t.value;
        }
    }

    void fill_alarms() {
        auto &s = svc();
        auto add = [] {
            if ((int)svc().alarms.size() >= kMaxAlarms) { alert("Too many alarms", format("There is room for %d alarms.", kMaxAlarms)); return; }
            nav::push(alarm_screen(0));
        };
        if (!hal().time_valid()) {
            lv_obj_t *c = card(content_);
            color(label(c, "The time is not set", Font::Medium), pal().warn);
            lv_obj_set_width(muted(c, "Alarms cannot ring until the clock is set. Connect to Wi-Fi first."), lv_pct(100));
        }
        if (s.alarms.empty()) { empty_state(content_, ICON_ALARM_CLOCK, "No alarms", "", "Add alarm", add); sound_hint(content_); return; }
        icon_button(header_, ICON_PLUS, add);
        for (auto &a : s.alarms) {
            int id = a.id;
            std::string sub = days_text(a.days);
            if (a.snooze_at) sub = "Snoozed, " + until_text((int32_t)(a.snooze_at - now_ms()) / 1000);
            lv_obj_t *r = toggle_row(content_, nullptr, time_label(a.hour, a.minute), sub, a.on || a.snooze_at, [this, id](bool on) {
                if (Alarm *x = svc().find(id)) { x->on = on; x->snooze_at = 0; }
                svc().save();
                refill();
            });
            lv_obj_set_style_text_font(lv_obj_get_child(lv_obj_get_child(r, 0), 0), font(Font::Title), 0);
            lv_obj_set_height(lv_obj_get_child(lv_obj_get_child(r, 0), 0), lv_font_get_line_height(font(Font::Title)));
            lv_obj_set_style_pad_right(r, 2, 0);
            icon_button(r, ICON_PENCIL, [id] { nav::push(alarm_screen(id)); });
        }
        sound_hint(content_);
    }

    void fill_timer() {
        auto &s = svc();
        if (s.timer == Service::Idle) {
            lv_obj_t *c = card(content_);
            lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
            lv_obj_set_style_pad_ver(c, 0, 0);
            auto unit = [](const char *u) { return [u](int v) { return format("%d %s", v, u); }; };
            stepper(c, s.timer_set / 3600, 24, unit("h"), [&s](int v) { s.timer_set = v * 3600 + s.timer_set % 3600; });
            stepper(c, s.timer_set / 60 % 60, 60, unit("m"), [&s](int v) { s.timer_set = s.timer_set / 3600 * 3600 + v * 60 + s.timer_set % 60; });
            stepper(c, s.timer_set % 60, 60, unit("s"), [&s](int v) { s.timer_set = s.timer_set / 60 * 60 + v; });
            lv_obj_t *l = line(content_, 6);
            for (int m : {1, 5, 10, 25}) {
                lv_obj_t *b = button(l, format("%d min", m), [this, m] { svc().timer_set = m * 60; refill(); });
                lv_obj_set_style_pad_hor(b, 0, 0);
                lv_obj_set_height(b, 36);
                grow(b);
            }
            l = line(content_, 0);
            wide_button(l, "Start timer", [this] {
                auto &s = svc();
                if (!s.timer_set) { toast("Choose a length first"); return; }
                s.save();
                s.timer_start(s.timer_set * 1000u);
                lv_obj_scroll_to_y(body_, 0, LV_ANIM_OFF);
                refill();
            }, Btn::Primary, ICON_PLAY);
            return;
        }
        digits(" ", landscape() ? 0 : 22);
        bar_ = progress(content_, 0, pal().accent);
        lv_bar_set_range(bar_, 0, 1000);
        centered(s.timer == Service::Paused ? "Paused" : "of " + Service::fmt(s.timer_set));
        lv_obj_t *l = line(content_, 8);
        lv_obj_set_style_margin_top(l, 8, 0);
        wide_button(l, "Cancel", [this] { svc().timer = Service::Idle; refill(); }, Btn::Normal);
        bool paused = s.timer == Service::Paused;
        wide_button(l, paused ? "Resume" : "Pause", [this, paused] {
            auto &s = svc();
            if (paused) s.timer_start(s.timer_left);
            else { s.timer_left = s.timer_ms(); s.timer = Service::Paused; }
            refill();
        }, Btn::Primary, paused ? ICON_PLAY : ICON_PAUSE);
        sound_hint(content_);
    }

    static std::string sw_text(uint32_t ms) {
        uint32_t s = ms / 1000;
        return s < 3600 ? format("%02u:%02u.%u", (unsigned)(s / 60), (unsigned)(s % 60), (unsigned)(ms / 100 % 10))
                        : format("%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
    }

    void fill_stopwatch() {
        auto &s = svc();
        digits(" ", landscape() ? 0 : 6);
        lv_obj_t *l = line(content_, 8);
        bool zero = !s.sw_running && !s.sw_sum;
        lv_obj_t *left = wide_button(l, s.sw_running ? "Lap" : "Reset", [this] {
            auto &s = svc();
            if (s.sw_running) { if ((int)s.laps.size() < kMaxLaps) s.laps.push_back(s.sw_ms()); else toast("No room for more laps"); }
            else { s.sw_sum = 0; s.laps.clear(); }
            refill();
        }, Btn::Normal);
        set_enabled(left, !zero);
        wide_button(l, s.sw_running ? "Stop" : zero ? "Start" : "Continue", [this] {
            auto &s = svc();
            if (s.sw_running) { s.sw_sum = s.sw_ms(); s.sw_running = false; }
            else { s.sw_start = now_ms(); s.sw_running = true; }
            refill();
        }, Btn::Primary);
        for (int i = (int)s.laps.size() - 1; i >= 0; i--) {
            lv_obj_t *r = line(content_, 8);
            lv_obj_set_style_pad_hor(r, 4, 0);
            grow(muted(r, format("Lap %d", i + 1), Font::Body));
            label(r, sw_text(s.laps[i] - (i ? s.laps[i - 1] : 0)), Font::Medium);
            muted(r, sw_text(s.laps[i]), Font::Body);
        }
    }

    void update() {
        auto &s = svc();
        if (stale_) { stale_ = false; refill(); return; }
        uint32_t left = s.timer_ms(), sec = (left + 999) / 1000;
        if (tab_ == 0 && extra_) set_text(extra_, Service::fmt(sec));
        if (tab_ == 2 && big_) {
            std::string t = Service::fmt(sec);
            lv_obj_set_style_text_font(big_, font(t.size() > 7 ? Font::Big : Font::Clock), 0);
            set_text(big_, t);
            uint32_t total = s.timer_set * 1000u;
            lv_bar_set_value(bar_, (int)LV_MIN(1000, (uint64_t)left * 1000 / (total ? total : 1)), LV_ANIM_OFF);
        }
        if (tab_ == 3 && big_) set_text(big_, sw_text(s.sw_ms()));
    }

    int tab_ = 0;
    bool stale_ = false;
    lv_obj_t *header_ = nullptr, *body_ = nullptr, *content_ = nullptr, *big_ = nullptr, *extra_ = nullptr, *bar_ = nullptr;
    Timer tick_;
    Subscription events_, settings_;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);
};
}  // namespace

bool alert_open() { return svc().alert != nullptr; }

void add_clock() {
    apps::add({"clock", "Clock", ICON_CLOCK, 0x3A7BF7, "Tools", "Alarms, timer and stopwatch", [] { return ScreenPtr(new Clock); }});
    svc().start();
}
}  // namespace pos
