#include <cmath>

#include "engine.h"

namespace pos::games {
namespace {
// Pip, a small round robot with a propeller, crosses a city of night cranes.
constexpr int kX = 56, kTowerW = 36, kTowers = 3, kSpacing = 132, kLip = 3;
constexpr uint32_t kSky = 0x1C2350, kTower = 0x4A4F8C, kLight = 0x6E75BF, kShade = 0x363A6B, kLamp = 0xFFB454;

const Sprite &pip(bool up) {
    static const std::initializer_list<Swatch> pal = {{'p', 0xC9D3F5}, {'o', 0xFF7A59}, {'d', 0xC4502F}, {'w', 0xFFFFFF}, {'k', 0x1B1B2E}, {'t', 0x59E0C5}};
    static const Sprite a(13, 11, 2,
        "ppppp        "
        "     ppppppp "
        "      k      "
        "   ooooooo   "
        "  ooowwwwwo  "
        " ooowwkwwkwo "
        " ooowwkwwkwo "
        " oooowwwwwoo "
        " ddooooooodd "
        "  dddddddd   "
        "    tt  tt   ", pal);
    static const Sprite b(13, 11, 2,
        "             "
        "  ppppppppp  "
        "      k      "
        "   ooooooo   "
        "  ooowwwwwo  "
        " ooowwkwwkwo "
        " ooowwkwwkwo "
        " oooowwwwwoo "
        " ddooooooodd "
        "  dddddddd   "
        "   tt  tt    ", pal);
    return up ? a : b;
}

void city(Painter &p, int w, int h) {
    p.rect(0, 0, w, h, kSky);
    static const uint8_t stars[][2] = {{12, 20}, {40, 60}, {75, 14}, {98, 44}, {130, 26}, {150, 80}, {188, 30}, {215, 58}, {228, 12}, {64, 96}, {20, 110}, {172, 118}};
    for (auto &s : stars) p.rect(s[0], s[1], 2, 2, 0x8E96D8);
    static const uint8_t blocks[][3] = {{0, 34, 30}, {34, 26, 48}, {60, 40, 22}, {100, 24, 40}, {124, 36, 56}, {160, 30, 28}, {190, 24, 46}, {214, 26, 34}};
    for (auto &b : blocks) p.rect(b[0], h - b[2], b[1], b[2], 0x262E63);
}

void tower(Painter &p, int x, int from, int to, bool top) {  // [from, to) with the lamp at the gap end
    p.rect(x, from, kTowerW, to - from, kTower);
    p.rect(x, from, 4, to - from, kLight);
    p.rect(x + kTowerW - 5, from, 5, to - from, kShade);
    int cap = top ? to - 10 : from;
    p.rect(x - kLip, cap, kTowerW + 2 * kLip, 10, kLight);
    p.rect(x - kLip, top ? cap + 7 : cap, kTowerW + 2 * kLip, 3, kLamp);
}

class SkyHop final : public Game {
public:
    void start(int level) override {
        level_ = level;
        gap_ = level == 0 ? 104 : level == 1 ? 88 : 76;
        points_ = age_ = 0;
        for (int i = 0; i < kTowers; i++) { x_[i] = 250.f + i * kSpacing; mid_[i] = i ? next_mid(mid_[i - 1]) : 120; shown_x_[i] = (int)x_[i]; passed_[i] = false; }
        y_ = 110;
        v_ = 0;
        flying_ = false;
    }
    void press(int, int) override { flying_ = true; v_ = -3.0f; hop_ = 10; sound_play(700, 14); }
    void step() override {
        age_++;
        if (hop_) hop_--;
        if (!flying_) { y_ = 110 + 4 * std::sin(age_ * 0.08f); return; }  // hovers until the first tap
        static const float speed[] = {1.45f, 1.8f, 2.2f};
        float s = speed[level_] + LV_MIN(points_, 40) * 0.012f;
        v_ = LV_MIN(v_ + 0.165f, 4.4f);
        y_ += v_;
        if (y_ < 0) { y_ = 0; v_ = 0; }
        for (int i = 0; i < kTowers; i++) {
            x_[i] -= s;
            if (!passed_[i] && x_[i] + kTowerW < kX) { passed_[i] = true; host->score(++points_); sound_play(990, 40); }
            if (x_[i] < -kTowerW - kLip - 4) {
                int prev = (i + kTowers - 1) % kTowers;
                x_[i] = x_[prev] + kSpacing;
                mid_[i] = next_mid(mid_[prev]);
                passed_[i] = false;
            }
            // A slightly smaller body than the picture feels fair.
            Rect me{kX + 4, (int)y_ + 5, 18, 14};
            Rect up{(int)x_[i], -50, kTowerW, mid_[i] - gap_ / 2 + 50}, down{(int)x_[i], mid_[i] + gap_ / 2, kTowerW, kField};
            if (me.hits(up) || me.hits(down)) { host->game_over("Pip hit a tower"); return; }
        }
        if (y_ > kField - 18) host->game_over("Pip fell down");
    }
    void mark() override {
        bool up = hop_ > 0 || age_ / 4 & 1;
        Rect now{kX, (int)y_, 26, 22};
        if (up != up_) { up_ = up; host->dirty(now); }
        host->moved(me_, now);
        for (int i = 0; i < kTowers; i++) {
            int a = shown_x_[i], b = (int)x_[i];
            if (a == b) continue;
            shown_x_[i] = b;
            if (b > a) continue;  // moved back to the right, both places are off the field
            // Towers look the same along x, so only their two edges change.
            for (int part = 0; part < 2; part++) {
                int y = part ? mid_[i] + gap_ / 2 : 0, h = part ? kField - y : mid_[i] - gap_ / 2;
                host->dirty({b - kLip, y, a - b + kLip + 4, h});
                host->dirty({b + kTowerW - 5, y, a - b + kLip + 5, h});
            }
        }
    }
    void draw(Painter &p) override {
        city(p, kField, kField);
        for (int i = 0; i < kTowers; i++) {
            int x = shown_x_[i];
            if (!p.visible(x - kLip, 0, kTowerW + 2 * kLip, kField)) continue;
            tower(p, x, 0, mid_[i] - gap_ / 2, true);
            tower(p, x, mid_[i] + gap_ / 2, kField, false);
        }
        p.sprite(pip(up_), me_.w ? me_.x : kX, me_.w ? me_.y : (int)y_);
    }

private:
    int next_mid(int from) {  // the faster the game, the smaller the climb between two gates
        int d = 64 - level_ * 7 - LV_MIN(points_ / 4, 10), lo = LV_MAX(from - d, 70), hi = LV_MIN(from + d, 172);
        return lo + host->random(hi - lo);
    }
    float x_[kTowers] = {}, y_ = 0, v_ = 0;
    int mid_[kTowers] = {}, shown_x_[kTowers] = {}, level_ = 1, gap_ = 88, points_ = 0, age_ = 0, hop_ = 0;
    bool passed_[kTowers] = {}, flying_ = false, up_ = false;
    Rect me_;
};

void preview(Painter &p) {
    city(p, 104, 64);
    tower(p, 62, 0, 14, true);
    tower(p, 62, 50, 64, false);
    p.sprite(pip(true), 20, 22);
}
}  // namespace

const Info kSkyHop = {"sky_hop", "Sky Hop", "Tap anywhere to give Pip a boost. Fly between the towers.", "Tap to hop", [] { return std::unique_ptr<Game>(new SkyHop); }, preview};
}  // namespace pos::games
