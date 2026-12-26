#include "engine.h"

#include <algorithm>
#include <map>

#include "../tools/tools.h"

namespace pos::games {
using namespace ui;

// ---- drawing ----
Sprite::Sprite(int cols, int rows, int scale, const char *px, std::initializer_list<Swatch> palette) : w(cols * scale), h(rows * scale) {
    data_.resize(w * h * 3);
    uint8_t *alpha = data_.data() + w * h * 2;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        char c = px[y / scale * cols + x / scale];
        uint16_t v = 0;
        uint8_t a = 0;
        for (auto &s : palette) if (s.key == c) { v = lv_color_to_u16(lv_color_hex(s.rgb)); a = 255; }
        data_[(y * w + x) * 2] = (uint8_t)v;
        data_[(y * w + x) * 2 + 1] = (uint8_t)(v >> 8);
        alpha[y * w + x] = a;
    }
    dsc_.header.magic = LV_IMAGE_HEADER_MAGIC;
    dsc_.header.cf = LV_COLOR_FORMAT_RGB565A8;
    dsc_.header.w = w;
    dsc_.header.h = h;
    dsc_.header.stride = w * 2;
    dsc_.data_size = data_.size();
    dsc_.data = data_.data();
}

bool Painter::visible(int x, int y, int w, int h) const {
    x += ox_; y += oy_;
    return w > 0 && h > 0 && x <= clip_.x2 && y <= clip_.y2 && x + w > clip_.x1 && y + h > clip_.y1;
}

void Painter::rect(int x, int y, int w, int h, uint32_t rgb, int radius) {
    if (!visible(x, y, w, h)) return;
    lv_draw_fill_dsc_t d;
    lv_draw_fill_dsc_init(&d);
    d.color = lv_color_hex(rgb);
    d.radius = radius;
    lv_area_t a{ox_ + x, oy_ + y, ox_ + x + w - 1, oy_ + y + h - 1};
    lv_draw_fill(l_, &d, &a);
}

void Painter::sprite(const Sprite &s, int x, int y) {
    if (!visible(x, y, s.w, s.h)) return;
    lv_draw_image_dsc_t d;
    lv_draw_image_dsc_init(&d);
    d.src = s.image();
    lv_area_t a{ox_ + x, oy_ + y, ox_ + x + s.w - 1, oy_ + y + s.h - 1};
    lv_draw_image(l_, &d, &a);
}

void Painter::glyph(const char *icon, int cx, int cy, uint32_t rgb) {
    if (!visible(cx - 14, cy - 14, 28, 28)) return;
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = &pos_icons_28;
    d.text = icon;
    d.color = lv_color_hex(rgb);
    d.align = LV_TEXT_ALIGN_CENTER;
    int lh = lv_font_get_line_height(d.font);
    lv_area_t a{ox_ + cx - 16, oy_ + cy - lh / 2, ox_ + cx + 15, oy_ + cy - lh / 2 + lh - 1};
    lv_draw_label(l_, &d, &a);
}

// ---- records ----
static std::map<std::string, Record> g_records;
static bool g_loaded = false;
static int g_version = 0;

Record &record(const Info &g) {
    if (!g_loaded) {
        g_loaded = true;
        std::string raw;
        if (store::read("games.json", raw)) {
            Json j = Json::parse(raw);
            for (auto *i : kGames) {
                JsonRef e = j[i->id];
                Record &r = g_records[i->id];
                for (int k = 0; k < 3; k++) r.best[k] = std::max(0, (int)e["best"].at(k).num());
                r.level = LV_CLAMP(0, (int)e["level"].num(1), 2);
                r.plays = std::max(0, (int)e["plays"].num());
            }
        }
    }
    return g_records[g.id];
}

bool save_records() {
    g_version++;
    Json j;
    for (auto *i : kGames) {
        Record &r = record(*i);
        Json e, b = Json::array();
        for (int v : r.best) b.push(Json(cJSON_CreateNumber(v)));
        e.set("best", std::move(b)).set("level", r.level).set("plays", r.plays);
        j.set(i->id, std::move(e));
    }
    return store::write("games.json", j.dump());
}

void reset_records() {
    for (auto *i : kGames) { Record &r = record(*i); r = Record{{0, 0, 0}, r.level, 0}; }
    save_records();
}
int records_version() { return g_version; }

// ---- the screen every game runs in ----
namespace {
class GameScreen final : public Screen, Host {
public:
    explicit GameScreen(const Info &g) : g_(g), game_(g.create()) { game_->host = this; restart(); }

    void build(lv_obj_t *root) override {
        root_ = root;
        card_ = field_ = score_l_ = best_l_ = status_l_ = nullptr;
        tick_.stop();
        if (state_ == State::Playing) state_ = State::Paused;  // rebuilt by a theme or orientation change
        bool wide = landscape();
        int side = wide ? 80 : 40;

        field_ = box(root);
        lv_obj_set_size(field_, kField, kField);
        lv_obj_set_pos(field_, 0, wide ? 0 : side);
        lv_obj_add_event_cb(field_, [](lv_event_t *e) {
            auto *s = (GameScreen *)lv_event_get_user_data(e);
            lv_area_t a;
            lv_obj_get_coords(s->field_, &a);
            Painter p(lv_event_get_layer(e), a.x1, a.y1);
            s->game_->draw(p);
        }, LV_EVENT_DRAW_MAIN, this);

        lv_obj_t *pause = icon_button(root, ICON_PAUSE, [this] { if (state_ == State::Playing) set_state(State::Paused); }, 40);
        lv_obj_align(pause, LV_ALIGN_TOP_RIGHT, 0, 0);
        score_l_ = label(root, "", Font::Big);
        best_l_ = muted(root, "");
        status_l_ = label(root, "", Font::Medium);
        lv_obj_t *hint = muted(root, g_.hint);
        if (wide) {
            lv_obj_set_pos(score_l_, kField + 10, 50);
            lv_obj_set_pos(best_l_, kField + 10, 80);
            lv_obj_set_pos(status_l_, kField + 10, 106);
            lv_obj_set_width(hint, 66);
            lv_obj_align(hint, LV_ALIGN_BOTTOM_LEFT, kField + 10, -10);
        } else {
            lv_obj_set_pos(score_l_, 10, 6);
            lv_obj_set_pos(best_l_, 82, 14);
            lv_obj_align(status_l_, LV_ALIGN_TOP_RIGHT, -48, 12);
            lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -13);
        }
        set_text(score_l_, std::to_string(score_));
        set_text(status_l_, status_);

        on_event(root, LV_EVENT_PRESSED, [this](lv_event_t *) { touch(0); });
        on_event(root, LV_EVENT_PRESSING, [this](lv_event_t *) { touch(1); });
        on_event(root, LV_EVENT_RELEASED, [this](lv_event_t *) { touch(2); });
        on_event(root, LV_EVENT_PRESS_LOST, [this](lv_event_t *) { touch(2); });
        show_card();
    }

    void on_show() override { last_ = hal().ms(); }
    void on_hide() override { if (state_ == State::Playing) set_state(State::Paused); }
    bool on_back() override {
        if (state_ != State::Playing) return false;
        set_state(State::Paused);
        return true;
    }
    bool fullscreen() const override { return true; }
    bool keep_awake() const override { return state_ == State::Playing; }

    // ---- Host ----
    void dirty(const Rect &r) override {
        if (!field_ || r.w <= 0 || r.h <= 0) return;
        lv_area_t f, a;
        lv_obj_get_coords(field_, &f);
        a = {f.x1 + r.x, f.y1 + r.y, f.x1 + r.x + r.w - 1, f.y1 + r.y + r.h - 1};
        lv_obj_invalidate_area(field_, &a);
    }
    void moved(Rect &shown, const Rect &now) override {
        if (shown == now) return;
        if (shown.w > 0 && now.w > 0 && shown.hits(now)) {
            int x = std::min(shown.x, now.x), y = std::min(shown.y, now.y);
            dirty({x, y, std::max(shown.x + shown.w, now.x + now.w) - x, std::max(shown.y + shown.h, now.y + now.h) - y});
        } else { dirty(shown); dirty(now); }
        shown = now;
    }
    void score(int v) override { score_ = v; }
    void status(const std::string &t) override { status_ = t; }
    void game_over(const char *title) override { over_ = title; }
    int random(int n) override {
        rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
        return n > 0 ? (int)(rng_ % (uint32_t)n) : 0;
    }

private:
    enum class State { Ready, Playing, Paused, Over };

    void restart() {
        level_ = record(g_).level;
        // Scripts set games_seed to repeat the same run; otherwise every run differs.
        rng_ = (uint32_t)settings::get_int("games_seed", 0);
        while (!rng_) hal().random((uint8_t *)&rng_, sizeof rng_);
        score_ = 0;
        status_.clear();
        over_ = nullptr;
        game_->start(level_);
        if (field_) lv_obj_invalidate(field_);
    }

    void set_state(State s) {
        if (s == state_) return;
        state_ = s;
        if (s != State::Playing) {
            game_->release();
            os::user_activity();  // the sleep timer starts now, not at the last touch
        }
        show_card();
    }

    void play() {
        // A short pause lets the finger leave the button before the game moves.
        acc_ = -350;
        last_ = hal().ms();
        set_state(State::Playing);
    }

    // The card for the current state; also starts and stops the frame timer.
    void show_card() {
        if (card_) { lv_obj_add_flag(card_, LV_OBJ_FLAG_HIDDEN); lv_obj_delete_async(card_); card_ = nullptr; }
        labels();
        if (state_ == State::Playing) { last_ = hal().ms(); tick_ = Timer(kStep * 2, [this] { frame(); }); return; }
        tick_.stop();
        card_ = card(root_);
        lv_obj_add_flag(card_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_width(card_, 216);
        lv_obj_set_style_pad_all(card_, 14, 0);
        lv_obj_set_style_pad_row(card_, 8, 0);
        lv_obj_set_style_radius(card_, 14, 0);
        lv_obj_set_style_border_width(card_, 1, 0);
        lv_obj_set_style_border_color(card_, pal().line, 0);
        lv_obj_center(card_);
        auto quit = [] { nav::back(); };
        Record &r = record(g_);
        const char *go = "Resume";
        Fn action = [this] { play(); };
        if (state_ == State::Ready) {
            label(card_, g_.name, Font::Title);
            lv_obj_set_width(muted(card_, g_.how, Font::Body), lv_pct(100));
            lv_obj_t *s = segments(card_, {kLevels[0], kLevels[1], kLevels[2]}, level_, [this](int i) {
                record(g_).level = i;
                save_records();
                restart();
                labels();
                set_text(card_best_, best_text());
            });
            lv_obj_set_style_bg_color(s, pal().raised, 0);
            card_best_ = muted(card_, best_text());
            go = "Play";
        } else if (state_ == State::Paused) {
            label(card_, "Paused", Font::Title);
            lv_obj_t *b = button(card_, "Start over", [this] { restart(); play(); }, Btn::Normal, ICON_ROTATE_CW);
            lv_obj_set_width(b, lv_pct(100));
        } else {
            label(card_, end_title_, Font::Title);
            lv_obj_t *l = line(card_, 10);
            label(l, std::to_string(score_), Font::Big);
            if (new_best_) color(label(l, "New best", Font::Medium), pal().ok);
            else if (r.best[level_]) muted(l, format("Best %d", r.best[level_]), Font::Body);
            go = "Play again";
            // A tap meant for the game must not start the next one.
            uint32_t shown = hal().ms();
            action = [this, shown] { if (hal().ms() - shown > 600) { restart(); play(); } };
        }
        lv_obj_t *l = line(card_, 8);
        lv_obj_set_style_margin_top(l, 4, 0);
        lv_obj_t *q = button(l, "Quit", quit), *b = button(l, go, action, Btn::Primary);
        lv_obj_set_flex_grow(q, 2);
        lv_obj_set_flex_grow(b, 3);
        for (lv_obj_t *x : {q, b}) { lv_obj_set_height(x, 42); lv_obj_set_style_pad_hor(x, 4, 0); }
    }

    std::string best_text() { int b = record(g_).best[level_]; return b ? format("Best on %s: %d", kLevels[level_], b) : format("No score on %s yet", kLevels[level_]); }

    void labels() {
        if (!score_l_) return;
        if (score_ != atoi(lv_label_get_text(score_l_))) lv_label_set_text_fmt(score_l_, "%d", score_);
        set_text(status_l_, status_);
        int best = record(g_).best[level_];
        set_text(best_l_, best ? format("Best %d", best) : "");
    }

    void frame() {
        if (alert_open() || overlay_open()) { set_state(State::Paused); return; }
        uint32_t now = hal().ms();
        acc_ += (int)std::min<uint32_t>(now - last_, 100);  // a long stall slows the game instead of skipping ahead
        last_ = now;
        bool any = false;
        while (acc_ >= kStep && !over_) { acc_ -= kStep; game_->step(); any = true; }
        if (!any) return;
        game_->mark();
        if (score_ != shown_score_ || status_ != shown_status_) { shown_score_ = score_; shown_status_ = status_; labels(); }
        if (over_) finish();
    }

    void finish() {
        end_title_ = over_;
        over_ = nullptr;
        Record &r = record(g_);
        r.plays++;
        new_best_ = score_ > r.best[level_];
        if (new_best_) r.best[level_] = score_;
        if (!save_records()) toast("Could not save the score", ICON_CIRCLE_ALERT);
        sound_play(new_best_ ? 988 : 196, 260);
        set_state(State::Over);
    }

    void touch(int phase) {
        if (state_ != State::Playing) return;
        lv_point_t p;
        lv_indev_get_point(lv_indev_active(), &p);
        lv_area_t f;
        lv_obj_get_coords(field_, &f);
        int x = p.x - f.x1, y = p.y - f.y1;
        if (phase == 0) { from_ = p; game_->press(x, y); }
        else if (phase == 2) game_->release();
        else {
            game_->drag(x, y);
            int dx = p.x - from_.x, dy = p.y - from_.y, ax = LV_ABS(dx), ay = LV_ABS(dy);
            if (std::max(ax, ay) < 16) return;
            from_ = p;  // the next turn may follow without lifting the finger
            game_->swipe(ax > ay ? (dx > 0 ? Swipe::Right : Swipe::Left) : dy > 0 ? Swipe::Down : Swipe::Up);
        }
    }

    const Info &g_;
    std::unique_ptr<Game> game_;
    State state_ = State::Ready;
    int level_ = 1, score_ = 0, shown_score_ = 0, acc_ = 0;
    std::string status_, shown_status_, end_title_;
    const char *over_ = nullptr;
    bool new_best_ = false;
    uint32_t last_ = 0, rng_ = 1;
    lv_point_t from_{};
    lv_obj_t *root_ = nullptr, *field_ = nullptr, *card_ = nullptr, *card_best_ = nullptr, *score_l_ = nullptr, *best_l_ = nullptr, *status_l_ = nullptr;
    Timer tick_;
};
}  // namespace

ScreenPtr game_screen(const Info &g) { return ScreenPtr(new GameScreen(g)); }

}  // namespace pos::games
