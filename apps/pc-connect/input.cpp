// Touchpad and keyboard for the active computer.
#include <algorithm>
#include <cmath>

#include "../simple.h"
#include "pc_screens.h"

namespace pos {
using namespace ui;

static void call(const char *method, Json p, const char *ok_text = nullptr) {
    std::string t = ok_text ? ok_text : "";
    link::request(method, std::move(p), [t](const Reply &r) {
        if (!r.ok) alert("That did not work", r.msg);
        else if (!t.empty()) toast(t, ICON_CHECK);
    });
}

// The protocol takes 512 bytes per call, so longer text goes out in pieces cut at character borders.
static void type_text(const std::string &t) {
    for (size_t i = 0; i < t.size();) {
        size_t n = std::min<size_t>(500, t.size() - i);
        while (i + n < t.size() && n > 1 && ((unsigned char)t[i + n] & 0xC0) == 0x80) n--;
        call("input.text", std::move(Json().set("text", t.substr(i, n))));
        i += n;
    }
}

static void ask_text() {
    InputOptions o;
    o.title = "Type on computer";
    o.action = "Send";
    o.multiline = true;
    o.max = 2000;
    input(o, type_text);
}

class TouchpadScreen : public Screen {
public:
    bool keep_awake() const override { return true; }
    void on_hide() override { release(); }
    void build(lv_obj_t *root) override {
        Page p = page(root, "Touchpad", ICON_KEYBOARD, ask_text);
        if (offline_state(p.body)) return;
        lv_obj_remove_flag(p.body, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *l = line(p.body, 6);
        grow(l);
        pad_ = surface(l);
        grow(pad_);
        lv_obj_t *hint = muted(pad_, "Tap to click\nDouble-tap and hold to drag");
        lv_obj_set_width(hint, 120);
        lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(hint);
        strip_ = surface(l);
        lv_obj_set_width(strip_, 36);
        for (bool top : {true, false}) {
            lv_obj_t *i = icon(strip_, top ? ICON_CHEVRON_UP : ICON_CHEVRON_DOWN, 16);
            color(i, pal().muted);
            lv_obj_align(i, top ? LV_ALIGN_TOP_MID : LV_ALIGN_BOTTOM_MID, 0, top ? 8 : -8);
        }
        lv_obj_t *b = line(p.body, 6);
        for (bool left : {true, false}) {
            lv_obj_t *k = button(b, left ? "Left" : "Right", nullptr);
            lv_obj_set_height(k, 44);
            grow(k);
            pressable(k);
            std::string which = left ? "left" : "right";
            on_event(k, LV_EVENT_PRESSED, [this, which](lv_event_t *) { press(which); });
            for (auto c : {LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST}) on_event(k, c, [this](lv_event_t *) { release(); });
        }
        on_event(pad_, LV_EVENT_PRESSED, [this](lv_event_t *) {
            down_ = hal().ms();
            travel_ = 0;
            if (last_tap_ && hal().ms() - last_tap_ < 280) press("left");
        });
        on_event(pad_, LV_EVENT_PRESSING, [this](lv_event_t *) { move(); });
        for (auto c : {LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST})
            on_event(pad_, c, [this](lv_event_t *) {
                flush();
                last_tap_ = 0;
                if (!held_.empty()) { release(); return; }
                if (travel_ < 8 && hal().ms() - down_ < 260) { send_button("left", "click"); last_tap_ = hal().ms(); }
            });
        on_event(strip_, LV_EVENT_PRESSING, [this](lv_event_t *) {
            lv_point_t v;
            lv_indev_get_vect(lv_indev_active(), &v);
            scroll_ += v.y;
        });
        // Movement goes out at 50 Hz however fast the panel samples.
        timer_ = Timer(20, [this] { flush(); });
    }

private:
    static lv_obj_t *surface(lv_obj_t *p) {
        lv_obj_t *o = box(p);
        lv_obj_set_height(o, lv_pct(100));
        lv_obj_set_style_bg_color(o, pal().surface, 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(o, 1, 0);
        lv_obj_set_style_border_color(o, pal().line, 0);
        lv_obj_set_style_radius(o, kRadius, 0);
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(o, (lv_obj_flag_t)(LV_OBJ_FLAG_GESTURE_BUBBLE | LV_OBJ_FLAG_SCROLL_CHAIN));
        return o;
    }
    static void send_button(const std::string &b, const char *action) {
        link::request("input.button", std::move(Json().set("button", b).set("action", action)), [](const Reply &r) { if (!r.ok) toast(r.msg, ICON_CIRCLE_ALERT); });
    }
    void press(const std::string &b) { release(); held_ = b; send_button(b, "down"); }
    void release() {
        if (held_.empty()) return;
        flush();
        send_button(held_, "up");
        held_.clear();
    }
    void move() {
        lv_point_t v;
        lv_indev_get_vect(lv_indev_active(), &v);
        travel_ += std::abs(v.x) + std::abs(v.y);
        // Slow movement stays precise; fast swipes cross the desktop.
        double len = std::hypot(v.x, v.y), gain = settings::get_int("pad_speed", 15) / 10.0 * (1 + std::min(len / 9.0, 2.2));
        dx_ += v.x * gain;
        dy_ += v.y * gain;
    }
    void flush() {
        int x = std::clamp((int)dx_, -400, 400), y = std::clamp((int)dy_, -400, 400);
        if (x || y) {
            dx_ -= x;
            dy_ -= y;
            link::send_input("input.move", std::move(Json().set("dx", x).set("dy", y)));
        }
        if (std::fabs(scroll_) >= 3) {
            link::send_input("input.scroll", std::move(Json().set("dy", -scroll_ / 14.0)));
            scroll_ = 0;
        }
    }
    lv_obj_t *pad_ = nullptr, *strip_ = nullptr;
    Timer timer_;
    std::string held_;
    double dx_ = 0, dy_ = 0, scroll_ = 0;
    int travel_ = 0;
    uint32_t down_ = 0, last_tap_ = 0;
};

ScreenPtr touchpad_screen() { return std::make_unique<TouchpadScreen>(); }

static void key(const std::string &k, std::vector<std::string> mods = {}) {
    Json m = Json::array();
    for (auto &x : mods) m.push(x);
    call("input.key", std::move(Json().set("key", k).set("mods", std::move(m))));
}

static lv_obj_t *key_grid(lv_obj_t *p) {
    lv_obj_t *g = column(p, 6);
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(g, 6, 0);
    return g;
}
static void key_button(lv_obj_t *g, const char *text, const char *glyph, Fn fn, int w = 69) {
    lv_obj_t *b = button(g, text, std::move(fn), Btn::Normal, glyph);
    lv_obj_set_width(b, w);
    lv_obj_set_style_pad_hor(b, 2, 0);
}

ScreenPtr keyboard_screen() {
    return simple([](SimpleScreen *, lv_obj_t *root) {
        Page p = page(root, "Keyboard");
        if (offline_state(p.body)) return;
        lv_obj_set_width(button(p.body, "Type text", ask_text, Btn::Primary, ICON_KEYBOARD), lv_pct(100));
        lv_obj_t *g = key_grid(p.body);
        key_button(g, "Esc", nullptr, [] { key("esc"); });
        key_button(g, "", ICON_ARROW_UP, [] { key("up"); });
        key_button(g, "", ICON_DELETE, [] { key("backspace"); });
        key_button(g, "", ICON_CHEVRON_LEFT, [] { key("left"); });
        key_button(g, "", ICON_ARROW_DOWN, [] { key("down"); });
        key_button(g, "", ICON_CHEVRON_RIGHT, [] { key("right"); });
        key_button(g, "Tab", nullptr, [] { key("tab"); });
        key_button(g, "Space", nullptr, [] { key("space"); });
        key_button(g, "Enter", nullptr, [] { key("enter"); });
        section(p.body, "Shortcuts");
        g = key_grid(p.body);
        bool mac = pc_is_mac();
        std::string m = mac ? "meta" : "ctrl";
        key_button(g, "Copy", nullptr, [m] { key("c", {m}); });
        key_button(g, "Paste", nullptr, [m] { key("v", {m}); });
        key_button(g, "Cut", nullptr, [m] { key("x", {m}); });
        key_button(g, "Undo", nullptr, [m] { key("z", {m}); });
        key_button(g, "Redo", nullptr, [mac] { if (mac) key("z", {"meta", "shift"}); else key("y", {"ctrl"}); });
        key_button(g, "Save", nullptr, [m] { key("s", {m}); });
        key_button(g, "Find", nullptr, [m] { key("f", {m}); });
        key_button(g, "New tab", nullptr, [m] { key("t", {m}); });
        key_button(g, "Close tab", nullptr, [m] { key("w", {m}); });
        key_button(g, "Next app", nullptr, [mac] { key("tab", {mac ? "meta" : "alt"}); }, 107);
        key_button(g, mac ? "Mission Ctrl" : "Task view", nullptr, [mac] { if (mac) key("up", {"ctrl"}); else key("tab", {"meta"}); }, 107);
        key_button(g, "Desktop", nullptr, [mac] { if (mac) key("f11"); else key("d", {"meta"}); }, 107);
        key_button(g, "Full screen", nullptr, [mac] { if (mac) key("f", {"ctrl", "meta"}); else key("f11"); }, 107);
        section(p.body, "Touchpad");
        slider_row(p.body, ICON_MOUSE_POINTER_2, "Pointer speed", 5, 40, settings::get_int("pad_speed", 15), "", [](int v, bool done) { if (done) settings::set_int("pad_speed", v); });
    });
}

}  // namespace pos
