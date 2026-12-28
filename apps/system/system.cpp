// System information, diagnostics, Wi-Fi tools, app list and App Center.
#include <algorithm>
#include <cstring>

#include "../simple.h"

namespace pos {
using namespace ui;

ScreenPtr wifi_screen();

static ScreenPtr log_screen() {
    return simple([](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "System log", ICON_REFRESH_CW, [s] { s->refresh(); });
        auto lines = log_snapshot();
        lv_obj_set_style_pad_row(p.body, 3, 0);
        size_t from = lines.size() > 60 ? lines.size() - 60 : 0;
        for (size_t i = lines.size(); i-- > from;) {
            auto &l = lines[i];
            lv_obj_t *t = label(p.body, format("%u.%01u %s: ", (unsigned)(l.ms / 1000), (unsigned)(l.ms % 1000 / 100), l.tag.c_str()) + clean_text(l.text), Font::Mono);
            lv_obj_set_width(t, lv_pct(100));
            color(t, l.level == LogLevel::Error ? pal().danger : l.level == LogLevel::Warn ? pal().warn : pal().text);
        }
    });
}

class ColorTest : public Screen {
public:
    void build(lv_obj_t *root) override {
        i_ = 0;
        paint(root);
        lv_obj_t *l = label(root, "Tap for the next color");
        color(l, lv_color_hex(0x808080));
        lv_obj_center(l);
        on_click(root, [this, root, l] { lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN); if (++i_ >= 5) nav::back(); else paint(root); });
    }
    bool fullscreen() const override { return true; }
    bool keep_awake() const override { return true; }

private:
    void paint(lv_obj_t *r) { static const uint32_t c[] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF, 0x000000}; lv_obj_set_style_bg_color(r, lv_color_hex(c[i_]), 0); }
    int i_ = 0;
};

// Passes when the finger has covered every cell of the panel.
class TouchTest : public Screen {
public:
    void build(lv_obj_t *root) override {
        left_ = 0;
        lv_obj_update_layout(root);
        int w = lv_obj_get_width(root), h = lv_obj_get_height(root), nx = w / 40, ny = h / 40;
        for (int y = 0; y < ny; y++) for (int x = 0; x < nx; x++) {
            lv_obj_t *c = box(root);
            lv_obj_set_pos(c, x * w / nx, y * h / ny);
            lv_obj_set_size(c, w / nx - 2, h / ny - 2);
            lv_obj_set_style_bg_color(c, pal().raised, 0);
            lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
            left_++;
        }
        on_event(root, LV_EVENT_PRESSING, [this, root](lv_event_t *) {
            lv_point_t p;
            lv_indev_get_point(lv_indev_active(), &p);
            for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
                lv_obj_t *c = lv_obj_get_child(root, i);
                lv_area_t a;
                lv_obj_get_coords(c, &a);
                if (p.x < a.x1 || p.x > a.x2 || p.y < a.y1 || p.y > a.y2 || lv_obj_has_state(c, LV_STATE_CHECKED)) continue;
                lv_obj_add_state(c, LV_STATE_CHECKED);
                lv_obj_set_style_bg_color(c, pal().accent, 0);
                if (--left_ == 0) { toast("Touch panel works everywhere", ICON_CIRCLE_CHECK); nav::back(); }
            }
        });
        toast("Paint the whole screen. Escape: wait 20 s");
        exit_ = Timer(20000, [] { nav::back(); });
    }
    bool fullscreen() const override { return true; }
    bool keep_awake() const override { return true; }

private:
    int left_ = 0;
    Timer exit_;
};

ScreenPtr diagnostics_screen() {
    struct Check { std::string name, result; int ok; };  // ok: 1 pass, 0 fail, -1 not applicable
    auto results = std::make_shared<std::vector<Check>>();
    return simple([results](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Diagnostics");
        button(p.body, "Run checks", [results, s] {
            results->clear();
            std::string probe = format("probe %u", (unsigned)hal().ms()), back;
            bool ok = store::write("diag.tmp", probe) && store::read("diag.tmp", back) && back == probe;
            store::remove("diag.tmp");
            results->push_back({"Internal storage", ok ? "Write and read back passed" : "Write or read failed", ok});
            ok = hal().kv_set("diag", "probe", probe) && hal().kv_get("diag", "probe", back) && back == probe;
            hal().kv_erase("diag", "probe");
            results->push_back({"Settings store", ok ? "Write and read back passed" : "Write or read failed", ok});
            uint8_t a[16], b[16];
            hal().random(a, 16);
            hal().random(b, 16);
            ok = memcmp(a, b, 16) != 0;
            results->push_back({"Random generator", ok ? "Values differ" : "Repeated values", ok});
            StorageInfo sd = hal().sd();
            results->push_back({"Memory card", sd.present ? fmt_bytes((double)sd.total) : "Not inserted", sd.present ? 1 : -1});
            WifiStatus w = hal().wifi();
            results->push_back({"Wi-Fi", w.state == WifiState::Connected ? format("%s, %d dBm", w.ssid.c_str(), w.rssi) : "Not connected", w.state == WifiState::Connected ? 1 : -1});
            results->push_back({"Computer link", link::status_text(), link::state() == LinkState::Online ? 1 : -1});
            s->refresh();
        }, Btn::Primary, ICON_ACTIVITY);
        if (hal().info().simulated) lv_obj_set_width(muted(p.body, "Results describe the simulator, not the physical board."), lv_pct(100));
        for (auto &c : *results) row(p.body, c.ok == 1 ? ICON_CIRCLE_CHECK : c.ok == 0 ? ICON_CIRCLE_X : ICON_CIRCLE, c.name, c.result, "", nullptr, c.ok == 1 ? pal().ok : c.ok == 0 ? pal().danger : pal().muted);
        section(p.body, "Manual tests");
        row(p.body, ICON_PALETTE, "Display colors", "", "", [] { nav::push(std::make_unique<ColorTest>()); });
        row(p.body, ICON_HAND, "Touch panel", "", "", [] { nav::push(std::make_unique<TouchTest>()); });
        if (!hal().info().audio.empty()) row(p.body, ICON_VOLUME_2, "Speaker", "Plays three tones", "", [] { hal().tone(440, 150); after(200, [] { hal().tone(660, 150); }); after(400, [] { hal().tone(880, 150); }); });
        row(p.body, ICON_SCROLL_TEXT, "System log", "", "", [] { nav::push(log_screen()); });
    });
}

ScreenPtr info_screen() {
    struct Labels { lv_obj_t *up, *heap, *psram, *min; };
    auto l = std::make_shared<Labels>();
    return simple([l](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "System info");
        HwInfo h = hal().info();
        row(p.body, ICON_CPU, h.chip, h.board + (h.simulated ? "" : h.board_verified ? "" : "\nBoard profile not verified on hardware yet"));
        l->up = row(p.body, ICON_CLOCK, "Running for", " ").sub;
        MemInfo m = hal().memory();
        if (m.heap_total) {
            l->heap = row(p.body, ICON_MEMORY_STICK, "Internal memory", " ").sub;
            l->min = row(p.body, ICON_GAUGE, "Lowest free memory", " ").sub;
            l->psram = m.psram_total ? row(p.body, ICON_MEMORY_STICK, "PSRAM", " ").sub : nullptr;
        } else { row(p.body, ICON_MEMORY_STICK, "Memory", "Not measured in the simulator"); l->heap = nullptr; }
        row(p.body, ICON_DATABASE, "Flash", h.flash_bytes ? fmt_bytes(h.flash_bytes) : "Not present in the simulator");
        Battery b = hal().battery();
        row(p.body, ICON_BATTERY, "Battery", !b.present ? "Not detected" : format("%d%%, %.2f V%s", b.percent, b.volts, h.simulated ? " (simulated)" : " (estimated from voltage)"));
        row(p.body, ICON_SMARTPHONE, "Display", h.display);
        row(p.body, ICON_VOLUME_2, "Audio", h.audio.empty() ? "None" : h.audio);
        row(p.body, ICON_ACTIVITY, "Diagnostics", "", "", [] { nav::push(diagnostics_screen()); });
        auto update = [l] {
            set_text(l->up, fmt_duration(hal().ms() / 1000));
            if (!l->heap) return;
            MemInfo m = hal().memory();
            set_text(l->heap, fmt_bytes(m.heap_free) + " free of " + fmt_bytes(m.heap_total));
            set_text(l->min, fmt_bytes(m.heap_min_free) + ", largest block " + fmt_bytes(m.heap_largest));
            if (l->psram) set_text(l->psram, fmt_bytes(m.psram_free) + " free of " + fmt_bytes(m.psram_total));
        };
        update();
        s->timer = Timer(1000, update);
    });
}

void add_system_info() { apps::add({"sysinfo", "System", ICON_CPU, 0x0E9F8E, "System", "Hardware and memory", info_screen}); }

void add_wifi_tools() {
    apps::add({"wifitools", "Wi-Fi tools", ICON_RADAR, 0x0EA5C6, "Tools", "Signal, addresses and nearby networks", [] {
        struct State { std::vector<float> hist; std::vector<WifiNetwork> nets; bool scanning = false; Spark spark; lv_obj_t *sig = nullptr; };
        auto st = std::make_shared<State>();
        return simple([st](SimpleScreen *s, lv_obj_t *root) {
            Page p = page(root, "Wi-Fi tools", ICON_SETTINGS, [] { nav::push(wifi_screen()); });
            if (hal().info().simulated) lv_obj_set_width(muted(p.body, "Simulated radio. Values are not measurements."), lv_pct(100));
            WifiStatus w = hal().wifi();
            if (w.state != WifiState::Connected) empty_state(p.body, ICON_WIFI_OFF, "Not connected", "Connect to a network to see its signal.", "Wi-Fi settings", [] { nav::push(wifi_screen()); });
            else {
                lv_obj_t *c = card(p.body), *l = line(c);
                lv_obj_t *n = label(l, w.ssid, Font::Medium);
                lv_obj_set_width(n, 10);
                grow(n);
                one_line(n);
                st->sig = label(l, "", Font::Medium);
                st->spark.build(c, 56, pal().accent, true);
                row(p.body, ICON_NETWORK, "Address", w.ip);
                row(p.body, ICON_NETWORK, "Router", w.gateway);
                row(p.body, ICON_CPU, "MAC address", w.mac);
                row(p.body, ICON_RADAR, "Channel", std::to_string(w.channel));
                auto upd = [st] {
                    int r = hal().wifi().rssi;
                    st->hist.push_back((float)(r + 100));
                    if (st->hist.size() > 60) st->hist.erase(st->hist.begin());
                    st->spark.set(st->hist, 70);
                    set_text(st->sig, format("%d dBm", r));
                };
                upd();
                s->timer = Timer(1000, upd);
            }
            section(p.body, "Nearby networks");
            button(p.body, st->scanning ? "Scanning" : "Scan", [st, s] {
                if (st->scanning) return;
                st->scanning = true;
                auto cb = s->guard([st, s](std::vector<WifiNetwork> n) { st->nets = std::move(n); st->scanning = false; s->refresh(); });
                hal().wifi_scan([cb](std::vector<WifiNetwork> n) { ui_post([cb, n] { cb(n); }); });
                s->refresh();
            }, Btn::Normal, ICON_RADAR);
            for (auto &n : st->nets) row(p.body, n.secured ? ICON_LOCK : ICON_WIFI, n.ssid, "", format("%d dBm", n.rssi));
        });
    }});
}

void add_app_list() {
    apps::add({"apps", "Apps", ICON_LAYOUT_GRID, 0x5B5BD6, "System", "Every installed app", [] {
        return simple([](SimpleScreen *s, lv_obj_t *root) {
            Page p = page(root, "Apps");
            s->subs.push_back(subscribe(Topic::Apps, [s](const Event &) { s->refresh(); }));
            for (const char *cat : {"Connect", "Play", "Tools", "System"}) {
                section(p.body, cat);
                for (auto &a : apps::all()) {
                    if (a.hidden || strcmp(a.category, cat) || !apps::enabled(a.id) || !strcmp(a.id, "apps")) continue;
                    lv_obj_t *r = line(p.body, 10);
                    lv_obj_set_height(r, 44);
                    lv_obj_set_style_radius(r, kRadius, 0);
                    lv_obj_set_style_pad_hor(r, 6, 0);
                    lv_obj_set_style_bg_color(r, pal().surface, 0);
                    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
                    pressable(r);
                    app_tile(r, a.glyph, lv_color_hex(a.color), 34);
                    grow(label(r, a.name, Font::Medium));
                    color(icon(r, ICON_CHEVRON_RIGHT, 16), pal().muted);
                    std::string id = a.id;
                    on_click(r, [id] { nav::open(id); });
                }
            }
        });
    }});
}

void add_app_center() {
    apps::add({"appcenter", "App Center", ICON_STORE, 0xE5457A, "System", "Choose which apps are shown", [] {
        return simple([](SimpleScreen *, lv_obj_t *root) {
            Page p = page(root, "App Center");
            lv_obj_set_width(muted(p.body, "All apps are built into the firmware. Turn off the ones you do not use to hide them and stop their pages.", Font::Body), lv_pct(100));
            for (auto &a : apps::all()) {
                if (!a.removable) continue;
                std::string id = a.id;
                toggle_row(p.body, a.glyph, a.name, a.description, apps::enabled(id), [id](bool on) { apps::set_enabled(id, on); });
            }
        });
    }});
}

}  // namespace pos
