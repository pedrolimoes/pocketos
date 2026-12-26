#include <cmath>

#include "../simple.h"

namespace pos {
using namespace ui;

// The last sample and the recent history, for the active computer only.
namespace {
constexpr size_t kPoints = 90;
struct History {
    std::vector<float> v;
    void add(double x, bool ok) {
        v.push_back(ok ? (float)x : NAN);
        if (v.size() > kPoints) v.erase(v.begin());
    }
};
struct Data {
    Json last;
    bool have = false;
    uint32_t at = 0;
    std::string pc;
    History cpu, gpu, ram, down, up;
} g;

void take(JsonRef d) {
    g.last = Json(cJSON_Duplicate(d.raw(), true));
    g.have = true;
    g.at = hal().ms();
    g.cpu.add(d["cpu"].num(), d["cpu"].is_number());
    g.gpu.add(d["gpu"].num(), d["gpu"].is_number());
    g.ram.add(d["ram"].num(), d["ram"].is_number());
    g.down.add(d["net_down"].num(), d["net_down"].is_number());
    g.up.add(d["net_up"].num(), d["net_up"].is_number());
}
int interval() { return settings::get_int("mon_ms", 2000); }
void subscribe_remote(bool on) { link::request("monitor.subscribe", std::move(Json().set("interval_ms", on ? interval() : 0))); }

float peak(const History &a, const History &b, float floor) {
    float m = floor;
    for (auto *h : {&a, &b}) for (float x : h->v) if (!std::isnan(x) && x > m) m = x;
    return m * 1.15f;
}
}  // namespace

static ScreenPtr processes_screen() {
    struct P { std::string name; double cpu, ram; };
    struct State { std::string err; std::vector<P> p; bool loaded = false; int sort = 0; };
    auto st = std::make_shared<State>();
    return simple([=](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Running apps");
        if (offline_state(p.body)) return;
        segments(p.body, {"CPU", "Memory"}, st->sort, [=](int i) { st->sort = i; st->loaded = false; s->refresh(); });
        auto load = [=] {
            link::request("monitor.processes", std::move(Json().set("sort", st->sort ? "ram" : "cpu").set("limit", 20)), s->guard([=](const Reply &r) {
                st->err = r.ok ? "" : r.msg;
                st->loaded = true;
                st->p.clear();
                r.data["processes"].each([&](JsonRef x) { st->p.push_back({clip(clean_text(x["name"].str()), 40), x["cpu"].is_number() ? x["cpu"].num() : NAN, x["ram"].num()}); });
                s->refresh();
            }));
        };
        s->hidden = [s] { s->timer.stop(); };
        s->shown = [=] { s->timer = Timer(4000, load); };
        if (!st->loaded) { spinner(p.body, 28); load(); return; }
        s->timer = Timer(4000, load);
        if (!st->err.empty()) { empty_state(p.body, ICON_CIRCLE_ALERT, "Could not load", st->err); return; }
        for (auto &x : st->p) {
            lv_obj_t *l = line(p.body, 6);
            lv_obj_set_height(l, 24);
            lv_obj_t *n = label(l, x.name);
            lv_obj_set_width(n, 10);
            grow(n);
            one_line(n);
            muted(l, st->sort ? fmt_bytes(x.ram) : std::isnan(x.cpu) ? "" : format("%.1f%%", x.cpu), Font::Body);
        }
    });
}

static ScreenPtr monitor_options() {
    return simple([](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Monitor options");
        static const int ms[] = {500, 1000, 2000, 5000, 10000};
        int sel = 2;
        for (int i = 0; i < 5; i++) if (ms[i] == interval()) sel = i;
        section(p.body, "Refresh every");
        segments(p.body, {"0.5 s", "1 s", "2 s", "5 s", "10 s"}, sel, [](int i) { settings::set_int("mon_ms", ms[i]); });
        section(p.body, "Computers");
        for (auto &pc : link::paired()) {
            std::string id = pc.id;
            bool on = link::active() && link::active()->id == id;
            row(p.body, pc.os == "macos" ? ICON_LAPTOP : ICON_MONITOR, pc.name, "", on ? "Shown" : "", [=] { link::select(id); s->refresh(); });
        }
    });
}

class MonitorScreen : public Screen {
public:
    bool keep_awake() const override { return link::state() == LinkState::Online; }
    void on_show() override { visible_ = true; begin(); }
    void on_hide() override {
        visible_ = false;
        events_.reset();
        if (link::state() == LinkState::Online) subscribe_remote(false);
    }
    void build(lv_obj_t *root) override {
        root_ = root;
        shown_ = link::state();
        link_ = subscribe(Topic::Link, [this](const Event &) {
            if (link::state() == shown_) return;
            std::weak_ptr<int> a = alive_;
            ui_post([this, a] {
                if (a.expired()) return;
                lv_obj_clean(root_);
                build(root_);
                if (visible_) begin();
            });
        });
        if (link::active() && g.pc != link::active()->id) { g = Data(); g.pc = link::active()->id; }
        built_ = false;
        timer_.stop();
        Page p = page(root, "System Monitor", ICON_ELLIPSIS, [] { nav::push(monitor_options()); });
        if (offline_state(p.body)) return;
        if (!link::has_cap("monitor.read")) { empty_state(p.body, ICON_SHIELD, "Not allowed", "Monitoring is off for this device in the companion app."); return; }

        lv_obj_t *l = line(p.body, 6);
        lv_obj_t *name = label(l, link::active()->name, Font::Medium);
        lv_obj_set_width(name, 10);
        grow(name);
        one_line(name);
        age_ = muted(l, "Waiting for data");

        lv_obj_t *gs = line(p.body, 0);
        lv_obj_set_flex_align(gs, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        cpu_ = gauge(gs, "CPU", pal().accent, 70);
        gpu_ = gauge(gs, "GPU", pal().info, 70);
        ram_ = gauge(gs, "RAM", pal().ok, 70);

        lv_obj_t *c = card(p.body), *h = line(c, 10);
        legend(h, "CPU", pal().accent);
        legend(h, "GPU", pal().info);
        legend(h, "RAM", pal().ok);
        overlay_plots(c, 56, {{&cpu_s_, pal().accent}, {&gpu_s_, pal().info}, {&ram_s_, pal().ok}});

        lv_obj_t *n = card(p.body), *nh = line(n, 6);
        color(icon(nh, ICON_ARROW_DOWN, 16), pal().ok);
        down_ = label(nh, "--");
        grow(down_);
        color(icon(nh, ICON_ARROW_UP, 16), pal().warn);
        up_ = label(nh, "--");
        overlay_plots(n, 36, {{&down_s_, pal().ok}, {&up_s_, pal().warn}});

        info_ = card(p.body);
        mem_ = field("Memory", "ram_used");
        cput_ = field("CPU temperature", "cpu_temp");
        gput_ = field("GPU temperature", "gpu_temp");
        disk_ = field("Storage", "disk_used");
        up_time_ = field("Uptime", "uptime");
        batt_ = field("Battery", "battery");
        row(p.body, ICON_LIST_CHECKS, "Running apps", "", "", [] { nav::push(processes_screen()); });
        built_ = true;
        if (g.have) update();
        // Data that stops arriving must not look live.
        timer_ = Timer(1000, [this] { freshness(); });
    }

private:
    struct Field { lv_obj_t *value = nullptr; };
    struct Plot { Spark *s; lv_color_t c; };

    void begin() {
        if (link::state() != LinkState::Online || !link::has_cap("monitor.read")) return;
        events_ = subscribe(Topic::LinkEvent, [this](const Event &e) {
            if (e.name != "monitor.sample") return;
            take(e.data);
            if (built_) update();
        });
        subscribe_remote(true);
    }
    void freshness() {
        if (!g.have) return;
        uint32_t age = (hal().ms() - g.at) / 1000;
        bool stale = age > (uint32_t)interval() / 1000 * 2 + 3;
        set_text(age_, stale ? format("%u s old", (unsigned)age) : "Live");
        color(age_, stale ? pal().warn : pal().ok);
    }
    static void legend(lv_obj_t *p, const char *t, lv_color_t c) {
        lv_obj_t *l = line(p, 5);
        lv_obj_set_width(l, LV_SIZE_CONTENT);
        dot(l, c);
        muted(l, t);
    }
    static void overlay_plots(lv_obj_t *p, int h, std::initializer_list<Plot> plots) {
        lv_obj_t *b = box(p);
        lv_obj_set_size(b, lv_pct(100), h);
        bool first = true;
        for (auto &x : plots) {
            x.s->build(b, h, x.c, first);
            lv_obj_set_pos(x.s->obj, 0, 0);
            first = false;
        }
    }
    Field field(const char *name, const char *key) {
        lv_obj_t *l = line(info_, 6);
        lv_obj_set_height(l, 22);
        grow(muted(l, name, Font::Body));
        Field f{label(l, "--")};
        on_click(l, [key = std::string(key), n = std::string(name)] {
            std::string why = g.have ? g.last["unsupported"][key.c_str()].str() : "";
            if (!why.empty()) alert(n, clean_text(why));
        });
        return f;
    }
    static void put(Field &f, bool ok, const std::string &text) {
        set_text(f.value, ok ? text : "Not available");
        color(f.value, ok ? pal().text : pal().muted);
    }
    void update() {
        JsonRef d = g.last.ref();
        freshness();
        set_gauge(cpu_, d["cpu"].num(), d["cpu"].is_number());
        set_gauge(gpu_, d["gpu"].num(), d["gpu"].is_number());
        set_gauge(ram_, d["ram"].num(), d["ram"].is_number());
        cpu_s_.set(g.cpu.v, 100);
        gpu_s_.set(g.gpu.v, 100);
        ram_s_.set(g.ram.v, 100);
        float m = peak(g.down, g.up, 20000);
        down_s_.set(g.down.v, m);
        up_s_.set(g.up.v, m);
        set_text(down_, d["net_down"].is_number() ? fmt_rate(d["net_down"].num()) : "n/a");
        set_text(up_, d["net_up"].is_number() ? fmt_rate(d["net_up"].num()) : "n/a");
        put(mem_, d["ram_used"].is_number(), fmt_bytes(d["ram_used"].num()) + " of " + fmt_bytes(d["ram_total"].num()));
        put(cput_, d["cpu_temp"].is_number(), format("%.0f °C", d["cpu_temp"].num()));
        put(gput_, d["gpu_temp"].is_number(), format("%.0f °C", d["gpu_temp"].num()));
        put(disk_, d["disk_used"].is_number(), fmt_bytes(d["disk_used"].num()) + " of " + fmt_bytes(d["disk_total"].num()));
        put(up_time_, d["uptime"].is_number(), fmt_duration(d["uptime"].i64()));
        put(batt_, d["battery"].is_number(), format("%.0f%%%s", d["battery"].num(), d["charging"].boolean() ? ", charging" : ""));
    }

    lv_obj_t *root_ = nullptr, *age_ = nullptr, *down_ = nullptr, *up_ = nullptr, *info_ = nullptr;
    Gauge cpu_{}, gpu_{}, ram_{};
    Spark cpu_s_, gpu_s_, ram_s_, down_s_, up_s_;
    Field mem_, cput_, gput_, disk_, up_time_, batt_;
    LinkState shown_ = LinkState::Off;
    bool visible_ = false, built_ = false;
    Subscription link_, events_;
    Timer timer_;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);
};

void add_system_monitor() {
    apps::add({"monitor", "Monitor", ICON_ACTIVITY, 0x2F7D5B, "Connect", "Live computer performance", [] { return std::make_unique<MonitorScreen>(); }});
}

}  // namespace pos
