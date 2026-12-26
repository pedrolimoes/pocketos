#include <cmath>
#include <cstring>

#include "engine.h"

namespace pos::games {
namespace {
constexpr int kCols = 8, kMaxRows = 6, kTop = 22, kBw = kField / kCols, kBh = 14, kBallR = 5, kPadY = 222, kPadH = 9;
constexpr uint32_t kBack = 0x10202B, kPad = 0xF4F6FA, kBall = 0xFFD166;
const uint32_t kRows[kMaxRows] = {0xFF5D73, 0xFF8A3D, 0xF6C445, 0x4CCB7A, 0x3CC4DB, 0x7C8CFF};

class Breakout final : public Game {
public:
    void start(int level) override {
        level_ = level;
        width_ = level == 0 ? 60 : level == 1 ? 50 : 40;
        lives_ = 3;
        points_ = wave_ = 0;
        pad_ = kField / 2.f;
        fill();
        serve();
        show_lives();
    }
    void press(int x, int) override { drag(x, 0); launched_ = true; }
    void drag(int x, int) override { pad_ = LV_CLAMP(width_ / 2, x, kField - width_ / 2); }
    void step() override {
        if (!launched_) {
            x_ = pad_;
            if (++wait_ > 90) launched_ = true;  // starts by itself after a moment
            return;
        }
        // Half steps keep the ball from jumping through a brick.
        for (int i = 0; i < 2; i++) { x_ += vx_ / 2; if (!walls_x()) hit_brick(true); y_ += vy_ / 2; if (hit_brick(false)) break; }
        if (y_ < kBallR) { y_ = kBallR; vy_ = std::fabs(vy_); sound_play(330, 10); }
        if (vy_ > 0 && y_ + kBallR >= kPadY && y_ < kPadY + kPadH && std::fabs(x_ - pad_) < width_ / 2 + kBallR) {
            float a = (x_ - pad_) / (width_ / 2.f + kBallR) * 1.05f;
            vx_ = speed_ * std::sin(a);
            vy_ = -speed_ * std::cos(a);
            sound_play(440, 15);
        }
        if (y_ > kField + kBallR) {
            lives_--;
            show_lives();
            sound_play(220, 120);
            if (!lives_) host->game_over("Game over"); else serve();
        }
        if (!left_) { wave_++; fill(); serve(); host->dirty({0, 0, kField, kField}); sound_play(1047, 160); }
    }
    void mark() override {
        host->moved(ball_, {(int)x_ - kBallR, (int)y_ - kBallR, 2 * kBallR, 2 * kBallR});
        host->moved(shown_, {(int)pad_ - width_ / 2, kPadY, width_, kPadH});
    }
    void draw(Painter &p) override {
        p.rect(0, 0, kField, kField, kBack);
        for (int r = 0; r < kMaxRows; r++) for (int c = 0; c < kCols; c++)
            if (brick_[r][c]) {
                p.rect(c * kBw + 1, kTop + r * kBh + 1, kBw - 2, kBh - 2, kRows[r], 3);
                if (brick_[r][c] > 1) p.rect(c * kBw + 5, kTop + r * kBh + 5, kBw - 10, 4, 0xFFFFFF, 2);  // needs two hits
            }
        p.rect((int)pad_ - width_ / 2, kPadY, width_, kPadH, kPad, 4);
        p.rect((int)x_ - kBallR, (int)y_ - kBallR, 2 * kBallR, 2 * kBallR, kBall, kBallR);
    }

private:
    void show_lives() { std::string s; for (int i = 0; i < lives_; i++) s += ICON_HEART; host->status(s); }
    void fill() {
        int rows = LV_MIN(4 + level_ + wave_ / 2, kMaxRows);
        memset(brick_, 0, sizeof brick_);
        for (int r = 0; r < rows; r++) for (int c = 0; c < kCols; c++) brick_[r][c] = r == 0 && level_ + wave_ > 1 ? 2 : 1;
        left_ = rows * kCols;
    }
    void serve() {
        static const float base[] = {2.3f, 2.8f, 3.4f};
        speed_ = LV_MIN(base[level_] + wave_ * 0.25f, 4.6f);
        launched_ = false;
        wait_ = 0;
        x_ = pad_;
        y_ = kPadY - kBallR - 1;
        vx_ = speed_ * 0.35f * (host->random(2) ? 1 : -1);
        vy_ = -speed_ * 0.94f;
    }
    bool walls_x() {
        if (x_ >= kBallR && x_ <= kField - kBallR) return false;
        x_ = x_ < kBallR ? kBallR : kField - kBallR;
        vx_ = -vx_;
        sound_play(330, 10);
        return true;
    }
    bool hit_brick(bool sideways) {
        for (int dy : {-kBallR + 1, kBallR - 1}) for (int dx : {-kBallR + 1, kBallR - 1}) {
            int c = (int)(x_ + dx) / kBw, r = ((int)(y_ + dy) - kTop) / kBh;
            if ((int)(y_ + dy) < kTop || r >= kMaxRows || c < 0 || c >= kCols || !brick_[r][c]) continue;
            if (!--brick_[r][c]) left_--;
            points_ += (kMaxRows - r) * (wave_ + 1);
            host->score(points_);
            host->dirty({c * kBw, kTop + r * kBh, kBw, kBh});
            sound_play(600 + (kMaxRows - r) * 60, 22);
            if (sideways) { x_ -= vx_ / 2; vx_ = -vx_; } else { y_ -= vy_ / 2; vy_ = -vy_; }
            return true;
        }
        return false;
    }
    uint8_t brick_[kMaxRows][kCols] = {};
    float x_ = 0, y_ = 0, vx_ = 0, vy_ = 0, speed_ = 3, pad_ = 120;
    int level_ = 1, width_ = 50, lives_ = 3, points_ = 0, wave_ = 0, left_ = 0, wait_ = 0;
    bool launched_ = false;
    Rect ball_, shown_;
};

void preview(Painter &p) {
    p.rect(0, 0, 104, 64, kBack);
    for (int r = 0; r < 3; r++) for (int c = 0; c < 5; c++)
        if (!(r == 2 && (c == 1 || c == 2)) && !(r == 1 && c == 2)) p.rect(c * 20 + 3, 6 + r * 9, 18, 7, kRows[r + 1], 2);
    p.circle(56, 38, 4, kBall);
    p.rect(40, 53, 32, 6, kPad, 3);
}
}  // namespace

const Info kBreakout = {"breakout", "Breakout", "Drag to move the paddle, tap to launch the ball.", "Drag to move", [] { return std::unique_ptr<Game>(new Breakout); }, preview};
}  // namespace pos::games
