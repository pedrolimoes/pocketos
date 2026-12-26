#include <algorithm>
#include <cmath>

#include "../remote_image.h"
#include "../simple.h"
#include "pc_screens.h"

namespace pos {
using namespace ui;

static bool need(const char *cap, const char *what) {
    if (link::has_cap(cap)) return true;
    alert("Not allowed yet", std::string(what) + " is off for this device. Turn it on in the companion app on your computer.");
    return false;
}

bool pc_is_mac() { return link::active() && link::active()->os == "macos"; }

// ---- tiles from a companion list (apps, macros) ----
struct TileItem { std::string id, name, icon, color; };

static ScreenPtr tiles_screen(const char *title, const char *list_method, const char *key, const char *run_method, const char *cap, const char *done_text, const char *empty_text) {
    struct State { bool loaded = false; std::string err; std::vector<TileItem> items; };
    auto st = std::make_shared<State>();
    return simple([=](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, title, ICON_REFRESH_CW, [=] { st->loaded = false; s->refresh(); });
        if (offline_state(p.body)) return;
        if (!link::has_cap(cap)) { empty_state(p.body, ICON_SHIELD, "Not allowed yet", "Turn this on for the device in the companion app."); return; }
        if (!st->loaded) {
            spinner(empty_state(p.body, ICON_LAYOUT_GRID, "Loading", ""), 28);
            link::request(list_method, Json(), s->guard([=](const Reply &r) {
                st->loaded = true;
                st->err = r.ok ? "" : r.msg;
                st->items.clear();
                r.data[key].each([&](JsonRef a) { st->items.push_back({a["id"].str(), clip(clean_text(a["name"].str()), 32), a["icon"].str(), a["color"].str()}); });
                s->refresh();
            }));
            return;
        }
        if (!st->err.empty()) { empty_state(p.body, ICON_CIRCLE_ALERT, "Could not load", st->err); return; }
        if (st->items.empty()) { empty_state(p.body, ICON_LAYOUT_GRID, "Nothing here yet", empty_text); return; }
        lv_obj_t *g = column(p.body, 0);
        lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_style_pad_row(g, 10, 0);
        lv_obj_set_style_pad_column(g, 5, 0);
        for (auto &i : st->items) {
            lv_obj_t *c = box(g);
            lv_obj_set_size(c, 70, 74);
            lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_row(c, 4, 0);
            app_tile(c, icon_by_name(i.icon), parse_color(i.color, pal().raised));
            lv_obj_t *l = label(c, i.name, Font::Small);
            lv_obj_set_width(l, 70);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            one_line(l);
            pressable(c);
            on_click(c, [=] {
                toast(std::string(done_text) + " " + i.name, icon_by_name(i.icon));
                link::request(run_method, std::move(Json().set("id", i.id)), [n = i.name](const Reply &r) { if (!r.ok) alert(n, r.msg); });
            });
        }
    });
}

// ---- windows ----
static ScreenPtr windows_screen() {
    struct Win { std::string id, title, app; bool active; };
    struct State { bool loaded = false; std::string err; std::vector<Win> w; };
    auto st = std::make_shared<State>();
    return simple([=](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Open windows", ICON_REFRESH_CW, [=] { st->loaded = false; s->refresh(); });
        if (offline_state(p.body)) return;
        if (!st->loaded) {
            spinner(empty_state(p.body, ICON_LAYERS, "Loading", ""), 28);
            link::request("pc.windows", Json(), s->guard([=](const Reply &r) {
                st->loaded = true;
                st->err = r.ok ? "" : r.msg;
                st->w.clear();
                r.data["windows"].each([&](JsonRef a) { st->w.push_back({a["id"].str(), clip(clean_text(a["title"].str()), 80), clip(clean_text(a["app"].str()), 30), a["active"].boolean()}); });
                s->refresh();
            }));
            return;
        }
        if (!st->err.empty()) { empty_state(p.body, ICON_CIRCLE_ALERT, "Could not load", st->err); return; }
        if (st->w.empty()) empty_state(p.body, ICON_LAYERS, "No open windows", "");
        for (auto &w : st->w) {
            Row x = row(p.body, ICON_APP_WINDOW, w.title, w.app, w.active ? "Active" : "", [=] {
                link::request("pc.focus", std::move(Json().set("id", w.id)), s->guard([=](const Reply &r) {
                    if (!r.ok) { alert("Could not switch", r.msg); return; }
                    for (auto &x : st->w) x.active = x.id == w.id;
                    s->refresh();
                }));
            });
            if (x.sub) one_line(x.sub);
        }
    });
}

// ---- power ----
static ScreenPtr power_screen() {
    return simple([](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Power");
        auto shown_state = link::state();
        s->subs.push_back(subscribe(Topic::Link, [s, shown_state](const Event &) { if (link::state() != shown_state) s->refresh(); }));
        const PairedPc *pc = link::active();
        if (!pc) { offline_state(p.body); return; }
        auto wake = [] {
            std::string err;
            if (!link::active()) return;
            if (link::wake(*link::active(), err)) alert("Wake signal sent", "The computer only starts when Wake-on-LAN is enabled in its firmware and network adapter.");
            else alert("Could not send wake signal", err);
        };
        if (link::state() != LinkState::Online) {
            offline_state(p.body);
            if (!pc->macs.empty()) row(p.body, ICON_POWER, "Wake computer", "Wake-on-LAN", "", wake);
            return;
        }
        if (!link::has_cap("power.control")) { empty_state(p.body, ICON_SHIELD, "Not allowed yet", "Power control is off for this device. Turn it on in the companion app."); return; }
        static const char *kDry = "Power actions are set to dry run in the companion, so nothing happened on the computer.";
        auto two_step = [](const char *action, const char *title, const char *text, const char *verb) {
            std::string a = action, t = title, x = text, v = verb;
            return [=] {
                link::request("pc.power", std::move(Json().set("action", a)), [=](const Reply &r) {
                    if (!r.ok) { alert(t, r.msg); return; }
                    std::string token = r.data["confirm"].str();
                    uint32_t until = hal().ms() + (uint32_t)r.data["expires_in"].num(15) * 1000;
                    confirm(t, x, v, Btn::Danger, [=] {
                        if ((int32_t)(hal().ms() - until) > 0) { alert(t, "The confirmation expired. Try again."); return; }
                        link::request("pc.power_confirm", std::move(Json().set("confirm", token)), [t](const Reply &r) {
                            if (!r.ok) alert(t, r.msg);
                            else if (r.data["dry_run"].boolean()) alert("Test mode", kDry);
                        });
                    });
                });
            };
        };
        row(p.body, ICON_LOCK, "Lock", "Show the sign-in screen", "", [] {
            link::request("pc.power", std::move(Json().set("action", "lock")), [](const Reply &r) {
                if (!r.ok) alert("Lock", r.msg);
                else if (r.data["dry_run"].boolean()) alert("Test mode", kDry);
                else toast("Locked", ICON_LOCK);
            });
        });
        row(p.body, ICON_MOON, "Sleep", "", "", two_step("sleep", "Put computer to sleep?", "This device loses its connection until the computer wakes up.", "Sleep"));
        row(p.body, ICON_ROTATE_CW, "Restart", "", "", two_step("restart", "Restart computer?", "Unsaved work in open apps can be lost.", "Restart"), pal().warn);
        row(p.body, ICON_POWER, "Shut down", "", "", two_step("shutdown", "Shut down computer?", "Unsaved work in open apps can be lost.", "Shut down"), pal().danger);
        if (!pc->macs.empty()) { section(p.body, "When it is off"); row(p.body, ICON_ZAP, "Send wake signal", "Wake-on-LAN", "", wake); }
    });
}

// ---- clipboard ----
static ScreenPtr clipboard_screen() {
    struct State { bool loaded = false; std::string text, err; };
    auto st = std::make_shared<State>();
    return simple([=](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Clipboard", ICON_REFRESH_CW, [=] { st->loaded = false; s->refresh(); });
        if (offline_state(p.body)) return;
        if (!st->loaded) {
            spinner(p.body, 28);
            link::request("pc.clipboard_get", Json(), s->guard([=](const Reply &r) {
                st->loaded = true;
                st->err = r.ok ? "" : r.msg;
                st->text = clean_text(r.data["text"].str());
                s->refresh();
            }));
            return;
        }
        section(p.body, "On the computer");
        lv_obj_t *c = card(p.body);
        lv_obj_set_width(st->err.empty() ? label(c, st->text.empty() ? "The clipboard has no text." : st->text) : muted(c, st->err, Font::Body), lv_pct(100));
        lv_obj_set_width(button(p.body, "Send text", [=] {
            InputOptions o;
            o.title = "Copy to computer";
            o.multiline = true;
            o.max = 4000;
            o.action = "Copy";
            input(o, s->guard([=](const std::string &t) {
                link::request("pc.clipboard_set", std::move(Json().set("text", t)), s->guard([=](const Reply &r) {
                    if (!r.ok) { alert("Not copied", r.msg); return; }
                    toast("Copied to computer", ICON_CHECK);
                    st->loaded = false;
                    s->refresh();
                }));
            }));
        }, Btn::Primary, ICON_CLIPBOARD), lv_pct(100));
    });
}

// ---- screenshot preview ----
class ScreenshotScreen : public Screen {
public:
    void build(lv_obj_t *root) override {
        Page p = page(root, "Screen", ICON_REFRESH_CW, [this] { if (holder_) load(); });
        holder_ = nullptr;
        if (offline_state(p.body)) return;
        holder_ = box(p.body);
        lv_obj_set_size(holder_, lv_pct(100), 150);
        note_ = muted(p.body, "");
        lv_obj_set_width(note_, lv_pct(100));
        load();
    }

private:
    void load() {
        lv_obj_clean(holder_);
        img_.reset();
        lv_obj_center(spinner(holder_, 28));
        set_text(note_, "Taking a preview");
        std::weak_ptr<int> alive = alive_;
        int w = std::min<int>(lv_display_get_horizontal_resolution(nullptr) - 2 * kPad, 300);
        int id = ++wanted_;
        remote_image("pc.screenshot", std::move(Json().set("w", w).set("h", 200)), [this, alive, id](std::shared_ptr<RemoteImage> i, const std::string &err) {
            if (alive.expired() || id != wanted_ || !holder_) return;
            lv_obj_clean(holder_);
            if (!i) { lv_obj_center(icon(holder_, ICON_CIRCLE_ALERT, 28)); set_text(note_, err); return; }
            img_ = i;
            lv_obj_t *o = lv_image_create(holder_);
            lv_image_set_src(o, &img_->dsc);
            lv_obj_set_height(holder_, img_->dsc.header.h);
            lv_obj_center(o);
            set_text(note_, "Still preview taken at " + clock_text() + ". Refresh to update it.");
        });
    }
    lv_obj_t *holder_ = nullptr, *note_ = nullptr;
    int wanted_ = 0;
    std::shared_ptr<RemoteImage> img_;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);
};

// ---- main page ----
static ScreenPtr pc_screen() {
    struct Vol { bool known = false; int level = 0; bool muted = false; uint32_t sent = 0; };
    auto vol = std::make_shared<Vol>();
    return simple([=](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "PC Connect", ICON_MONITOR, [] { nav::open("devices"); });
        s->subs.push_back(subscribe(Topic::Link, [=](const Event &) { vol->known = false; s->refresh(); }));
        if (offline_state(p.body)) {
            if (link::active() && !link::active()->macs.empty() && link::state() != LinkState::Connecting) row(p.body, ICON_POWER, "Power and wake", "", "", [] { nav::push(power_screen()); });
            return;
        }
        lv_obj_t *h = line(p.body, 8);
        icon(h, pc_is_mac() ? ICON_LAPTOP : ICON_MONITOR, 20);
        lv_obj_t *n = label(h, link::active()->name, Font::Medium);
        lv_obj_set_width(n, 10);
        grow(n);
        one_line(n);
        dot(h, pal().ok);
        muted(h, "Connected");

        if (link::has_cap("media.control")) {
            lv_obj_t *vc = card(p.body), *l = line(vc, 10);
            lv_obj_set_style_pad_ver(vc, 2, 0);
            auto store_reply = s->guard([=](const Reply &r) {
                if (!r.ok) { if (vol->known) alert("Volume", r.msg); return; }
                vol->known = true;
                vol->level = (int)r.data["level"].num();
                vol->muted = r.data["muted"].boolean();
                s->refresh();
            });
            if (!vol->known) {
                icon(l, ICON_VOLUME_2, 20);
                muted(l, "Reading volume", Font::Body);
                link::request("pc.volume", Json(), store_reply);
            } else {
                icon_button(l, vol->muted ? ICON_VOLUME_X : ICON_VOLUME_2, [=] { link::request("pc.volume", std::move(Json().set("muted", !vol->muted)), store_reply); });
                grow(slider(l, 0, 100, vol->level, [=](int x, bool released) {
                    vol->level = x;
                    if (!released && hal().ms() - vol->sent < 80) return;
                    vol->sent = hal().ms();
                    link::request("pc.volume", std::move(Json().set("level", x)));
                }));
            }
        }

        struct T { const char *name, *glyph, *cap, *what; std::function<ScreenPtr()> make; };
        const T tiles[] = {
            {"Apps", ICON_LAYOUT_GRID, "apps.launch", "Launching apps", [] { return tiles_screen("Apps", "pc.apps", "apps", "pc.launch", "apps.launch", "Opening", "Choose apps for this device in the companion app."); }},
            {"Touchpad", ICON_TOUCHPAD, "input.control", "Mouse and keyboard control", touchpad_screen},
            {"Keyboard", ICON_KEYBOARD, "input.control", "Mouse and keyboard control", keyboard_screen},
            {"Windows", ICON_LAYERS, "apps.launch", "Switching apps", windows_screen},
            {"Macros", ICON_ZAP, "macros.run", "Running macros", [] { return tiles_screen("Macros", "pc.macros", "macros", "pc.macro_run", "macros.run", "Running", "Create macros in the companion app."); }},
            {"Screen", ICON_CAMERA, "screen.capture", "Screen preview", []() -> ScreenPtr { return std::make_unique<ScreenshotScreen>(); }},
            {"Clipboard", ICON_CLIPBOARD, "clipboard.sync", "Clipboard access", clipboard_screen},
            {"Power", ICON_POWER, "", "", power_screen},
            {"Media", ICON_MUSIC, "", "", nullptr},
        };
        lv_obj_t *g = column(p.body, 0);
        lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_style_pad_row(g, 6, 0);
        lv_obj_set_style_pad_column(g, 6, 0);
        for (auto &t : tiles) {
            bool on = !*t.cap || link::has_cap(t.cap);
            lv_obj_t *c = box(g);
            lv_obj_set_size(c, 69, 62);
            lv_obj_set_style_bg_color(c, pal().surface, 0);
            lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(c, kRadius, 0);
            lv_obj_t *i = icon(c, t.glyph, 20);
            color(i, on ? pal().accent : pal().muted);
            lv_obj_align(i, LV_ALIGN_TOP_MID, 0, 11);
            lv_obj_t *l = label(c, t.name, Font::Small);
            if (!on) color(l, pal().muted);
            lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -8);
            if (!on) { lv_obj_t *k = icon(c, ICON_LOCK, 16); color(k, pal().muted); lv_obj_align(k, LV_ALIGN_TOP_RIGHT, -3, 3); }
            pressable(c);
            on_click(c, [t] {
                if (*t.cap && !need(t.cap, t.what)) return;
                if (t.make) nav::push(t.make()); else nav::open("media");
            });
        }
    });
}

void add_pc_connect() { apps::add({"pc", "PC Connect", ICON_MONITOR, 0, "Connect", "Control your computers", pc_screen}); }

}  // namespace pos
