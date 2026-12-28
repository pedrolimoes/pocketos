// System shell: boot, lock, home, launcher, status bar, quick panel, recents,
// navigation and power handling.
#include <algorithm>
#include <ctime>

#include "kit.h"
#include "mbedtls/sha256.h"
#include "pos/app.h"
#include "pos/link.h"
#include "pos/os.h"
#include "wallpaper.h"

namespace pos {

using namespace ui;

void register_apps();  // apps/register.cpp

// ---- application registry ----
namespace apps {
static std::vector<AppInfo> g_apps;
void add(AppInfo i) { g_apps.push_back(std::move(i)); }
const std::vector<AppInfo> &all() { return g_apps; }
const AppInfo *find(const std::string &id) {
    for (auto &a : g_apps) if (id == a.id) return &a;
    return nullptr;
}
bool enabled(const std::string &id) { return settings::get_bool("app_" + id, true); }
void set_enabled(const std::string &id, bool on) {
    if (!on) nav::close_app(id);
    settings::set_bool("app_" + id, on);
    publish(Topic::Apps);
}
}  // namespace apps

namespace {
struct Live { ScreenPtr screen; lv_obj_t *root = nullptr; };
struct Running { std::string app; std::vector<Live> stack; };

std::vector<Running> g_running;  // most recent first
std::string g_current;
lv_obj_t *g_stage, *g_home, *g_home_pages, *g_dots;
lv_obj_t *g_bar, *g_bar_name, *g_bar_clock, *g_bar_wifi, *g_bar_link, *g_bar_batt, *g_bar_bell;
lv_obj_t *g_handle, *g_panel, *g_lock, *g_lock_clock, *g_lock_date, *g_lock_note;
bool g_started = false, g_asleep = false, g_swallow = false;
uint32_t g_last_activity = 0;
constexpr size_t kMaxSuspended = 3;  // apps kept in memory behind the current one

int hres() { return lv_display_get_horizontal_resolution(nullptr); }
int vres() { return lv_display_get_vertical_resolution(nullptr); }

Running *current() { return g_current.empty() || g_running.empty() ? nullptr : &g_running.front(); }

void slide(lv_obj_t *o, int from, int to, int ms, bool vertical, Fn done = nullptr) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, o);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, settings::get_bool("animations", true) ? ms : 1);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_exec_cb(&a, vertical ? (lv_anim_exec_xcb_t)[](void *v, int32_t y) { lv_obj_set_y((lv_obj_t *)v, y); }
                                     : (lv_anim_exec_xcb_t)[](void *v, int32_t x) { lv_obj_set_style_translate_x((lv_obj_t *)v, x, 0); });
    if (done) {
        lv_anim_set_user_data(&a, new Fn(std::move(done)));
        lv_anim_set_completed_cb(&a, [](lv_anim_t *x) { auto *f = (Fn *)lv_anim_get_user_data(x); (*f)(); });
        lv_anim_set_deleted_cb(&a, [](lv_anim_t *x) { delete (Fn *)lv_anim_get_user_data(x); });
    }
    lv_anim_start(&a);
}

// ---- status bar ----
void update_bar() {
    if (!g_bar) return;
    Screen *s = nav::top();
    bool on_home = g_current.empty();
    bool hide = s && s->fullscreen();
    (hide ? lv_obj_add_flag : lv_obj_remove_flag)(g_bar, LV_OBJ_FLAG_HIDDEN);
    (hide || on_home ? lv_obj_add_flag : lv_obj_remove_flag)(g_handle, LV_OBJ_FLAG_HIDDEN);
    if (g_home) (on_home ? lv_obj_remove_flag : lv_obj_add_flag)(g_home, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_text_color(g_bar, on_home ? lv_color_white() : pal().text, 0);
    set_text(g_bar_clock, clock_text());
    WifiStatus w = hal().wifi();
    set_text(g_bar_wifi, w.state == WifiState::Connected ? ICON_WIFI : ICON_WIFI_OFF);
    lv_obj_set_style_opa(g_bar_wifi, w.state == WifiState::Connected ? LV_OPA_COVER : LV_OPA_50, 0);
    bool online = link::state() == LinkState::Online;
    (link::active() ? lv_obj_remove_flag : lv_obj_add_flag)(g_bar_link, LV_OBJ_FLAG_HIDDEN);
    color(g_bar_link, online ? pal().ok : pal().muted);
    Battery b = hal().battery();
    if (b.present) {
        set_text(g_bar_batt, b.charging ? ICON_BATTERY_CHARGING : b.percent <= 20 ? ICON_BATTERY_LOW : ICON_BATTERY);
        lv_obj_remove_flag(g_bar_batt, LV_OBJ_FLAG_HIDDEN);
    } else lv_obj_add_flag(g_bar_batt, LV_OBJ_FLAG_HIDDEN);
    (notifications::unread() ? lv_obj_remove_flag : lv_obj_add_flag)(g_bar_bell, LV_OBJ_FLAG_HIDDEN);
}

void open_panel();
void open_recents();

void build_bar() {
    if (g_bar) lv_obj_delete(g_bar);
    if (g_handle) lv_obj_delete(g_handle);
    g_bar = line(lv_layer_top(), 4);
    lv_obj_set_size(g_bar, lv_pct(100), kStatusH);
    lv_obj_set_style_pad_hor(g_bar, 10, 0);
    lv_obj_t *name = line(g_bar, 0);
    lv_obj_set_width(name, 10);
    grow(name);
    label(name, "Pocket", Font::Medium);
    g_bar_name = label(name, "OS", Font::Medium);
    color(g_bar_name, pal().accent);
    if (hal().info().simulated) {
        // Battery, Wi-Fi and memory values of the simulator are not hardware readings.
        lv_obj_t *sim = label(name, "SIM", Font::Small);
        lv_obj_set_style_margin_left(sim, 6, 0);
        lv_obj_set_style_opa(sim, LV_OPA_60, 0);
    }
    g_bar_bell = icon(g_bar, ICON_BELL, 16);
    color(g_bar_bell, pal().accent);
    g_bar_link = icon(g_bar, ICON_MONITOR, 16);
    g_bar_wifi = icon(g_bar, ICON_WIFI, 16);
    g_bar_batt = icon(g_bar, ICON_BATTERY, 16);
    g_bar_clock = label(g_bar, "", Font::Medium);
    lv_obj_add_flag(g_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(g_bar, 4);
    static int start_y;
    on_event(g_bar, LV_EVENT_PRESSED, [](lv_event_t *) { lv_point_t p; lv_indev_get_point(lv_indev_active(), &p); start_y = p.y; });
    on_event(g_bar, LV_EVENT_PRESSING, [](lv_event_t *) {
        lv_point_t p;
        lv_indev_get_point(lv_indev_active(), &p);
        if (p.y - start_y > 14 && !g_panel) { open_panel(); lv_indev_wait_release(lv_indev_active()); }
    });
    on_event(g_bar, LV_EVENT_SHORT_CLICKED, [](lv_event_t *) { if (!g_panel) open_panel(); });

    g_handle = box(lv_layer_top());
    lv_obj_set_size(g_handle, lv_pct(100), kNavH);
    lv_obj_align(g_handle, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_ext_click_area(g_handle, 4);
    lv_obj_t *pill = box(g_handle);
    lv_obj_set_size(pill, 56, 4);
    lv_obj_set_style_radius(pill, 2, 0);
    lv_obj_set_style_bg_color(pill, pal().muted, 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_align(pill, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(g_handle, LV_OBJ_FLAG_CLICKABLE);
    on_event(g_handle, LV_EVENT_SHORT_CLICKED, [](lv_event_t *) { nav::home(); });
    on_event(g_handle, LV_EVENT_LONG_PRESSED, [](lv_event_t *) { lv_indev_wait_release(lv_indev_active()); open_recents(); });
    on_event(g_handle, LV_EVENT_PRESSING, [](lv_event_t *) {
        lv_point_t p;
        lv_indev_get_point(lv_indev_active(), &p);
        if (p.y < vres() - 50) { lv_indev_wait_release(lv_indev_active()); nav::home(); }
    });
    update_bar();
}

// ---- home ----
void home_tile(lv_obj_t *grid, const AppInfo &a, int w, int h) {
    lv_obj_t *t = box(grid);
    lv_obj_set_size(t, w, h);
    lv_obj_t *tile = app_tile(t, a.glyph, lv_color_hex(a.color), 52);
    lv_obj_align(tile, LV_ALIGN_TOP_MID, 0, (h - 70) / 2);
    lv_obj_t *l = label(t, a.name, Font::Small);
    color(l, lv_color_white());
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, (h - 70) / 2 + 55);
    on_event(t, LV_EVENT_PRESSED, [tile](lv_event_t *) { lv_obj_set_style_opa(tile, LV_OPA_70, 0); });
    auto up = [tile](lv_event_t *) { lv_obj_set_style_opa(tile, LV_OPA_COVER, 0); };
    on_event(t, LV_EVENT_RELEASED, up);
    on_event(t, LV_EVENT_PRESS_LOST, up);
    std::string id = a.id;
    on_click(t, [id] { nav::open(id); });
}

void update_dots() {
    int page = (lv_obj_get_scroll_x(g_home_pages) + hres() / 2) / hres();
    for (int i = 0; i < (int)lv_obj_get_child_count(g_dots); i++)
        lv_obj_set_style_bg_color(lv_obj_get_child(g_dots, i), i == page ? pal().accent : lv_color_hex(0x8C92A0), 0);
}

void build_home() {
    int scroll = g_home_pages ? lv_obj_get_scroll_x(g_home_pages) : 0;
    if (g_home) lv_obj_delete(g_home);
    g_home = box(g_stage);
    lv_obj_move_to_index(g_home, 0);
    lv_obj_set_size(g_home, lv_pct(100), lv_pct(100));
    if (!g_current.empty()) lv_obj_add_flag(g_home, LV_OBJ_FLAG_HIDDEN);  // an app is in front
    wallpaper::paint(g_home, LV_OPA_40);

    bool wide = hres() > vres();
    int cols = wide ? 4 : 3, rows = wide ? 2 : 3;
    int dots = 18, w = (hres() - 8) / cols, h = (vres() - kStatusH - dots - 4) / rows;
    lv_obj_t *pages = box(g_home);
    g_home_pages = pages;
    lv_obj_set_size(pages, lv_pct(100), vres() - kStatusH - dots);
    lv_obj_align(pages, LV_ALIGN_TOP_LEFT, 0, kStatusH);
    lv_obj_add_flag(pages, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(pages, LV_OBJ_FLAG_SCROLL_ONE);
    lv_obj_set_scroll_dir(pages, LV_DIR_HOR);
    lv_obj_set_scroll_snap_x(pages, LV_SCROLL_SNAP_START);
    lv_obj_set_scrollbar_mode(pages, LV_SCROLLBAR_MODE_OFF);
    lv_obj_t *page = nullptr;
    int n = 0;
    for (auto &a : apps::all()) {
        if (a.hidden || !apps::enabled(a.id)) continue;
        if (n % (cols * rows) == 0) {
            page = box(pages);
            lv_obj_set_size(page, hres(), lv_pct(100));
            lv_obj_set_pos(page, n / (cols * rows) * hres(), 0);
            lv_obj_set_flex_flow(page, LV_FLEX_FLOW_ROW_WRAP);
            lv_obj_set_style_pad_hor(page, 4, 0);
        }
        home_tile(page, a, w, h);
        n++;
    }
    g_dots = line(g_home, 6);
    lv_obj_set_size(g_dots, LV_SIZE_CONTENT, dots);
    lv_obj_align(g_dots, LV_ALIGN_BOTTOM_MID, 0, 0);
    for (int i = 0; i < (n + cols * rows - 1) / (cols * rows); i++) lv_obj_set_size(dot(g_dots, pal().muted), 6, 6);
    lv_obj_update_layout(pages);
    lv_obj_scroll_to_x(pages, scroll / hres() * hres(), LV_ANIM_OFF);
    on_event(pages, LV_EVENT_SCROLL, [](lv_event_t *) { update_dots(); });
    update_dots();
}

// ---- screens ----
void place(Live &l) {
    bool fs = l.screen->fullscreen();
    lv_obj_set_pos(l.root, 0, fs ? 0 : kStatusH);
    lv_obj_set_size(l.root, hres(), fs ? vres() : vres() - kStatusH - kNavH);
}

void build_live(Live &l) {
    l.root = box(g_stage);
    lv_obj_set_style_bg_color(l.root, pal().bg, 0);
    lv_obj_set_style_bg_opa(l.root, LV_OPA_COVER, 0);
    lv_obj_add_flag(l.root, LV_OBJ_FLAG_CLICKABLE);  // nothing falls through to the page below
    place(l);
    l.screen->build(l.root);
}

void destroy(Running &r) {
    while (!r.stack.empty()) {
        lv_obj_t *root = r.stack.back().root;
        // Widgets go first: their delete callbacks may still use the screen.
        if (root) lv_obj_delete(root);
        r.stack.pop_back();
    }
}

void set_visible(Live &l, bool on) { (on ? lv_obj_remove_flag : lv_obj_add_flag)(l.root, LV_OBJ_FLAG_HIDDEN); }

void suspend_current() {
    Running *r = current();
    if (!r) return;
    r->stack.back().screen->on_hide();
    set_visible(r->stack.back(), false);
    g_current.clear();
}

void trim_suspended() {
    size_t keep = g_current.empty() ? kMaxSuspended : kMaxSuspended + 1;
    while (g_running.size() > keep) { destroy(g_running.back()); g_running.pop_back(); }
}

void show_top(bool animate, bool forward) {
    Running *r = current();
    if (r) {
        Live &l = r->stack.back();
        set_visible(l, true);
        lv_obj_move_foreground(l.root);
        if (animate) slide(l.root, forward ? 28 : -28, 0, 130, false);
        l.screen->on_show();
    }
    lv_obj_set_style_bg_color(g_stage, pal().bg, 0);
    update_bar();
}

// ---- quick panel ----
void close_panel() {
    if (!g_panel) return;
    lv_obj_t *p = g_panel;
    g_panel = nullptr;
    slide(p, 0, -vres(), 150, true, [p] { lv_obj_delete_async(p); });
}

void quick_tile(lv_obj_t *p, const char *glyph, const char *name, bool on, Fn fn) {
    lv_obj_t *c = column(p, 3);
    lv_obj_set_width(c, 10);
    grow(c);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *b = box(c);
    lv_obj_set_size(b, lv_pct(100), 40);
    lv_obj_set_style_radius(b, kRadius, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, on ? pal().accent : pal().raised, 0);
    lv_obj_t *i = icon(b, glyph, 20);
    color(i, on ? pal().on_accent : pal().text);
    lv_obj_center(i);
    lv_obj_remove_flag(i, LV_OBJ_FLAG_CLICKABLE);
    muted(c, name);
    on_click(b, std::move(fn));
}

void fill_panel(lv_obj_t *p);
void refresh_panel() {
    if (!g_panel) return;
    lv_obj_clean(g_panel);
    fill_panel(g_panel);
}

std::string ago(int64_t t) {
    int64_t s = (int64_t)time(nullptr) - t;
    if (s < 60) return "now";
    if (s < 3600) return format("%dm", (int)(s / 60));
    if (s < 86400) return format("%dh", (int)(s / 3600));
    return format("%dd", (int)(s / 86400));
}

void fill_panel(lv_obj_t *p) {
    lv_obj_t *h = line(p, 8);
    label(h, clock_text(), Font::Big);
    lv_obj_t *d = muted(h, date_text());
    grow(d);
    Battery b = hal().battery();
    if (b.present) muted(h, format("%d%%%s", b.percent, hal().info().simulated ? " (sim)" : ""));
    icon_button(h, ICON_SETTINGS, [] { close_panel(); nav::open("settings"); });

    lv_obj_t *t = line(p, 8);
    WifiStatus w = hal().wifi();
    quick_tile(t, w.state == WifiState::Off ? ICON_WIFI_OFF : ICON_WIFI, "Wi-Fi", w.state != WifiState::Off, [w] {
        bool on = w.state == WifiState::Off;
        settings::set_bool("wifi", on);
        hal().wifi_enable(on);
        after(200, refresh_panel);
    });
    bool dnd = settings::get_bool("dnd", false);
    quick_tile(t, dnd ? ICON_BELL_OFF : ICON_BELL, "Alerts", !dnd, [dnd] { settings::set_bool("dnd", !dnd); refresh_panel(); });
    if (!hal().info().audio.empty()) {
        bool snd = settings::get_bool("sound", true);
        quick_tile(t, snd ? ICON_VOLUME_2 : ICON_VOLUME_X, "Sound", snd, [snd] { settings::set_bool("sound", !snd); refresh_panel(); });
    }
    quick_tile(t, ICON_ROTATE_CW, "Rotate", false, [] {
        close_panel();
        settings::set("orientation", hres() > vres() ? "portrait" : "landscape");
        os::apply_display();
    });
    quick_tile(t, ICON_LOCK, "Lock", false, [] { close_panel(); os::lock(); });

    lv_obj_t *br = line(p, 12);
    lv_obj_set_style_pad_ver(br, 6, 0);
    lv_obj_set_style_pad_right(br, 8, 0);
    lv_obj_add_flag(br, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    icon(br, ICON_SUN, 20);
    lv_obj_t *s = slider(br, 5, 100, settings::get_int("brightness", 80), [](int v, bool rel) {
        hal().set_backlight(v);
        if (rel) settings::set_int("brightness", v);
    });
    lv_obj_set_width(s, 10);
    grow(s);

    lv_obj_t *nh = line(p, 6);
    grow(label(nh, "Notifications", Font::Medium));
    if (!notifications::all().empty()) {
        lv_obj_t *c = button(nh, "Clear", [] { notifications::clear(); refresh_panel(); }, Btn::Ghost);
        lv_obj_set_height(c, 30);
    }
    lv_obj_t *list = column(p, 6);
    lv_obj_set_height(list, 10);
    grow(list);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    if (notifications::all().empty()) lv_obj_set_style_pad_top(muted(list, "Nothing new", Font::Body), 8, 0);
    for (auto &n : notifications::all()) {
        const AppInfo *a = apps::find(n.app);
        lv_color_t c = n.level == "error" ? pal().danger : n.level == "warning" ? pal().warn : n.level == "success" ? pal().ok : pal().accent;
        Row r = row(list, a ? a->glyph : ICON_BELL, n.title, n.body, ago(n.time), nullptr, c);
        pressable(r.obj);
        int id = n.id;
        std::string app = n.app;
        on_click(r.obj, [id, app] { close_panel(); notifications::dismiss(id); if (apps::find(app)) nav::open(app); });
    }
    notifications::mark_read();
    lv_obj_t *grip = box(p);
    lv_obj_set_size(grip, lv_pct(100), 16);
    lv_obj_t *pill = box(grip);
    lv_obj_set_size(pill, 56, 4);
    lv_obj_set_style_radius(pill, 2, 0);
    lv_obj_set_style_bg_color(pill, pal().muted, 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_center(pill);
    lv_obj_set_ext_click_area(grip, 8);
    lv_obj_add_flag(grip, LV_OBJ_FLAG_CLICKABLE);
    on_event(grip, LV_EVENT_PRESSED, [](lv_event_t *) { lv_indev_wait_release(lv_indev_active()); close_panel(); });
}

void open_panel() {
    if (g_panel || g_lock) return;
    g_panel = column(lv_layer_top(), 8);
    lv_obj_set_size(g_panel, hres(), vres());
    lv_obj_set_style_bg_color(g_panel, pal().bg, 0);
    lv_obj_set_style_bg_opa(g_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(g_panel, pal().text, 0);
    lv_obj_set_style_text_font(g_panel, font(Font::Body), 0);
    lv_obj_set_style_pad_all(g_panel, 10, 0);
    lv_obj_set_style_pad_bottom(g_panel, 0, 0);
    lv_obj_add_flag(g_panel, LV_OBJ_FLAG_CLICKABLE);
    fill_panel(g_panel);
    on_event(g_panel, LV_EVENT_GESTURE, [](lv_event_t *) {
        if (lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_TOP) { lv_indev_wait_release(lv_indev_active()); close_panel(); }
    });
    slide(g_panel, -vres(), 0, 180, true);
}

// ---- recents ----
void open_recents() {
    auto ids = nav::recents();
    if (ids.empty()) { toast("No recent apps"); return; }
    std::vector<std::string> names;
    for (auto &i : ids) names.push_back(apps::find(i)->name);
    names.push_back("Close all");
    choose("Recent apps", names, g_current.empty() ? -1 : 0, [ids](int i) {
        if (i < (int)ids.size()) { nav::open(ids[i]); return; }
        nav::home();
        for (auto &x : ids) nav::close_app(x);
    });
}

// ---- lock ----
std::string pin_hash(const std::string &pin) {
    // Deliberately slow: the hash sits in flash next to its salt.
    std::string s = settings::get("pin_salt") + pin;
    uint8_t h[32];
    mbedtls_sha256((const uint8_t *)s.data(), s.size(), h, 0);
    for (int i = 0; i < 4000; i++) {
        uint8_t b[64];
        std::copy(h, h + 32, b);
        for (int k = 0; k < 32; k++) b[32 + k] = k < (int)pin.size() ? (uint8_t)pin[k] : 0;
        mbedtls_sha256(b, 64, h, 0);
    }
    return hex_encode(h, 32);
}

void unlock_now() {
    lv_obj_t *l = g_lock;
    g_lock = nullptr;
    slide(l, lv_obj_get_y(l), -vres(), 160, true, [l] { lv_obj_delete_async(l); });
    update_bar();
}

void show_pin_pad() {
    static std::string entered;
    static uint32_t blocked_until;
    static bool first = true;
    // Wrong tries are stored, so a restart neither forgets them nor skips the wait.
    auto wait_seconds = [](int failures) { return failures < 5 ? 0 : std::min(30 << std::min(failures - 5, 5), 960); };
    if (first) {
        first = false;
        if (int w = wait_seconds(settings::get_int("pin_fails", 0))) blocked_until = hal().ms() + w * 1000;
    }
    entered.clear();
    lv_obj_t *p = box(g_lock);
    lv_obj_set_size(p, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(p, lv_color_hex(0x0B0D12), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
    bool wide = hres() > vres();
    lv_obj_t *title = label(p, "Enter PIN", Font::Title);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, wide ? 8 : 26);
    lv_obj_t *dots = label(p, " ", Font::Big);
    lv_obj_align(dots, LV_ALIGN_TOP_MID, 0, wide ? 28 : 50);
    lv_obj_t *grid = box(p);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_width(grid, 3 * 58 + 16);
    lv_obj_set_style_pad_gap(grid, 8, 0);
    lv_obj_align(grid, LV_ALIGN_BOTTOM_MID, 0, wide ? -6 : -16);
    auto submit = [title, dots, wait_seconds] {
        if (hal().ms() < blocked_until) {
            set_text(title, format("Wait %d s", (int)((blocked_until - hal().ms()) / 1000) + 1));
            entered.clear();
            set_text(dots, " ");
            return;
        }
        if (pin_hash(entered) == settings::get("pin_hash")) { settings::set_int("pin_fails", 0); entered.clear(); unlock_now(); return; }
        entered.clear();
        set_text(dots, " ");
        int failures = settings::get_int("pin_fails", 0) + 1;
        settings::set_int("pin_fails", failures);
        if (int wait = wait_seconds(failures)) {
            blocked_until = hal().ms() + wait * 1000;
            set_text(title, format("Wrong PIN. Wait %d s", wait));
        } else set_text(title, "Wrong PIN");
    };
    const char *keys[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", ICON_DELETE, "0", ICON_CHECK};
    for (const char *k : keys) {
        std::string key = k;
        lv_obj_t *b = button(grid, k, [key, dots, submit] {
            if (key == ICON_CHECK) { submit(); return; }
            if (key == ICON_DELETE) { if (!entered.empty()) entered.pop_back(); }
            else if (entered.size() < 8) entered += key;
            std::string s;
            for (size_t i = 0; i < entered.size(); i++) s += "\xE2\x80\xA2";
            set_text(dots, s.empty() ? " " : s);
        }, key == ICON_CHECK ? Btn::Primary : Btn::Normal);
        lv_obj_set_size(b, 58, wide ? 36 : 44);
    }
}

void update_lock() {
    if (!g_lock) return;
    set_text(g_lock_clock, clock_text());
    set_text(g_lock_date, date_text());
    int n = notifications::unread();
    set_text(g_lock_note, n ? format("%s %d new notification%s", ICON_BELL, n, n == 1 ? "" : "s") : "");
}

void build_lock() {
    if (g_lock) lv_obj_delete(g_lock);
    g_lock = box(lv_layer_top());
    lv_obj_set_size(g_lock, hres(), vres());
    lv_obj_set_style_text_color(g_lock, lv_color_white(), 0);
    lv_obj_set_style_text_font(g_lock, font(Font::Body), 0);
    wallpaper::paint(g_lock, LV_OPA_0);
    bool wide = hres() > vres();
    g_lock_clock = label(g_lock, "", Font::Clock);
    lv_obj_align(g_lock_clock, LV_ALIGN_TOP_MID, 0, wide ? 24 : 44);
    g_lock_date = label(g_lock, "", Font::Body);
    lv_obj_align(g_lock_date, LV_ALIGN_TOP_MID, 0, wide ? 84 : 106);
    g_lock_note = label(g_lock, "", Font::Small);
    lv_obj_align(g_lock_note, LV_ALIGN_TOP_MID, 0, wide ? 110 : 136);
    lv_obj_align(icon(g_lock, ICON_LOCK, 20), LV_ALIGN_BOTTOM_MID, 0, -36);
    lv_obj_align(label(g_lock, "Swipe up to unlock", Font::Small), LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_add_flag(g_lock, LV_OBJ_FLAG_CLICKABLE);
    static int y0;
    on_event(g_lock, LV_EVENT_PRESSED, [](lv_event_t *) { lv_point_t p; lv_indev_get_point(lv_indev_active(), &p); y0 = p.y; });
    on_event(g_lock, LV_EVENT_PRESSING, [](lv_event_t *) {
        lv_point_t p;
        lv_indev_get_point(lv_indev_active(), &p);
        if (g_lock && settings::get("pin_hash").empty()) lv_obj_set_y(g_lock, LV_MIN(0, p.y - y0));
    });
    auto release = [](lv_event_t *) {
        if (!g_lock) return;
        lv_point_t p;
        lv_indev_get_point(lv_indev_active(), &p);
        if (y0 - p.y > 50) { if (settings::get("pin_hash").empty()) unlock_now(); else show_pin_pad(); }
        else slide(g_lock, lv_obj_get_y(g_lock), 0, 120, true);
    };
    on_event(g_lock, LV_EVENT_RELEASED, release);
    update_lock();
}

// ---- boot ----
void animate(lv_obj_t *o, int from, int to, int ms, int wait, lv_anim_exec_xcb_t fn) {
    fn(o, from);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, o);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, ms);
    lv_anim_set_delay(&a, wait);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&a, fn);
    lv_anim_start(&a);
}

// The ring is decoration, not progress: starting takes no time worth measuring.
void boot_animation() {
    lv_obj_t *b = box(lv_layer_sys());
    lv_obj_set_size(b, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(b, lv_color_hex(0x07080B), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(b, lv_color_white(), 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);  // a tap must not reach the screen behind it
    lv_obj_t *ring = lv_arc_create(b);
    lv_obj_set_size(ring, 132, 132);
    lv_obj_align(ring, LV_ALIGN_CENTER, 0, -30);
    lv_obj_remove_flag(ring, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_style(ring, nullptr, LV_PART_KNOB);
    lv_arc_set_rotation(ring, 270);
    lv_arc_set_bg_angles(ring, 0, 360);
    lv_obj_set_style_arc_width(ring, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_color(ring, lv_color_hex(0x1C2029), LV_PART_MAIN);
    lv_obj_set_style_arc_width(ring, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(ring, pal().accent, LV_PART_INDICATOR);
    lv_obj_t *l = lv_image_create(b);
    lv_image_set_src(l, &logo_84);
    lv_obj_set_style_image_recolor(l, pal().accent, 0);
    lv_obj_set_style_image_recolor_opa(l, LV_OPA_COVER, 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, -30);
    lv_obj_t *n = line(b, 0);
    lv_obj_set_width(n, LV_SIZE_CONTENT);
    label(n, "Pocket", Font::Big);
    color(label(n, "OS", Font::Big), pal().accent);
    lv_obj_align(n, LV_ALIGN_CENTER, 0, 62);
    lv_obj_t *v = label(b, std::string("Version ") + kVersion, Font::Small);
    color(v, lv_color_hex(0x8C92A0));
    lv_obj_align(v, LV_ALIGN_BOTTOM_MID, 0, -12);
    bool moving = settings::get_bool("animations", true);
    if (moving) {
        animate(ring, 0, 360, 1300, 150, [](void *o, int32_t v) { lv_arc_set_angles((lv_obj_t *)o, 0, v); });
        animate(l, 0, 255, 600, 0, [](void *o, int32_t v) { lv_obj_set_style_image_opa((lv_obj_t *)o, (lv_opa_t)v, 0); });
        animate(n, 0, 255, 450, 500, [](void *o, int32_t v) {
            lv_obj_set_style_text_opa((lv_obj_t *)o, (lv_opa_t)v, 0);
            lv_obj_set_style_translate_y((lv_obj_t *)o, (255 - v) / 16, 0);
        });
    } else lv_arc_set_angles(ring, 0, 360);
    after(moving ? 1900 : 900, [b] { slide(b, 0, -vres(), 240, true, [b] { lv_obj_delete_async(b); }); });
}

// Shown instead of the home screen after three starts in a row that never
// reached the "healthy" mark ten seconds after boot.
void recovery() {
    lv_obj_t *r = column(lv_layer_sys(), 8);
    lv_obj_set_size(r, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(r, pal().bg, 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(r, pal().text, 0);
    lv_obj_set_style_pad_all(r, 14, 0);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    label(r, "Recovery", Font::Big);
    lv_obj_set_width(muted(r, "PocketOS restarted several times in a row. Your data is still here.", Font::Body), lv_pct(100));
    auto wide = [](lv_obj_t *b) { lv_obj_set_width(b, lv_pct(100)); };
    wide(button(r, "Start normally", [r] { lv_obj_delete(r); }, Btn::Primary));
    wide(button(r, "Reset settings", [] {
        // The PIN stays: the pairings do too, and a reset must not unlock them.
        std::map<std::string, std::string> keep;
        for (const char *k : {"pin_hash", "pin_salt", "pin_fails"}) keep[k] = settings::get(k);
        hal().kv_erase("system", "settings");
        Json j;
        for (auto &kv : keep) if (!kv.second.empty()) j.set(kv.first.c_str(), kv.second);
        if (!keep["pin_hash"].empty()) hal().kv_set("system", "settings", j.dump());
        hal().reboot();
    }));
    static bool sure;
    sure = false;
    wide(button(r, "Erase everything", [r] {
        if (!sure) { sure = true; muted(r, "Tap again to erase all data."); return; }
        hal().kv_erase_all();
        hal().reboot();
    }, Btn::Danger));
}

void on_notification(const Event &e) {
    update_bar();
    update_lock();
    if (e.name != "new" || notifications::all().empty() || settings::get_bool("dnd", false)) return;
    const Notification &n = notifications::all().front();
    if (!settings::get_bool("notify_" + n.app, true)) return;
    const AppInfo *a = apps::find(n.app);
    // The open app already shows its own news; a toast would only cover its buttons.
    if (!g_panel && n.app != g_current) toast(n.title, a ? a->glyph : ICON_BELL);
    sound_play(n.level == "error" ? 330 : 880, 90);
}

void housekeeping() {
    static int last_min = -1;
    time_t t = time(nullptr);
    int m = (int)(t / 60);
    if (m != last_min) { last_min = m; publish(Topic::Clock); update_lock(); }
    update_bar();
    int timeout = settings::get_int("timeout", 60);
    Screen *s = nav::top();
    if (!g_asleep && timeout > 0 && !(s && s->keep_awake()) && hal().ms() - g_last_activity > (uint32_t)timeout * 1000) {
        g_asleep = true;
        if (settings::get_bool("lock_on_sleep", true)) os::lock();
        hal().set_backlight(0);
    }
}
}  // namespace

// ---- navigation ----
namespace nav {
void open(const std::string &id) {
    const AppInfo *a = apps::find(id);
    if (!a) return;
    if (g_current == id) return;
    suspend_current();
    size_t i = 0;
    while (i < g_running.size() && g_running[i].app != id) i++;
    bool fresh = i == g_running.size();
    if (fresh) {
        g_running.insert(g_running.begin(), Running{id, {}});
        g_running.front().stack.push_back({a->create(), nullptr});
    } else {
        std::rotate(g_running.begin(), g_running.begin() + i, g_running.begin() + i + 1);
    }
    g_current = id;
    if (fresh) build_live(g_running.front().stack.back());
    trim_suspended();
    show_top(true, true);
}

void push(ScreenPtr s) {
    Running *r = current();
    if (!r) return;
    r->stack.back().screen->on_hide();
    set_visible(r->stack.back(), false);
    r->stack.push_back({std::move(s), nullptr});
    build_live(r->stack.back());
    show_top(true, true);
}

void back() {
    if (ask_unsaved() || close_overlay()) return;
    if (g_panel) { close_panel(); return; }
    Running *r = current();
    if (!r || r->stack.back().screen->on_back()) return;
    r->stack.back().screen->on_hide();
    if (r->stack.size() == 1) {
        std::string id = g_current;
        g_current.clear();
        close_app(id);
        update_bar();
        return;
    }
    // Freed on the next pass: back() usually runs inside a widget of this page.
    // The screen goes with its widgets, so a rebuild it posted in this pass finds it gone.
    auto dead = std::make_shared<Live>(std::move(r->stack.back()));
    r->stack.pop_back();
    lv_obj_add_flag(dead->root, LV_OBJ_FLAG_HIDDEN);
    ui_post([dead] { lv_obj_delete(dead->root); dead->screen.reset(); });
    show_top(true, false);
}

void home() {
    if (ask_unsaved(home)) return;
    while (overlay_open()) close_overlay();
    close_panel();
    suspend_current();
    trim_suspended();
    update_bar();
}

void close_app(const std::string &id) {
    if (g_current == id) suspend_current();
    for (size_t i = 0; i < g_running.size(); i++) {
        if (g_running[i].app != id) continue;
        auto dead = std::make_shared<Running>(std::move(g_running[i]));
        g_running.erase(g_running.begin() + i);
        for (auto &l : dead->stack) lv_obj_add_flag(l.root, LV_OBJ_FLAG_HIDDEN);
        ui_post([dead] { destroy(*dead); });
        break;
    }
}

std::string current_app() { return g_current; }
std::vector<std::string> recents() {
    std::vector<std::string> v;
    for (auto &r : g_running) v.push_back(r.app);
    return v;
}
Screen *top() { Running *r = current(); return r ? r->stack.back().screen.get() : nullptr; }

void rebuild() {
    ui_post([] {
        load_theme();
        while (overlay_open()) close_overlay();
        if (g_panel) { lv_obj_delete(g_panel); g_panel = nullptr; }
        lv_obj_set_style_text_color(lv_screen_active(), pal().text, 0);
        lv_obj_set_style_bg_color(lv_screen_active(), pal().bg, 0);
        lv_obj_set_size(g_stage, hres(), vres());
        build_home();
        for (auto &r : g_running)
            for (auto &l : r.stack) { lv_obj_delete(l.root); build_live(l); set_visible(l, false); }
        build_bar();
        if (g_lock) build_lock();
        show_top(false, true);
        publish(Topic::Theme);
    });
}
}  // namespace nav

Page page(lv_obj_t *root, const std::string &title, const char *ag, std::function<void()> action) {
    Page p{};
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    p.header = line(root, 2);
    lv_obj_set_size(p.header, lv_pct(100), kHeaderH);
    lv_obj_set_style_pad_hor(p.header, 4, 0);
    icon_button(p.header, ICON_CHEVRON_LEFT, [] { nav::back(); });
    p.title = label(p.header, title, Font::Title);
    lv_obj_set_width(p.title, 10);
    grow(p.title);
    one_line(p.title);
    if (ag) icon_button(p.header, ag, std::move(action));
    p.body = column(root, kGap);
    lv_obj_set_height(p.body, 10);
    grow(p.body);
    lv_obj_set_style_pad_hor(p.body, kPad, 0);
    lv_obj_set_style_pad_bottom(p.body, kGap, 0);
    lv_obj_add_flag(p.body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p.body, LV_OBJ_FLAG_CLICKABLE);  // so a drag that starts between two rows scrolls too
    lv_obj_set_scroll_dir(p.body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p.body, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_style_bg_color(p.body, pal().muted, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(p.body, LV_OPA_60, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(p.body, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(p.body, 2, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(p.body, 3, LV_PART_SCROLLBAR);
    return p;
}

// ---- system ----
namespace os {
void apply_display() {
    bool land = settings::get("orientation", "portrait") == "landscape";
    bool changed = land != (hres() > vres());
    hal().set_landscape(land);
    if (changed && g_started) nav::rebuild();
    if (!g_asleep) hal().set_backlight(settings::get_int("brightness", 80));
}

void user_activity() {
    g_last_activity = hal().ms();
    if (g_asleep) {
        g_asleep = false;
        hal().set_backlight(settings::get_int("brightness", 80));
        if (lv_indev_t *i = lv_indev_active()) lv_indev_wait_release(i);  // the waking touch does nothing else
    }
}
bool asleep() { return g_asleep; }
void lock() { if (!g_lock) build_lock(); update_bar(); }

// A new device has neither settings nor computers. Until the setup is finished it comes back at every start.
static bool needs_setup() {
    std::string raw;
    if (settings::get("setup") == "open") return true;
    if (hal().kv_get("system", "settings", raw) || hal().kv_get("pair", "pcs", raw)) return false;
    settings::set("setup", "open");
    return true;
}

void start(bool boot, bool offer_setup) {
    settings::load();
    bool setup = offer_setup && needs_setup();
    hal().set_timezone(settings::get("tz", "UTC0"));
    hal().set_volume(settings::get_int("volume", 50));
    load_theme();
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, pal().bg, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(scr, pal().text, 0);
    lv_obj_set_style_text_font(scr, font(Font::Body), 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_text_color(lv_layer_top(), pal().text, 0);
    apply_display();
    g_stage = box(scr);
    lv_obj_set_size(g_stage, hres(), vres());
    register_apps();
    build_home();
    build_bar();
    if (setup) nav::open("setup");
    else if (settings::get_bool("lock_on_boot", true)) lock();
    if (boot) boot_animation();
    g_started = true;
    g_last_activity = hal().ms();

    static std::vector<Subscription> subs;
    subs.push_back(subscribe(Topic::Notifications, on_notification));
    subs.push_back(subscribe(Topic::Apps, [](const Event &) { build_home(); }));
    subs.push_back(subscribe(Topic::Link, [](const Event &) { update_bar(); }));
    subs.push_back(subscribe(Topic::Settings, [](const Event &e) { if (e.name.rfind("wall", 0) == 0 && e.name != "wall_saved") ui_post(build_home); }));
    subs.push_back(subscribe(Topic::LinkEvent, [](const Event &e) {
        if (e.name == "notify") notifications::push("pc", e.data["title"].str("Computer"), e.data["body"].str(), e.data["level"].str("info"));
    }));
    static Timer tick1s(1000, housekeeping);

    std::string fails;
    hal().kv_get("system", "boots", fails);
    int n = atoi(fails.c_str()) + 1;
    hal().kv_set("system", "boots", std::to_string(n));
    after(10000, [] { hal().kv_set("system", "boots", "0"); hal().confirm_boot(); });
    if (n > 3) recovery();

    if (settings::get_bool("wifi", true)) hal().wifi_enable(true);
    link::start();
    log(LogLevel::Info, "os", "PocketOS %s started", kVersion);
}

void tick() {
    ui_drain();
    lv_timer_handler();
}
}  // namespace os

std::string make_pin_hash(const std::string &pin) { return pin_hash(pin); }

}  // namespace pos
