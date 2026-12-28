// First-time setup: opens by itself on a new device, and from Settings later.
// Every step can be skipped, and shows what is really set.
#include "../simple.h"

namespace pos {
using namespace ui;

ScreenPtr wifi_screen();  // settings.cpp
void theme_and_accent(lv_obj_t *body);
void clock_rows(SimpleScreen *s, lv_obj_t *body);
void ask_new_pin(std::function<void()> done);
ScreenPtr add_computer_screen();  // devices.cpp

namespace {
enum Step { Welcome, Wifi, Clock, Look, Pin, Computer, Ready, kSteps };

class SetupScreen : public SimpleScreen {
public:
    SetupScreen() : SimpleScreen([this](SimpleScreen *, lv_obj_t *root) { draw(root); }) {
        shown = [this, first = true]() mutable { if (!first) refresh(); first = false; };  // back from Wi-Fi or pairing
    }
    bool fullscreen() const override { return true; }
    bool keep_awake() const override { return true; }
    bool on_back() override {
        if (step_ > Welcome) { go(step_ - 1); return true; }
        return settings::get("setup") == "open";  // a new device has nothing to go back to
    }

private:
    void go(int step) {
        step_ = step;
        if (body_) lv_obj_scroll_to_y(body_, 0, LV_ANIM_OFF);
        refresh();
    }
    static void finish() {
        settings::set("setup", "done");
        nav::close_app("setup");
    }
    static bool online() { return hal().wifi().state == WifiState::Connected; }
    static bool has_pin() { return !settings::get("pin_hash").empty(); }

    void heading(const char *glyph, const char *title, const char *text) {
        lv_obj_t *h = line(body_, 10);
        color(icon(h, glyph, 28), pal().accent);
        lv_obj_t *t = label(h, title, Font::Title);
        lv_obj_set_width(t, 10);
        grow(t);
        lv_obj_set_width(muted(body_, text, Font::Body), lv_pct(100));
    }

    void draw(lv_obj_t *root) {
        lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
        lv_obj_t *bar = line(root, 4);
        lv_obj_set_height(bar, 20);
        lv_obj_set_style_pad_hor(bar, kPad, 0);
        for (int i = Wifi; i < Ready; i++) {  // one mark for each step between the first and the last page
            if (step_ == Welcome || step_ == Ready) break;
            lv_obj_t *m = box(bar);
            lv_obj_set_height(m, 4);
            grow(m);
            lv_obj_set_style_radius(m, 2, 0);
            lv_obj_set_style_bg_color(m, i <= step_ ? pal().accent : pal().raised, 0);
            lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
        }
        body_ = column(root, kGap);
        lv_obj_set_height(body_, 10);
        grow(body_);
        lv_obj_set_style_pad_hor(body_, kPad, 0);
        lv_obj_add_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(body_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_scroll_dir(body_, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(body_, LV_SCROLLBAR_MODE_ACTIVE);

        std::string next = "Continue";
        switch (step_) {
            case Welcome: {
                logo("Welcome", "A few quick steps. You can skip any of them and change everything later in Settings.");
                next = "Start";
                break;
            }
            case Wifi: {
                heading(ICON_WIFI, "Wi-Fi", "PocketOS uses it to reach your computer and to set the clock.");
                WifiStatus w = hal().wifi();
                wifi_ = w.state;
                timer = Timer(500, [this] { if (hal().wifi().state != wifi_) refresh(); });
                std::string sub = w.state == WifiState::Connected ? (hal().info().simulated ? "Connected  Simulated radio" : "Connected")
                                : w.state == WifiState::Connecting ? "Connecting" : w.state == WifiState::Failed ? (w.error.empty() ? "Could not connect" : w.error) : "";
                Row r = row(body_, ICON_WIFI, online() || w.state == WifiState::Connecting || w.state == WifiState::Failed ? w.ssid : "Not connected", sub);
                if (r.sub && online()) color(r.sub, pal().ok);
                wide(button(body_, online() ? "Change network" : "Choose network", [] { nav::push(wifi_screen()); }));
                if (!online()) next = "Skip";
                break;
            }
            case Clock:
                heading(ICON_CLOCK, "Clock", "Choose how the time is shown.");
                clock_rows(this, body_);
                break;
            case Look:
                heading(ICON_PALETTE, "Look", "Wallpapers are in Settings, Appearance.");
                theme_and_accent(body_);
                break;
            case Pin:
                heading(ICON_KEY_ROUND, "PIN", "This device can control your computer. A PIN keeps others from using it.");
                if (has_pin()) color(row(body_, ICON_LOCK, "PIN is set", "Change it in Settings, Security", "", nullptr, pal().ok).sub, pal().muted);
                else {
                    wide(button(body_, "Set a PIN", [this] { ask_new_pin(guard([this] { refresh(); })); }));
                    next = "Skip";
                }
                break;
            case Computer: {
                heading(ICON_LAPTOP, "Computer", "Get the companion app for Windows or Mac from this page, then open it:");
                lv_obj_t *c = card(body_);
                lv_obj_set_width(label(c, "github.com/pedrolimoes/pocketos", Font::Small), lv_pct(100));
                subs.push_back(subscribe(Topic::Link, [this](const Event &) { refresh(); }));
                for (auto &pc : link::paired()) {
                    bool active = link::active() == &pc;
                    Row r = row(body_, ICON_MONITOR, pc.name, active ? link::status_text() : "Paired");
                    if (active && link::state() == LinkState::Online) color(r.sub, pal().ok);
                }
                wide(button(body_, link::paired().empty() ? "Add computer" : "Add another", [] { nav::push(add_computer_screen()); }));
                if (link::paired().empty()) next = "Skip";
                break;
            }
            default: {
                logo("All set", "");
                const PairedPc *pc = link::active();
                row(body_, ICON_WIFI, "Wi-Fi", "", online() ? hal().wifi().ssid : "Not connected");
                row(body_, ICON_KEY_ROUND, "PIN", "", has_pin() ? "Set" : "Not set");
                row(body_, ICON_LAPTOP, "Computer", "", pc ? pc->name : "None");
                next = "Start using PocketOS";
            }
        }

        lv_obj_t *foot = line(root, kGap);
        lv_obj_set_style_pad_all(foot, kPad, 0);
        if (step_ == Welcome) grow(button(foot, "Skip setup", [] { finish(); }, Btn::Ghost));
        else if (step_ < Ready) grow(button(foot, "Back", [this] { go(step_ - 1); }, Btn::Ghost));
        grow(button(foot, next, [this] { if (step_ == Ready) finish(); else go(step_ + 1); }, Btn::Primary));
    }
    void logo(const char *title, const std::string &text) {
        lv_obj_set_flex_align(body_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        bool wide = lv_display_get_horizontal_resolution(nullptr) > lv_display_get_vertical_resolution(nullptr);
        if (step_ == Welcome && !wide) {  // the text needs the room in landscape
            lv_obj_set_style_pad_top(body_, 24, 0);
            lv_obj_t *i = lv_image_create(body_);
            lv_image_set_src(i, &logo_84);
            lv_obj_set_style_image_recolor(i, pal().accent, 0);
            lv_obj_set_style_image_recolor_opa(i, LV_OPA_COVER, 0);
        } else if (step_ == Ready) color(icon(body_, ICON_CIRCLE_CHECK, 28), pal().ok);
        label(body_, title, Font::Big);
        if (text.empty()) return;
        lv_obj_t *t = muted(body_, text, Font::Body);
        lv_obj_set_width(t, lv_pct(100));
        lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    }
    static void wide(lv_obj_t *o) { lv_obj_set_width(o, lv_pct(100)); }

    int step_ = Welcome;
    WifiState wifi_ = WifiState::Off;
    lv_obj_t *body_ = nullptr;
};
}  // namespace

void add_setup() {
    AppInfo a{"setup", "Setup", ICON_SPARKLES, 0xFF8A1F, "System", "First-time setup", [] { return ScreenPtr(new SetupScreen); }};
    a.hidden = true;
    apps::add(a);
}

}  // namespace pos
