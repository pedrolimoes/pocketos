// Device manager: paired computers, discovery and pairing.
#include <algorithm>

#include "../simple.h"

namespace pos {
using namespace ui;

static const char *os_name(const std::string &os) { return os == "macos" ? "macOS" : os == "windows" ? "Windows" : os == "linux" ? "Linux" : "Computer"; }

class PairScreen : public Screen {
public:
    PairScreen(std::string host, int port) : host_(std::move(host)), port_(port) {}
    ~PairScreen() override { if (stage_ != "paired") link::pair_cancel(); }
    void build(lv_obj_t *root) override {
        root_ = root;
        lv_obj_clean(root);
        Page p = page(root, "Pair computer");
        body_ = p.body;
        if (stage_.empty()) begin();
        render();
    }
    bool on_back() override { link::pair_cancel(); return false; }
    bool keep_awake() const override { return true; }

private:
    void begin() {
        stage_ = "connecting";
        std::weak_ptr<int> alive = alive_;
        link::pair(host_, port_, [this, alive](const std::string &s, const std::string &v) {
            if (alive.expired()) return;
            stage_ = s;
            if (s == "code") code_ = v; else value_ = v;
            render();
        });
    }
    void render() {
        lv_obj_clean(body_);
        if (stage_ == "connecting") { spinner(empty_state(body_, ICON_LINK, "Connecting", host_), 28); return; }
        if (stage_ == "failed") {
            bool closed = value_.find("not open") != std::string::npos;
            empty_state(body_, ICON_UNLINK, "Not paired", closed ? "On the computer, open the companion app and choose Pair device, then try again." : value_, "Try again", [this] { stage_.clear(); begin(); render(); });
            return;
        }
        if (stage_ == "paired") { empty_state(body_, ICON_CIRCLE_CHECK, "Paired", value_ + " is ready to use.", "Done", [] { nav::back(); }); return; }
        bool wait = stage_ == "waiting";
        lv_obj_t *t = muted(body_, wait ? "Now approve this device on the computer. It must show the same code:" : "Does the computer show exactly this code?", Font::Body);
        lv_obj_set_width(t, lv_pct(100));
        lv_obj_t *c = card(body_);
        lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_ver(c, 16, 0);
        lv_obj_t *n = label(c, code_.substr(0, 3) + " " + code_.substr(3), Font::Big);
        lv_obj_set_style_text_letter_space(n, 3, 0);
        if (wait) { spinner(c, 24); return; }
        lv_obj_t *w = muted(body_, "If the codes differ, someone may be between this device and the computer. Choose No.");
        lv_obj_set_width(w, lv_pct(100));
        lv_obj_t *b = line(body_);
        grow(button(b, "No", [] { link::pair_confirm(false); }));
        grow(button(b, "Yes, it matches", [] { link::pair_confirm(true); }, Btn::Primary));
    }
    std::string host_, stage_, code_, value_;
    int port_;
    lv_obj_t *root_ = nullptr, *body_ = nullptr;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);
};

static void ask_address(const std::string &current, std::function<void(std::string, int)> done) {
    InputOptions o;
    o.title = "Computer address";
    o.placeholder = "192.168.1.20 or name:port";
    o.value = current;
    o.action = "Next";
    o.max = 80;
    input(o, [done](const std::string &raw) {
        std::string v = raw;
        v.erase(std::remove(v.begin(), v.end(), ' '), v.end());
        int port = 47811;
        size_t c = v.rfind(':');
        if (c != std::string::npos) { port = atoi(v.c_str() + c + 1); v.resize(c); }
        if (v.empty() || port < 1 || port > 65535) { toast("That address is not valid", ICON_CIRCLE_ALERT); return; }
        done(v, port);
    });
}

ScreenPtr add_computer_screen() {
    struct State { std::vector<FoundPc> found; bool searching = false, once = false; };
    auto st = std::make_shared<State>();
    size_t before = link::paired().size();
    return simple([st, before](SimpleScreen *s, lv_obj_t *root) {
        // Paired: this page has done its work.
        s->shown = [s, before] { if (link::paired().size() > before) ui_post(s->guard([] { nav::back(); })); };
        auto search = [st, s] {
            st->searching = true;
            link::discover(s->guard([st, s](std::vector<FoundPc> f) { st->found = std::move(f); st->searching = false; s->refresh(); }));
        };
        Page p = page(root, "Add computer", ICON_REFRESH_CW, [search, s] { search(); s->refresh(); });
        if (!st->once) { st->once = true; search(); }
        lv_obj_set_width(muted(p.body, "Start the PocketOS companion on the computer and choose Pair device.", Font::Body), lv_pct(100));
        section(p.body, "Found on this network");
        if (st->searching) { lv_obj_t *l = line(p.body); spinner(l); muted(l, "Searching", Font::Body); }
        else if (st->found.empty()) lv_obj_set_width(muted(p.body, "Nothing found. Turn on LAN access in the companion, or enter the address.", Font::Body), lv_pct(100));
        for (auto &f : st->found) row(p.body, ICON_MONITOR, f.name, std::string(os_name(f.os)) + "  " + f.host, "", [f] { nav::push(std::make_unique<PairScreen>(f.host, f.port)); });
        button(p.body, "Enter address", [] { ask_address(hal().info().simulated ? "127.0.0.1" : "", [](std::string h, int port) { nav::push(std::make_unique<PairScreen>(h, port)); }); }, Btn::Normal, ICON_KEYBOARD);
    });
}

static ScreenPtr pc_screen(const std::string &id) {
    return simple([id](SimpleScreen *s, lv_obj_t *root) {
        const PairedPc *pc = nullptr;
        for (auto &x : link::paired()) if (x.id == id) pc = &x;
        Page p = page(root, pc ? pc->name : "Computer");
        if (!pc) { empty_state(p.body, ICON_UNLINK, "Removed", "This computer is no longer paired."); return; }
        s->subs.push_back(subscribe(Topic::Link, [s](const Event &) { s->refresh(); }));
        bool active = link::active() == pc;
        PairedPc copy = *pc;
        row(p.body, ICON_INFO, "Status", active ? link::status_text() : "Not selected");
        if (!active) button(p.body, "Use this computer", [id] { link::select(id); }, Btn::Primary);
        row(p.body, ICON_NETWORK, "Address", copy.host + ":" + std::to_string(copy.port), "", [copy, s] {
            ask_address(copy.host + ":" + std::to_string(copy.port), s->guard([copy, s](std::string h, int port) { link::set_address(copy.id, h, port); s->refresh(); }));
        });
        row(p.body, ICON_POWER, "Wake computer", copy.macs.empty() ? "Connect once to learn its network card" : "Sends a Wake-on-LAN packet", "", [copy] {
            std::string err;
            toast(link::wake(copy, err) ? "Wake packet sent" : err, ICON_POWER);
        });
        row(p.body, ICON_SHIELD, "Identity", copy.fp.substr(0, 22) + "\xE2\x80\xA6");
        button(p.body, "Forget computer", [copy] {
            confirm("Forget " + copy.name + "?", "You will need to pair again to use it.", "Forget", Btn::Danger, [copy] { nav::back(); link::forget(copy.id); });
        }, Btn::Danger, ICON_TRASH_2);
    });
}

void add_device_manager() {
    apps::add({"devices", "Devices", ICON_LAPTOP, 0x2F80ED, "System", "Pair and manage computers", [] {
        return simple([](SimpleScreen *s, lv_obj_t *root) {
            Page p = page(root, "Computers", ICON_PLUS, [] { nav::push(add_computer_screen()); });
            s->subs.push_back(subscribe(Topic::Link, [s](const Event &) { s->refresh(); }));
            if (link::paired().empty()) {
                empty_state(p.body, ICON_LAPTOP, "No computers paired", "Install the companion app on your computer, then add it here.", "Add computer", [] { nav::push(add_computer_screen()); });
                return;
            }
            for (auto &pc : link::paired()) {
                bool on = link::active() == &pc;
                std::string id = pc.id;
                Row r = row(p.body, ICON_MONITOR, pc.name, on ? link::status_text() : os_name(pc.os), "", [id] { nav::push(pc_screen(id)); }, on ? pal().accent : lv_color_hex(0));
                if (on && link::state() == LinkState::Online) color(r.sub, pal().ok);
            }
        });
    }});
}

ScreenPtr devices_screen() { return apps::find("devices")->create(); }

}  // namespace pos
