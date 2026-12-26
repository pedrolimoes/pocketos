#include "tools.h"

namespace pos {
using namespace ui;

bool landscape() { return lv_display_get_horizontal_resolution(nullptr) > lv_display_get_vertical_resolution(nullptr); }

tm local_time(int64_t t) {
    time_t x = (time_t)t;
    tm *v = localtime(&x);
    return v ? *v : tm{};
}

int64_t day_start(int y, int m, int d) {
    tm v{};
    v.tm_year = y - 1900;
    v.tm_mon = m - 1;
    v.tm_mday = d;
    v.tm_isdst = -1;
    return (int64_t)mktime(&v);
}

std::string time_label(int h, int m) {
    if (settings::get_bool("clock24", true)) return format("%02d:%02d", h, m);
    return format("%d:%02d %s", h % 12 ? h % 12 : 12, m, h < 12 ? "AM" : "PM");
}

lv_obj_t *stepper(lv_obj_t *p, int value, int count, std::function<std::string(int)> text, std::function<void(int)> changed) {
    lv_obj_t *c = column(p, 0);
    lv_obj_set_width(c, 10);
    grow(c);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    auto v = std::make_shared<int>(value);
    lv_obj_t *up = icon_button(c, ICON_CHEVRON_UP, nullptr);
    lv_obj_t *l = label(c, text(value), Font::Big);
    lv_obj_t *down = icon_button(c, ICON_CHEVRON_DOWN, nullptr);
    for (lv_obj_t *b : {up, down}) {
        lv_obj_set_width(b, lv_pct(100));
        int d = b == up ? 1 : count - 1;
        auto step = [=](lv_event_t *) {
            *v = (*v + d) % count;
            set_text(l, text(*v));
            changed(*v);
        };
        on_event(b, LV_EVENT_SHORT_CLICKED, [step](lv_event_t *e) { sound_tap(); step(e); });
        on_event(b, LV_EVENT_LONG_PRESSED_REPEAT, step);
    }
    return c;
}

lv_obj_t *time_picker(lv_obj_t *p, std::shared_ptr<TimeValue> v, Fn changed) {
    lv_obj_t *c = card(p);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_ver(c, 0, 0);
    bool h24 = settings::get_bool("clock24", true);
    stepper(c, v->hour, 24, [h24](int h) { return h24 ? format("%02d", h) : format("%d %s", h % 12 ? h % 12 : 12, h < 12 ? "AM" : "PM"); },
            [v, changed](int h) { v->hour = h; if (changed) changed(); });
    label(c, ":", Font::Big);
    stepper(c, v->minute, 60, [](int m) { return format("%02d", m); }, [v, changed](int m) { v->minute = m; if (changed) changed(); });
    return c;
}

void MinuteWatch::poll(const std::function<void(int64_t)> &due) {
    if (!hal().time_valid()) return;
    int64_t now = (int64_t)time(nullptr) / 60;
    if (now == last_) return;
    if (now < last_ || now - last_ > 5) last_ = now - 1;
    while (last_ < now) due(++last_ * 60);
}

}  // namespace pos
