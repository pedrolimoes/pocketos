#include <cstring>

#include "../simple.h"
#include "wallpaper.h"

namespace pos {
using namespace ui;

ScreenPtr wifi_screen();
ScreenPtr info_screen();
ScreenPtr diagnostics_screen();
ScreenPtr wall_colors_screen();   // background.cpp
ScreenPtr wall_picture_screen();

static const char *signal_text(int rssi) { return rssi > -55 ? "Excellent" : rssi > -67 ? "Good" : rssi > -78 ? "Fair" : "Weak"; }

ScreenPtr wifi_screen() {
    struct State { std::vector<WifiNetwork> nets; bool scanning = false, scanned = false; WifiState last = WifiState::Off; };
    auto st = std::make_shared<State>();
    return simple([st](SimpleScreen *s, lv_obj_t *root) {
        auto scan = [st, s] {
            if (st->scanning) return;
            st->scanning = st->scanned = true;
            auto cb = s->guard([st, s](std::vector<WifiNetwork> n) { st->nets = std::move(n); st->scanning = false; s->refresh(); });
            hal().wifi_scan([cb](std::vector<WifiNetwork> n) { ui_post([cb, n] { cb(n); }); });
        };
        Page p = page(root, "Wi-Fi", ICON_REFRESH_CW, [scan, s] { scan(); s->refresh(); });
        WifiStatus w = hal().wifi();
        st->last = w.state;
        s->timer = Timer(500, [st, s] { if (hal().wifi().state != st->last) s->refresh(); });
        bool on = w.state != WifiState::Off;
        toggle_row(p.body, ICON_WIFI, "Wi-Fi", hal().info().simulated ? "Simulated radio" : "", on, [s](bool v) { settings::set_bool("wifi", v); hal().wifi_enable(v); s->refresh(); });
        if (!on) return;
        if (!st->scanned) scan();
        if (w.state == WifiState::Connected)
            color(row(p.body, ICON_WIFI, w.ssid, format("Connected  %s", w.ip.c_str()), "", [w] {
                confirm(w.ssid, format("Address %s\nRouter %s\nSignal %d dBm (%s)", w.ip.c_str(), w.gateway.c_str(), w.rssi, signal_text(w.rssi)), "Disconnect", Btn::Danger, [] { hal().wifi_disconnect(); });
            }, pal().ok).sub, pal().ok);
        else if (w.state == WifiState::Connecting) { lv_obj_t *l = line(p.body); spinner(l); muted(l, "Connecting to " + w.ssid, Font::Body); }
        else if (w.state == WifiState::Failed) row(p.body, ICON_WIFI_OFF, w.ssid, w.error.empty() ? "Could not connect" : w.error, "", nullptr, pal().danger);
        section(p.body, "Networks");
        if (st->scanning) { lv_obj_t *l = line(p.body); spinner(l); muted(l, "Searching", Font::Body); }
        else if (st->nets.empty()) muted(p.body, "No networks found", Font::Body);
        auto join = [](const std::string &ssid, bool secured) {
            if (!secured) { hal().wifi_connect(ssid, ""); return; }
            InputOptions o;
            o.title = "Password for " + ssid;
            o.password = true;
            o.action = "Join";
            o.max = 63;
            input(o, [ssid](const std::string &pw) { if (pw.size() < 8) toast("Wi-Fi passwords have at least 8 characters", ICON_CIRCLE_ALERT); else hal().wifi_connect(ssid, pw); });
        };
        for (auto &n : st->nets) {
            if (n.ssid == w.ssid && w.state == WifiState::Connected) continue;
            WifiNetwork c = n;
            row(p.body, n.secured ? ICON_LOCK : ICON_WIFI, n.ssid, "", signal_text(n.rssi), [c, join] { join(c.ssid, c.secured); });
        }
        button(p.body, "Join hidden network", [join] {
            InputOptions o;
            o.title = "Network name";
            o.action = "Next";
            o.max = 32;
            input(o, [join](const std::string &ssid) { if (!ssid.empty()) join(ssid, true); });
        }, Btn::Normal, ICON_PLUS);
    });
}

static ScreenPtr display_screen() {
    return simple([](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Display");
        slider_row(p.body, ICON_SUN, "Brightness", 5, 100, settings::get_int("brightness", 80), "%", [](int v, bool rel) { hal().set_backlight(v); if (rel) settings::set_int("brightness", v); });
        static const int kT[] = {15, 30, 60, 120, 300, 0};
        static const std::vector<std::string> kN = {"15 seconds", "30 seconds", "1 minute", "2 minutes", "5 minutes", "Never"};
        int cur = settings::get_int("timeout", 60), sel = 2;
        for (int i = 0; i < 6; i++) if (kT[i] == cur) sel = i;
        row(p.body, ICON_TIMER, "Screen off after", "", kN[sel], [sel, s] { choose("Screen off after", kN, sel, s->guard([s](int i) { settings::set_int("timeout", kT[i]); s->refresh(); })); });
        bool land = settings::get("orientation", "portrait") == "landscape";
        row(p.body, ICON_ROTATE_CW, "Orientation", "", land ? "Landscape" : "Portrait", [land] { choose("Orientation", {"Portrait", "Landscape"}, land, [](int i) { settings::set("orientation", i ? "landscape" : "portrait"); os::apply_display(); }); });
        toggle_row(p.body, ICON_ACTIVITY, "Animations", "Turn off for faster navigation", settings::get_bool("animations", true), [](bool v) { settings::set_bool("animations", v); });
    });
}

// Also a page of the first-time setup.
void theme_and_accent(lv_obj_t *body) {
    section(body, "Theme");
    static const char *ids[] = {"dark", "black", "light"};
    std::string t = settings::get("theme", "dark");
    segments(body, {"Dark", "Black", "Light"}, t == "black" ? 1 : t == "light" ? 2 : 0, [](int i) { settings::set("theme", ids[i]); nav::rebuild(); });
    section(body, "Accent color");
    lv_obj_t *l = line(body, 0);
    lv_obj_set_flex_align(l, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    int acc = settings::get_int("accent", 0);
    for (int i = 0; i < 6; i++) {
        lv_obj_t *o = box(l);
        lv_obj_set_size(o, 32, 32);
        lv_obj_set_ext_click_area(o, 3);
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(o, lv_color_hex(kAccents[i].rgb), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        if (i == acc) { lv_obj_t *c = icon(o, ICON_CHECK, 20); color(c, lv_color_hex(0x1B0F02)); lv_obj_center(c); }
        on_click(o, [i] { settings::set_int("accent", i); nav::rebuild(); });
    }
}

static ScreenPtr look_screen() {
    return simple([](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Appearance");
        theme_and_accent(p.body);
        s->subs.push_back(subscribe(Topic::Settings, [s](const Event &e) { if (e.name.rfind("wall", 0) == 0) s->refresh(); }));
        section(p.body, "Wallpaper");
        static const char *walls[][2] = {{"dusk", "Dusk"}, {"tide", "Tide"}, {"ember", "Ember"}, {"none", "Plain"}, {"colors", "Colors"}, {"picture", "Picture"}};
        std::string cur = wallpaper::current();
        lv_obj_t *w = nullptr;
        for (int n = 0; n < 6; n++) {
            if (n % 3 == 0) w = line(p.body, 8);
            std::string id = walls[n][0];
            lv_obj_t *c = column(w, 4);
            lv_obj_set_width(c, 10);
            grow(c);
            lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_t *f = box(c);
            lv_obj_set_size(f, lv_pct(100), 64);
            lv_obj_set_style_radius(f, 8, 0);
            wallpaper::paint_preview(f, id);
            lv_obj_t *ring = box(f);
            lv_obj_set_size(ring, lv_pct(100), lv_pct(100));
            lv_obj_set_style_radius(ring, 8, 0);
            lv_obj_set_style_border_width(ring, 2, 0);
            lv_obj_set_style_border_color(ring, cur == id ? pal().accent : pal().line, 0);
            label(c, walls[n][1], Font::Small);
            on_click(c, [id, s] {
                if (id != "picture" || wallpaper::has_picture()) settings::set("wallpaper", id);
                if (id == "colors") nav::push(wall_colors_screen());
                else if (id == "picture") nav::push(wall_picture_screen());
                else s->refresh();
            });
        }
    });
}

static ScreenPtr sound_screen() {
    return simple([](SimpleScreen *, lv_obj_t *root) {
        Page p = page(root, "Sound");
        if (hal().info().audio.empty()) { empty_state(p.body, ICON_VOLUME_X, "No speaker output", "This board profile has no audio output."); return; }
        toggle_row(p.body, ICON_VOLUME_2, "Sound", "Alerts, alarms and games", settings::get_bool("sound", true), [](bool v) { settings::set_bool("sound", v); });
        slider_row(p.body, ICON_VOLUME_1, "Volume", 0, 100, settings::get_int("volume", 50), "%", [](int v, bool rel) { if (rel) { settings::set_int("volume", v); hal().set_volume(v); sound_play(880, 80); } });
        toggle_row(p.body, ICON_HAND, "Touch sounds", "", settings::get_bool("tap_sound", false), [](bool v) { settings::set_bool("tap_sound", v); });
    });
}

static ScreenPtr notify_screen() {
    return simple([](SimpleScreen *, lv_obj_t *root) {
        Page p = page(root, "Notifications");
        toggle_row(p.body, ICON_BELL_OFF, "Do not disturb", "Collects silently in the panel", settings::get_bool("dnd", false), [](bool v) { settings::set_bool("dnd", v); });
        section(p.body, "Show alerts from");
        for (const char *id : {"agents", "pc", "clock", "calendar", "devices"}) {
            const AppInfo *a = apps::find(id);
            if (!a) continue;
            std::string key = std::string("notify_") + id;
            toggle_row(p.body, a->glyph, a->name, "", settings::get_bool(key, true), [key](bool v) { settings::set_bool(key, v); });
        }
    });
}

void ask_new_pin(std::function<void()> done) {
    InputOptions o;
    o.title = "New PIN (4 to 8 digits)";
    o.numeric = o.password = true;
    o.max = 8;
    o.action = "Next";
    input(o, [done](const std::string &a) {
        if (a.size() < 4 || a.find('.') != std::string::npos) { toast("Use 4 to 8 digits", ICON_CIRCLE_ALERT); return; }
        InputOptions o2;
        o2.title = "Repeat the PIN";
        o2.numeric = o2.password = true;
        o2.max = 8;
        o2.action = "Save";
        input(o2, [done, a](const std::string &b) {
            if (a != b) { toast("The PINs do not match", ICON_CIRCLE_ALERT); return; }
            uint8_t salt[12];
            hal().random(salt, sizeof salt);
            settings::set("pin_salt", hex_encode(salt, sizeof salt));
            settings::set("pin_hash", make_pin_hash(a));
            done();
        });
    });
}

static ScreenPtr security_screen() {
    return simple([](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Security");
        bool has = !settings::get("pin_hash").empty();
        auto set_pin = [s] { ask_new_pin(s->guard([s] { toast("PIN saved", ICON_LOCK); s->refresh(); })); };
        auto check_then = [s](std::function<void()> next) {
            InputOptions o;
            o.title = "Current PIN";
            o.numeric = o.password = true;
            o.max = 8;
            input(o, s->guard([next](const std::string &v) { if (make_pin_hash(v) == settings::get("pin_hash")) next(); else toast("Wrong PIN", ICON_CIRCLE_ALERT); }));
        };
        row(p.body, ICON_KEY_ROUND, has ? "Change PIN" : "Set a PIN", "Asked when the screen is unlocked", "", [has, set_pin, check_then] { if (has) check_then(set_pin); else set_pin(); });
        if (has) row(p.body, ICON_LOCK_OPEN, "Remove PIN", "", "", [check_then, s] { check_then([s] { settings::set("pin_hash", ""); s->refresh(); }); });
        toggle_row(p.body, ICON_LOCK, "Lock when screen turns off", "", settings::get_bool("lock_on_sleep", true), [](bool v) { settings::set_bool("lock_on_sleep", v); });
        toggle_row(p.body, ICON_POWER, "Lock after start", "", settings::get_bool("lock_on_boot", true), [](bool v) { settings::set_bool("lock_on_boot", v); });
        lv_obj_set_width(muted(p.body, "Pairing keys stay on this device. Remove a computer under Computers, or revoke this device in the companion app if you lose it."), lv_pct(100));
    });
}

struct Zone { const char *name, *tz; };
static const Zone kZones[] = {
    {"UTC", "UTC0"}, {"Lisbon", "WET0WEST,M3.5.0/1,M10.5.0"}, {"London", "GMT0BST,M3.5.0/1,M10.5.0"}, {"Berlin, Paris, Rome", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Athens, Helsinki", "EET-2EEST,M3.5.0/3,M10.5.0/4"}, {"Dubai", "<+04>-4"}, {"India", "IST-5:30"}, {"Singapore, Beijing", "<+08>-8"}, {"Tokyo", "JST-9"},
    {"Sydney", "AEST-10AEDT,M10.1.0,M4.1.0/3"}, {"S\xC3\xA3o Paulo", "<-03>3"}, {"New York", "EST5EDT,M3.2.0,M11.1.0"}, {"Chicago", "CST6CDT,M3.2.0,M11.1.0"},
    {"Denver", "MST7MDT,M3.2.0,M11.1.0"}, {"Los Angeles", "PST8PDT,M3.2.0,M11.1.0"}};

// The clock rows of the settings page and of the first-time setup.
void clock_rows(SimpleScreen *s, lv_obj_t *body) {
    toggle_row(body, ICON_CLOCK, "24-hour clock", "", settings::get_bool("clock24", true), [s](bool v) { settings::set_bool("clock24", v); s->refresh(); });
    if (hal().info().simulated) { row(body, ICON_GLOBE, "Time zone", "The simulator uses the computer's clock"); return; }
    std::string tz = settings::get("tz", "UTC0");
    int sel = 0;
    std::vector<std::string> names;
    for (int i = 0; i < (int)(sizeof kZones / sizeof *kZones); i++) { names.push_back(kZones[i].name); if (tz == kZones[i].tz) sel = i; }
    row(body, ICON_GLOBE, "Time zone", names[sel], "", [names, sel, s] { choose("Time zone", names, sel, s->guard([s](int i) { settings::set("tz", kZones[i].tz); hal().set_timezone(kZones[i].tz); s->refresh(); })); });
    lv_obj_set_width(muted(body, "The clock is set from the internet when Wi-Fi is connected."), lv_pct(100));
}

static ScreenPtr time_screen() {
    return simple([](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Date and time");
        row(p.body, ICON_CLOCK, clock_text(), date_text(true));
        clock_rows(s, p.body);
    });
}

static ScreenPtr storage_screen() {
    return simple([](SimpleScreen *, lv_obj_t *root) {
        Page p = page(root, "Storage");
        auto show = [&](const char *name, const char *glyph, const StorageInfo &i) {
            lv_obj_t *c = card(p.body), *l = line(c, 10);
            icon(l, glyph);
            grow(label(l, name, Font::Medium));
            if (!i.present) { muted(c, "Not inserted"); return; }
            muted(l, fmt_bytes((double)i.used) + " of " + fmt_bytes((double)i.total));
            progress(c, i.total ? (int)(i.used * 100 / i.total) : 0, pal().accent);
        };
        show("Internal", ICON_DATABASE, hal().data());
        show(hal().info().simulated ? "Memory card (simulated)" : "Memory card", ICON_HARD_DRIVE, hal().sd());
        button(p.body, "Browse files", [] { nav::open("files"); }, Btn::Normal, ICON_FOLDER);
    });
}

static ScreenPtr firmware_screen() {
    return simple([](SimpleScreen *, lv_obj_t *root) {
        Page p = page(root, "Firmware");
        row(p.body, ICON_PACKAGE, "PocketOS", std::string("Version ") + kVersion);
        if (hal().update_supported()) {
            row(p.body, ICON_LAYERS, "Running slot", hal().update_slot());
            lv_obj_set_width(muted(p.body, "Updates are written to the second slot over USB. If a new version fails to start, the device returns to the previous one. Wireless updates are not available yet because signed update files are not set up."), lv_pct(100));
        } else lv_obj_set_width(muted(p.body, hal().info().simulated ? "The simulator is updated by rebuilding it." : "This partition layout does not support updates.", Font::Body), lv_pct(100));
    });
}

static ScreenPtr about_screen() {
    return simple([](SimpleScreen *, lv_obj_t *root) {
        Page p = page(root, "About PocketOS");
        lv_obj_t *h = line(p.body, 12);
        lv_obj_set_style_pad_ver(h, 6, 0);
        lv_obj_t *i = lv_image_create(h);
        lv_image_set_src(i, &logo_84);
        lv_obj_set_style_image_recolor(i, pal().accent, 0);
        lv_obj_set_style_image_recolor_opa(i, LV_OPA_COVER, 0);
        lv_obj_t *c = column(h, 2);
        lv_obj_set_width(c, 10);
        grow(c);
        label(c, "PocketOS", Font::Big);
        muted(c, std::string("Version ") + kVersion);
        HwInfo hw = hal().info();
        row(p.body, ICON_CPU, hw.chip, hw.board);
        row(p.body, ICON_SMARTPHONE, "Display", hw.display + "\nTouch: " + hw.touch);
        row(p.body, ICON_KEY_ROUND, "Device ID", hw.device_id.substr(0, 16));
        row(p.body, ICON_FILE_TEXT, "Open source", "LVGL (MIT), Mbed TLS (Apache 2.0), cJSON (MIT), Rubik and JetBrains Mono (OFL), Lucide (ISC)");
    });
}

static void factory_reset() {
    confirm("Erase this device?", "Settings, notes, alarms, Wi-Fi passwords and paired computers will be deleted. This cannot be undone.", "Continue", Btn::Danger, [] {
        confirm("Last check", "Erase everything now and restart?", "Erase", Btn::Danger, [] { hal().kv_erase_all(); hal().reboot(); });
    });
}

void add_settings() {
    apps::add({"settings", "Settings", ICON_SETTINGS, 0x6B7280, "System", "Device options", [] {
        return simple([](SimpleScreen *s, lv_obj_t *root) {
            Page p = page(root, "Settings");
            s->shown = [s, first = true]() mutable { if (!first) s->refresh(); first = false; };  // sub pages change the summaries
            WifiStatus w = hal().wifi();
            auto go = [](ScreenPtr (*f)()) { return [f] { nav::push(f()); }; };
            section(p.body, "Connections");
            row(p.body, ICON_WIFI, "Wi-Fi", "", w.state == WifiState::Connected ? w.ssid : w.state == WifiState::Off ? "Off" : "Not connected", go(wifi_screen), pal().accent);
            row(p.body, ICON_BLUETOOTH, "Bluetooth", "Not available in this version");
            row(p.body, ICON_LAPTOP, "Computers", "", link::active() ? link::active()->name : "None", [] { nav::open("devices"); }, pal().info);
            section(p.body, "Device");
            row(p.body, ICON_SUN, "Display", "", "", go(display_screen), pal().warn);
            row(p.body, ICON_PALETTE, "Appearance", "", "", go(look_screen), pal().accent);
            row(p.body, ICON_VOLUME_2, "Sound", "", "", go(sound_screen), pal().info);
            row(p.body, ICON_BELL, "Notifications", "", "", go(notify_screen), pal().warn);
            row(p.body, ICON_SHIELD, "Security", "", "", go(security_screen), pal().ok);
            row(p.body, ICON_CLOCK, "Date and time", "", "", go(time_screen), pal().info);
            section(p.body, "System");
            row(p.body, ICON_DATABASE, "Storage", "", "", go(storage_screen));
            row(p.body, ICON_PACKAGE, "Firmware", "", kVersion, go(firmware_screen));
            row(p.body, ICON_ACTIVITY, "Diagnostics", "", "", go(diagnostics_screen));
            row(p.body, ICON_INFO, "About", "", "", go(about_screen));
            row(p.body, ICON_SPARKLES, "Set up again", "", "", [] { nav::open("setup"); });
            row(p.body, ICON_TRASH_2, "Factory reset", "", "", factory_reset, pal().danger);
        });
    }});
}

}  // namespace pos
