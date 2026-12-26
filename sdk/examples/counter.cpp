// Example app: one screen, a stored setting, a timer, a second page and a notification.
// Copy this file to apps/<your-app>/, rename things, declare add_counter() in
// apps/apps.h and call it from apps/register.cpp.
#include "apps.h"
#include "simple.h"

namespace pos {
using namespace ui;

static ScreenPtr history_page() {
    return simple([](SimpleScreen *, lv_obj_t *root) {
        Page p = page(root, "History");
        row(p.body, ICON_HISTORY, "All-time taps", "", std::to_string(settings::get_int("ex_total", 0)));
    });
}

static ScreenPtr counter_screen() {
    auto count = std::make_shared<int>(0);  // lives as long as the screen
    return simple([count](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Counter", ICON_HISTORY, [] { nav::push(history_page()); });
        lv_obj_t *number = label(p.body, std::to_string(*count), Font::Clock);
        lv_obj_t *clock = muted(p.body, clock_text());
        lv_obj_set_width(button(p.body, "Add one", [count, number] {
            set_text(number, std::to_string(++*count));
            settings::set_int("ex_total", settings::get_int("ex_total", 0) + 1);
            if (*count == 10) notifications::push("counter", "Ten taps", "Well done", "success");
        }, Btn::Primary, ICON_PLUS), lv_pct(100));
        s->timer = Timer(1000, [clock] { set_text(clock, clock_text()); });  // stops with the screen
    });
}

void add_counter() { apps::add({"counter", "Counter", ICON_PLUS, 0x2F7D5B, "Tools", "SDK example", counter_screen, true}); }

}  // namespace pos
