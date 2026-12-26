#include <algorithm>

#include "tools.h"

namespace pos {
using namespace ui;

namespace {
struct CalEvent { int id = 0, date = 0, minute = -1; std::string title; };  // date yyyymmdd, minute of the day or -1
constexpr int kMaxEvents = 200;

int date_of(int y, int m, int d) { return y * 10000 + m * 100 + d; }

struct Store {
    std::vector<CalEvent> events;  // by date, then time
    MinuteWatch minutes;
    Timer tick;

    void sort() { std::stable_sort(events.begin(), events.end(), [](const CalEvent &a, const CalEvent &b) { return a.date != b.date ? a.date < b.date : a.minute < b.minute; }); }
    void load() {
        std::string raw;
        if (!store::read("calendar.json", raw)) return;
        Json j = Json::parse(raw);
        if (!j.valid()) { log(LogLevel::Error, "calendar", "stored events are damaged"); return; }
        j["events"].each([this](JsonRef e) {
            CalEvent x{(int)e["id"].num(), (int)e["date"].num(), (int)e["min"].num(-1), clean_text(e["title"].str())};
            if (x.id > 0 && x.minute < 1440 && (int)events.size() < kMaxEvents) events.push_back(x);
        });
        sort();
    }
    bool save() {
        Json j, a = Json::array();
        for (auto &x : events) { Json e; e.set("id", x.id).set("date", x.date).set("min", x.minute).set("title", x.title); a.push(std::move(e)); }
        j.set("events", std::move(a));
        bool ok = store::write("calendar.json", j.dump());
        if (!ok) toast("Could not save", ICON_CIRCLE_ALERT);
        return ok;
    }
    CalEvent *find(int id) { for (auto &e : events) if (e.id == id) return &e; return nullptr; }
    void start() {
        load();
        tick = Timer(1000, [this] {
            minutes.poll([this](int64_t t) {
                tm n = local_time(t);
                int date = date_of(n.tm_year + 1900, n.tm_mon + 1, n.tm_mday), min = n.tm_hour * 60 + n.tm_min;
                for (auto &e : events)
                    if (e.date == date && e.minute == min && apps::enabled("calendar")) notifications::push("calendar", e.title, "Now, " + time_label(min / 60, min % 60), "info");
            });
        });
    }
};
Store &cal() { static Store *s = new Store; return *s; }

const char *const kMonths[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};

std::string date_title(int date) {
    tm v = local_time(day_start(date / 10000, date / 100 % 100, date % 100) + 43200);
    char b[32];
    strftime(b, sizeof b, "%a, %b %d", &v);
    return b;
}

// ---- event editor ----
ScreenPtr event_screen(CalEvent e) {
    auto ev = std::make_shared<CalEvent>(std::move(e));
    auto t = std::make_shared<TimeValue>();
    t->hour = ev->minute >= 0 ? ev->minute / 60 : 9;
    t->minute = ev->minute >= 0 ? ev->minute % 60 : 0;
    return simple([ev, t](SimpleScreen *s, lv_obj_t *root) {
        int id = ev->id;
        Page p = page(root, date_title(ev->date), id ? ICON_TRASH_2 : nullptr, [id] {
            confirm("Delete event?", "", "Delete", Btn::Danger, [id] {
                auto &v = cal().events;
                v.erase(std::remove_if(v.begin(), v.end(), [id](const CalEvent &x) { return x.id == id; }), v.end());
                cal().save();
                nav::back();
            });
        });
        lv_obj_set_style_pad_row(p.body, 5, 0);  // everything fits one portrait page
        lv_obj_set_style_pad_bottom(p.body, 2, 0);
        row(p.body, ICON_PENCIL, ev->title, "", "", [s, ev] {
            InputOptions o;
            o.title = "Event title";
            o.value = ev->title;
            o.max = 60;
            input(o, s->guard([s, ev](const std::string &v) { if (v.find_first_not_of(' ') != std::string::npos) ev->title = v; s->refresh(); }));
        });
        toggle_row(p.body, ICON_BELL, "Set a time", ev->minute >= 0 ? "With a reminder" : "All day, no reminder", ev->minute >= 0, [s, ev, t](bool on) {
            ev->minute = on ? t->hour * 60 + t->minute : -1;
            s->refresh();
        });
        if (ev->minute >= 0) time_picker(p.body, t, [ev, t] { ev->minute = t->hour * 60 + t->minute; });
        lv_obj_t *b = button(p.body, id ? "Save changes" : "Add event", [ev] {
            auto &c = cal();
            if (CalEvent *x = c.find(ev->id)) *x = *ev;
            else {
                ev->id = 1;
                for (auto &x : c.events) ev->id = std::max(ev->id, x.id + 1);
                c.events.push_back(*ev);
            }
            c.sort();
            c.save();
            nav::back();
        }, Btn::Primary);
        lv_obj_set_width(b, lv_pct(100));
    });
}

void add_event(int date) {
    if ((int)cal().events.size() >= kMaxEvents) { alert("The calendar is full", format("There is room for %d events. Delete some to add more.", kMaxEvents)); return; }
    InputOptions o;
    o.title = "New event";
    o.placeholder = "Title";
    o.action = "Next";
    o.max = 60;
    input(o, [date](const std::string &t) {
        if (t.find_first_not_of(' ') == std::string::npos) { toast("An event needs a title"); return; }
        CalEvent e;
        e.date = date;
        e.title = t;
        nav::push(event_screen(e));
    });
}

ScreenPtr day_screen(int date) {
    auto stale = std::make_shared<bool>(false);
    return simple([date, stale](SimpleScreen *s, lv_obj_t *root) {
        s->hidden = [stale] { *stale = true; };
        s->shown = [s, stale] { if (*stale) { *stale = false; s->refresh(); } };
        auto add = [date] { add_event(date); };
        Page p = page(root, date_title(date), ICON_PLUS, add);
        bool any = false;
        for (auto &e : cal().events) {
            if (e.date != date) continue;
            any = true;
            int id = e.id;
            row(p.body, e.minute >= 0 ? ICON_BELL : ICON_CALENDAR, e.title, e.minute >= 0 ? time_label(e.minute / 60, e.minute % 60) : "All day", "",
                [id] { if (CalEvent *x = cal().find(id)) nav::push(event_screen(*x)); });
        }
        if (!any) empty_state(p.body, ICON_CALENDAR, "Nothing planned", "", "Add event", add);
    });
}

// ---- month ----
struct Month { int year, month; };

ScreenPtr month_screen() {
    auto m = std::make_shared<Month>();
    auto stale = std::make_shared<bool>(false);
    if (hal().time_valid()) { tm n = local_time((int64_t)time(nullptr)); *m = {n.tm_year + 1900, n.tm_mon + 1}; }
    else *m = {2026, 1};
    return simple([m, stale](SimpleScreen *s, lv_obj_t *root) {
        s->hidden = [stale] { *stale = true; };
        s->shown = [s, stale] { if (*stale) { *stale = false; s->refresh(); } };
        s->subs.push_back(subscribe(Topic::Clock, [s, day = local_time((int64_t)time(nullptr)).tm_mday](const Event &) {
            if (local_time((int64_t)time(nullptr)).tm_mday != day) s->refresh();
        }));
        bool valid = hal().time_valid();
        tm now = local_time((int64_t)time(nullptr));
        int today = valid ? date_of(now.tm_year + 1900, now.tm_mon + 1, now.tm_mday) : 0;
        Page p = page(root, format("%.3s %d", kMonths[m->month - 1], m->year));
        auto move = [s, m](int d) {
            int k = m->year * 12 + m->month - 1 + d;
            if (k < 1971 * 12 || k >= 2100 * 12) return;
            *m = {k / 12, k % 12 + 1};
            s->refresh();
        };
        if (valid && (m->year != now.tm_year + 1900 || m->month != now.tm_mon + 1)) {
            lv_obj_t *b = button(p.header, "Today", [s, m, now] { *m = {now.tm_year + 1900, now.tm_mon + 1}; s->refresh(); }, Btn::Ghost);
            lv_obj_set_style_pad_hor(b, 4, 0);
            lv_obj_set_style_text_font(p.title, font(Font::Medium), 0);  // makes room for the button
            one_line(p.title);
        }
        icon_button(p.header, ICON_CHEVRON_UP, [move] { move(-1); });
        icon_button(p.header, ICON_CHEVRON_DOWN, [move] { move(1); });
        lv_obj_set_style_pad_hor(p.body, 0, 0);
        lv_obj_set_style_pad_bottom(p.body, 0, 0);
        lv_obj_set_style_pad_row(p.body, 2, 0);
        if (!valid) lv_obj_set_style_pad_left(muted(p.body, "Time not set: no reminders"), 10, 0);

        int width = lv_display_get_horizontal_resolution(nullptr), cw = width / 7, left = (width - cw * 7) / 2;
        tm first = local_time(day_start(m->year, m->month, 1) + 43200);
        int skip = (first.tm_wday + 6) % 7;
        int days = (int)((day_start(m->year, m->month + 1, 1) - day_start(m->year, m->month, 1) + 43200) / 86400);
        int weeks = (skip + days + 6) / 7;
        lv_obj_t *head = box(p.body);
        lv_obj_set_size(head, width, 15);
        for (int i = 0; i < 7; i++) {
            static const char *const names[] = {"M", "T", "W", "T", "F", "S", "S"};
            lv_obj_t *l = muted(head, names[i]);
            lv_obj_set_width(l, cw);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_set_x(l, left + i * cw);
        }
        // Fills the page in portrait; landscape scrolls to keep the rows tappable.
        int space = lv_display_get_vertical_resolution(nullptr) - kStatusH - kNavH - kHeaderH - 17 - (valid ? 0 : 17);
        int ch = LV_CLAMP(36, space / weeks, 44);
        lv_obj_t *grid = box(p.body);
        lv_obj_set_size(grid, width, weeks * ch);
        lv_obj_t *here = nullptr;
        for (int d = 1; d <= days; d++) {
            int at = skip + d - 1, date = date_of(m->year, m->month, d);
            lv_obj_t *c = box(grid);
            lv_obj_set_size(c, cw - 2, ch - 2);
            lv_obj_set_pos(c, left + at % 7 * cw + 1, at / 7 * ch + 1);
            lv_obj_set_style_radius(c, 9, 0);
            pressable(c);
            lv_obj_t *l = label(c, std::to_string(d), date == today ? Font::Medium : Font::Body);
            lv_obj_align(l, LV_ALIGN_CENTER, 0, -3);
            if (at % 7 > 4) color(l, pal().muted);
            if (date == today) {
                lv_obj_set_style_bg_color(c, pal().accent, 0);
                lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
                color(l, pal().on_accent);
                here = c;
            }
            int n = 0;
            for (auto &e : cal().events) n += e.date == date;
            if (n) {
                lv_obj_t *dots = line(c, 2);
                lv_obj_set_width(dots, LV_SIZE_CONTENT);
                lv_obj_align(dots, LV_ALIGN_BOTTOM_MID, 0, -4);
                for (int i = 0; i < LV_MIN(n, 3); i++) lv_obj_set_size(dot(dots, date == today ? pal().on_accent : pal().accent), 4, 4);
            }
            on_click(c, [date] { nav::push(day_screen(date)); });
        }
        if (here) { lv_obj_update_layout(root); lv_obj_scroll_to_view(here, LV_ANIM_OFF); }
    });
}
}  // namespace

void add_calendar() {
    apps::add({"calendar", "Calendar", ICON_CALENDAR, 0xE5484D, "Tools", "Month view, events and reminders", month_screen, true});
    cal().start();
}
}  // namespace pos
