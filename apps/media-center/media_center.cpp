#include <cmath>

#include "../remote_image.h"
#include "../simple.h"

namespace pos {
using namespace ui;

static std::string mmss(double s) { return format("%d:%02d", (int)s / 60, (int)s % 60); }

class MediaScreen : public Screen {
public:
    void on_show() override { visible_ = true; begin(); }
    void on_hide() override {
        visible_ = false;
        events_.reset();
        if (link::state() == LinkState::Online && link::has_cap("media.control")) link::request("media.subscribe", std::move(Json().set("on", false)));
    }
    void build(lv_obj_t *root) override {
        root_ = root;
        shown_ = link::state();
        link_ = subscribe(Topic::Link, [this](const Event &) {
            if (link::state() == shown_) return;
            std::weak_ptr<int> a = alive_;
            ui_post([this, a] {
                if (a.expired()) return;
                have_ = false;
                rebuild();
                if (visible_) begin();
            });
        });
        play_ = nullptr;
        art_ = nullptr;
        bar_ = nullptr;
        timer_.stop();
        Page p = page(root, "Media", ICON_MONITOR, [this] { pick_computer(); });
        if (offline_state(p.body)) return;
        if (!link::has_cap("media.control")) { empty_state(p.body, ICON_SHIELD, "Not allowed", "Media control is off for this device in the companion app."); return; }
        if (!have_) { spinner(empty_state(p.body, ICON_MUSIC, "Checking " + link::active()->name, ""), 28); return; }
        if (!available_) { empty_state(p.body, ICON_MUSIC, "Nothing is playing", "Start music or a video on " + link::active()->name + "."); volume_row(p.body); return; }

        lv_obj_set_flex_align(p.body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        art_ = box(p.body);
        lv_obj_set_size(art_, kArt, kArt);
        lv_obj_set_style_bg_color(art_, pal().surface, 0);
        lv_obj_set_style_bg_opa(art_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(art_, kRadius, 0);
        show_art();
        lv_obj_t *t = label(p.body, title_.empty() ? "Unknown title" : title_, Font::Medium);
        lv_obj_set_width(t, lv_pct(100));
        lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
        one_line(t);
        std::string sub = artist_;
        if (!app_.empty()) sub += (sub.empty() ? "" : "  ") + app_;
        lv_obj_t *a = muted(p.body, sub);
        lv_obj_set_width(a, lv_pct(100));
        lv_obj_set_style_text_align(a, LV_TEXT_ALIGN_CENTER, 0);
        one_line(a);

        if (duration_ > 0) {
            lv_obj_t *l = line(p.body, 6);
            pos_label_ = muted(l, "0:00");
            bar_ = progress(l, 0, pal().accent);
            lv_obj_set_width(bar_, 10);
            grow(bar_);
            muted(l, mmss(duration_));
            tick();
            timer_ = Timer(1000, [this] { tick(); });
        }
        lv_obj_t *c = line(p.body, 10);
        lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        control(c, ICON_SHUFFLE, "shuffle", can_shuffle_, 36);
        control(c, ICON_SKIP_BACK, "prev", can_prev_, 40);
        play_ = icon_button(c, playing_ ? ICON_PAUSE : ICON_PLAY, [this] { cmd("toggle"); }, 48);
        lv_obj_set_style_bg_color(play_, pal().accent, 0);
        lv_obj_set_style_bg_opa(play_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(play_, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_text_color(play_, pal().on_accent, 0);
        control(c, ICON_SKIP_FORWARD, "next", can_next_, 40);
        control(c, ICON_REPEAT, "repeat", can_repeat_, 36);
        volume_row(p.body);
    }

private:
    static constexpr int kArt = 104;

    void rebuild() {
        lv_obj_clean(root_);
        build(root_);
    }
    void begin() {
        if (link::state() != LinkState::Online || !link::has_cap("media.control")) return;
        events_ = subscribe(Topic::LinkEvent, [this](const Event &e) { if (e.name == "media.state") take(e.data); });
        std::weak_ptr<int> a = alive_;
        link::request("media.subscribe", std::move(Json().set("on", true)));
        link::request("media.get", Json(), [this, a](const Reply &r) {
            if (a.expired()) return;
            if (r.ok) take(r.data);
            else { have_ = true; available_ = false; rebuild(); }
        });
        link::request("pc.volume", Json(), [this, a](const Reply &r) {
            if (a.expired() || !r.ok) return;
            volume_ = (int)r.data["level"].num();
            muted_ = r.data["muted"].boolean();
            if (have_) rebuild();
        });
    }
    void take(JsonRef d) {
        have_ = true;
        available_ = d["available"].boolean();
        title_ = clip(clean_text(d["title"].str()), 120);
        artist_ = clip(clean_text(d["artist"].str()), 80);
        app_ = clip(clean_text(d["app"].str()), 24);
        playing_ = d["playing"].boolean();
        position_ = d["position"].num();
        duration_ = d["duration"].num();
        at_ = hal().ms();
        JsonRef c = d["can"];
        can_next_ = c["next"].boolean(true);
        can_prev_ = c["prev"].boolean(true);
        can_shuffle_ = c["shuffle"].boolean();
        can_repeat_ = c["repeat"].boolean();
        std::string art = d["art_id"].str();
        if (art != art_id_) {
            art_id_ = art;
            image_.reset();
            if (!art.empty()) {
                std::weak_ptr<int> a = alive_;
                remote_image("media.art", std::move(Json().set("size", kArt)), [this, a, art](std::shared_ptr<RemoteImage> i, const std::string &) {
                    if (a.expired() || art != art_id_) return;
                    image_ = i;
                    if (art_) show_art();
                });
            }
        }
        // Do not pull the slider out from under a finger.
        if (!sliding_) rebuild();
    }
    void show_art() {
        lv_obj_clean(art_);
        if (image_) {
            lv_obj_t *o = lv_image_create(art_);
            lv_image_set_src(o, &image_->dsc);
            lv_obj_center(o);
        } else {
            lv_obj_t *i = icon(art_, ICON_MUSIC, 28);
            color(i, pal().muted);
            lv_obj_center(i);
        }
    }
    void tick() {
        double p = position_ + (playing_ ? (hal().ms() - at_) / 1000.0 : 0);
        if (p > duration_) p = duration_;
        set_text(pos_label_, mmss(p));
        lv_bar_set_value(bar_, (int)(p / duration_ * 100), LV_ANIM_OFF);
    }
    void cmd(const char *c) {
        link::request("media.cmd", std::move(Json().set("cmd", c)), [](const Reply &r) { if (!r.ok) toast(r.msg, ICON_CIRCLE_ALERT); });
    }
    void control(lv_obj_t *p, const char *glyph, const char *c, bool on, int size) {
        std::string name = c;
        lv_obj_t *b = icon_button(p, glyph, [this, name] { cmd(name.c_str()); }, size);
        set_enabled(b, on);
    }
    void volume_row(lv_obj_t *p) {
        if (volume_ < 0) return;
        lv_obj_t *l = line(p, 10);
        icon_button(l, muted_ ? ICON_VOLUME_X : ICON_VOLUME_2, [this] {
            std::weak_ptr<int> a = alive_;
            link::request("pc.volume", std::move(Json().set("muted", !muted_)), [this, a](const Reply &r) {
                if (a.expired()) return;
                if (!r.ok) { alert("Volume", r.msg); return; }
                muted_ = r.data["muted"].boolean();
                rebuild();
            });
        });
        grow(slider(l, 0, 100, volume_, [this](int v, bool released) {
            sliding_ = !released;
            volume_ = v;
            if (!released && hal().ms() - sent_ < 80) return;
            sent_ = hal().ms();
            link::request("pc.volume", std::move(Json().set("level", v)));
        }));
    }
    void pick_computer() {
        std::vector<std::string> n;
        int sel = -1;
        for (auto &p : link::paired()) { if (link::active() && link::active()->id == p.id) sel = (int)n.size(); n.push_back(p.name); }
        if (n.empty()) { nav::open("devices"); return; }
        choose("Computer", n, sel, [](int i) { link::select(link::paired()[i].id); });
    }

    lv_obj_t *root_ = nullptr, *art_ = nullptr, *play_ = nullptr, *bar_ = nullptr, *pos_label_ = nullptr;
    bool visible_ = false, have_ = false, available_ = false, playing_ = false, muted_ = false, sliding_ = false;
    bool can_next_ = true, can_prev_ = true, can_shuffle_ = false, can_repeat_ = false;
    int volume_ = -1;
    uint32_t at_ = 0, sent_ = 0;
    double position_ = 0, duration_ = 0;
    std::string title_, artist_, app_, art_id_;
    std::shared_ptr<RemoteImage> image_;
    LinkState shown_ = LinkState::Off;
    Subscription link_, events_;
    Timer timer_;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);
};

void add_media_center() {
    apps::add({"media", "Media", ICON_MUSIC, 0xB23A6F, "Connect", "Now playing and volume", [] { return std::make_unique<MediaScreen>(); }});
}

}  // namespace pos
