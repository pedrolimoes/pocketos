#include "engine.h"

namespace pos::games {
namespace {
// A night courier runs over the roofs: jump chimneys and gaps, duck under drones.
constexpr int kX = 40, kGround = 192, kMarks = 5;
constexpr uint32_t kSky = 0x3A2350, kGlow = 0x6B3560, kFar = 0x2A1A40, kRoof = 0x191227, kEdge = 0xE8875B, kBrick = 0xB5533C, kBrickTop = 0xD97A55;

const std::initializer_list<Swatch> &colors() {
    static const std::initializer_list<Swatch> c = {{'h', 0x2B1B12}, {'s', 0xF2B48C}, {'r', 0xF6C445}, {'j', 0x3CC4DB}, {'d', 0x2590A6}, {'p', 0x39406B}, {'w', 0xFFFFFF}, {'b', 0xFF7A59}};
    return c;
}
const Sprite &runner(int frame) {  // 0, 1 run, 2 jump
    static const Sprite a(11, 16, 2,
        "    hhhh   " "   hhhhhh  " "   hhssss  " "   hsswsw  " "   hsssss  " " rrrrrrr   " "rr jjjjj   " "  bjjjjjs  "
        "  bjjjjj s " "  bjjjjj   " "   ddddd   " "   ppppp   " "   pp  pp  " "  pp    pp " " pp      pp" " ww      ww", colors());
    static const Sprite b(11, 16, 2,
        "    hhhh   " "   hhhhhh  " "   hhssss  " "   hsswsw  " "   hsssss  " "  rrrrrr   " "rrrjjjjj   " "  bjjjjj   "
        "  bjsjjj   " "  bjjsjj   " "   ddddd   " "   ppppp   " "    pppp   " "    pppp   " "   pp pp   " "   ww ww   ", colors());
    static const Sprite c(11, 16, 2,
        "    hhhh   " "   hhhhhh  " "   hhssss  " "   hsswsw  " "r  hsssss s" " rrrrrrr s " "  rjjjjjs  " "  bjjjjj   "
        "  bjjjjj   " "  bjjjjj   " "   ddddd   " "   pppppp  " "  pp   ppp " " pp     ww " "ww         " "           ", colors());
    return frame == 2 ? c : frame ? b : a;
}
const Sprite &ducking() {
    static const Sprite s(15, 9, 2,
        "        hhhh   " "rrr    hhhhhh  " "  rrr  hhssss  " " bbjjrrhsswsw  " " bbjjjjjssssss " " ddjjjjjjj     " " ppppppjj ss   " "pp   ppp       " "ww     ww      ", colors());
    return s;
}
const Sprite &drone(bool up) {
    static const std::initializer_list<Swatch> c = {{'g', 0x9AA3C4}, {'k', 0x4A5175}, {'r', 0xFF4D5E}};
    static const Sprite a(14, 7, 2, "gggg      gggg" "  k        k  " "  kkkkkkkkkk  " "  kggggggggk  " "   gggrrggg   " "    gggggg    " "              ", c);
    static const Sprite b(14, 7, 2, " gg        gg " "  k        k  " "  kkkkkkkkkk  " "  kggggggggk  " "   gggrrggg   " "    gggggg    " "              ", c);
    return up ? a : b;
}

void backdrop(Painter &p, int w, int h, int ground) {
    p.rect(0, 0, w, h, kSky);
    p.rect(0, ground - ground / 3, w, h, kGlow);
    p.circle(w * 4 / 5, ground / 4, ground / 10, 0xF8E3C0);
    static const uint8_t blocks[][3] = {{0, 30, 62}, {30, 24, 92}, {54, 34, 50}, {96, 28, 80}, {124, 20, 46}, {150, 34, 100}, {184, 26, 58}, {212, 28, 84}};
    for (auto &b : blocks) p.rect(b[0], ground - b[2] * ground / 192, b[1], b[2] * ground / 192, kFar);
}

enum class Kind { None, Chimney, Drone, Gap };

class Rooftop final : public Game {
public:
    void start(int level) override {
        level_ = level;
        for (auto &t : things_) t = {};
        y_ = v_ = 0;
        steps_ = 0;
        duck_ = false;
        scroll_ = shown_scroll_ = 0;
        next_ = 200;
        frame_ = 0;
        shown_duck_ = false;
        me_ = body(true);
    }
    void press(int x, int) override {
        if (x >= kField / 2) { duck_ = false; jump(); } else duck_ = true;
    }
    void release() override { duck_ = false; }
    void swipe(Swipe s) override { if (s == Swipe::Up) { duck_ = false; jump(); } else if (s == Swipe::Down) duck_ = true; }
    void step() override {
        static const float base[] = {2.1f, 2.6f, 3.1f};
        speed_ = base[level_] + LV_MIN(steps_, 4500) * 0.0003f;
        steps_++;
        if (steps_ % 6 == 0) host->score(steps_ / 6);
        scroll_ += speed_;
        if (y_ > 0 || v_ > 0 || falling()) {
            v_ -= duck_ ? 0.95f : 0.40f;  // ducking in the air comes down faster
            y_ += v_;
            if (y_ <= 0 && !over_gap()) { y_ = 0; v_ = 0; }
        }
        if (y_ < -14) { host->game_over("You fell off the roof"); return; }
        Rect me = body(false);
        for (auto &t : things_) {
            if (t.kind == Kind::None) continue;
            t.x -= speed_;
            if (t.x + t.w < -4) { t.kind = Kind::None; host->dirty(t.shown); t.shown = {}; continue; }
            if (t.kind == Kind::Gap) continue;
            Rect r = area(t);
            if (me.hits({r.x + 2, r.y + 2, r.w - 4, r.h - 4})) { host->game_over(t.kind == Kind::Drone ? "A drone caught you" : "You ran into a chimney"); return; }
        }
        next_ -= speed_;
        if (next_ <= 0) spawn();
    }
    void mark() override {
        int frame = y_ != 0 ? 2 : steps_ / 7 & 1;
        bool duck = duck_ && y_ == 0;
        Rect now = body(true);
        if (frame != frame_ || duck != shown_duck_) { frame_ = frame; shown_duck_ = duck; host->dirty(now); }
        host->moved(me_, now);
        for (auto &t : things_) {
            if (t.kind == Kind::None) continue;
            Rect r = area(t);
            if (t.kind != Kind::Gap) { host->moved(t.shown, r); continue; }
            if (t.shown.w && r.x < t.shown.x) {  // only the two walls of a gap move
                int d = t.shown.x - r.x;
                host->dirty({r.x - 3, r.y, d + 3, r.h});
                host->dirty({r.x + r.w, r.y, d + 3, r.h});
            }
            t.shown = r;
        }
        int a = (int)shown_scroll_, b = (int)scroll_;
        if (a == b) return;
        shown_scroll_ = scroll_;
        for (int i = 0; i < kMarks; i++) { int x = mark_x(i, b); host->dirty({x, kGround + 14, 14 + b - a, 4}); }
    }
    void draw(Painter &p) override {
        backdrop(p, kField, kGround, kGround);
        p.rect(0, kGround, kField, kField - kGround, kRoof);
        p.rect(0, kGround, kField, 4, kEdge);
        for (int i = 0; i < kMarks; i++) p.rect(mark_x(i, (int)shown_scroll_), kGround + 14, 14, 4, 0x3B2A55, 2);
        for (auto &t : things_) {
            const Rect &r = t.shown;
            if (t.kind == Kind::None || !r.w) continue;
            if (t.kind == Kind::Gap) {
                p.rect(r.x, r.y, r.w, r.h, kGlow);
                p.rect(r.x - 3, r.y, 3, r.h, kEdge);
                p.rect(r.x + r.w, r.y, 3, r.h, kEdge);
            } else if (t.kind == Kind::Drone) p.sprite(drone(steps_ / 3 & 1), r.x, r.y);
            else {
                p.rect(r.x + 2, r.y, r.w - 4, r.h, kBrick);
                p.rect(r.x, r.y, r.w, 6, kBrickTop, 1);
                p.rect(r.x + 2, r.y + 13, r.w - 4, 2, 0x8E3D2B);
                p.rect(r.x + 2, r.y + 21, r.w - 4, 2, 0x8E3D2B);
            }
        }
        if (shown_duck_) p.sprite(ducking(), me_.x, me_.y); else p.sprite(runner(frame_), me_.x, me_.y);
    }

private:
    struct Thing { Kind kind = Kind::None; float x = 0; int w = 0, h = 0; Rect shown; };

    static int mark_x(int i, int scroll) { int span = kMarks * 60; return ((i * 60 - scroll) % span + span) % span - 20; }
    Rect area(const Thing &t) const {
        if (t.kind == Kind::Gap) return {(int)t.x, kGround, t.w, kField - kGround};
        if (t.kind == Kind::Drone) return {(int)t.x, kGround - 36, 28, 14};
        return {(int)t.x, kGround - t.h, t.w, t.h};
    }
    // The picture, or the smaller box that counts for collisions.
    Rect body(bool picture) const {
        bool duck = duck_ && y_ == 0;
        int foot = kGround - (int)y_, h = duck ? 18 : 32;
        return picture ? Rect{duck ? kX - 4 : kX, foot - h, duck ? 30 : 22, h} : Rect{kX + 5, foot - h + 3, 12, h - 4};
    }
    bool over_gap() const {
        int foot = kX + 11;
        for (auto &t : things_) if (t.kind == Kind::Gap && foot > t.x + 2 && foot < t.x + t.w - 2) return true;
        return false;
    }
    bool falling() const { return y_ < 0 || (y_ == 0 && over_gap()); }
    void jump() { if (y_ == 0 && !over_gap()) { v_ = 6.4f; y_ = 0.1f; sound_play(620, 30); } }
    void spawn() {
        for (auto &t : things_) {
            if (t.kind != Kind::None) continue;
            int k = host->random(10);
            t = {};
            t.kind = k < 4 ? Kind::Chimney : k < 7 ? Kind::Gap : Kind::Drone;
            t.x = kField + 6;
            t.w = t.kind == Kind::Gap ? (int)(speed_ * 15) + host->random(14) : t.kind == Kind::Drone ? 28 : 18 + host->random(10);
            t.h = 22 + host->random(9);
            break;
        }
        next_ = speed_ * 52 + host->random(110);
    }
    Thing things_[4];
    float y_ = 0, v_ = 0, scroll_ = 0, shown_scroll_ = 0, speed_ = 2.6f, next_ = 200;
    int level_ = 1, steps_ = 0, frame_ = 0;
    bool duck_ = false, shown_duck_ = false;
    Rect me_;
};

void preview(Painter &p) {
    backdrop(p, 104, 52, 52);
    p.rect(0, 52, 104, 12, kRoof);
    p.rect(0, 52, 104, 3, kEdge);
    p.sprite(runner(0), 18, 20);
    p.rect(72, 32, 18, 20, kBrick);
    p.rect(70, 30, 22, 5, kBrickTop, 1);
}
}  // namespace

const Info kRooftop = {"rooftop", "Rooftop Run", "Tap the right half to jump. Hold the left half to duck.", "Left: duck, right: jump", [] { return std::unique_ptr<Game>(new Rooftop); }, preview};
}  // namespace pos::games
