#include <cmath>

#include "engine.h"

namespace pos::games {
namespace {
constexpr uint32_t kTable = 0x1B1436, kLine = 0x35296A, kYou = 0xFF8A3D, kAi = 0x7FA8FF, kBall = 0xF7F4FF;
constexpr int kBallSize = 10, kPadH = 9, kYouY = 224, kAiY = 7;

std::string hearts(int n) { std::string s; for (int i = 0; i < n; i++) s += ICON_HEART; return s; }

class Pong final : public Game {
public:
    void start(int level) override {
        level_ = level;
        width_ = level == 0 ? 60 : level == 1 ? 50 : 42;
        lives_ = 3;
        points_ = 0;
        you_ = ai_ = kField / 2.f;
        host->status(hearts(lives_));
        serve();
    }
    void press(int x, int) override { drag(x, 0); }
    void drag(int x, int) override { you_ = LV_CLAMP(width_ / 2, x, kField - width_ / 2); }
    void step() override {
        static const float ai_speed[] = {1.3f, 1.9f, 2.7f};
        // The computer aims only while the ball comes its way, and never perfectly.
        float target = vy_ < 0 ? x_ + aim_ : kField / 2.f, d = target - ai_, s = ai_speed[level_];
        ai_ += d > s ? s : d < -s ? -s : d;
        ai_ = LV_CLAMP(width_ / 2.f, ai_, kField - width_ / 2.f);
        if (wait_ > 0) { wait_--; return; }
        x_ += vx_;
        y_ += vy_;
        const float r = kBallSize / 2.f;
        if (x_ < r || x_ > kField - r) { x_ = x_ < r ? r : kField - r; vx_ = -vx_; sound_play(330, 12); }
        if (vy_ > 0 && y_ + r >= kYouY && y_ - r < kYouY + kPadH && std::fabs(x_ - you_) < width_ / 2 + r) {
            bounce(you_, -1);
            host->score(++points_);
            aim_ = (float)(host->random(width_) - width_ / 2);
        } else if (vy_ < 0 && y_ - r <= kAiY + kPadH && y_ + r > kAiY && std::fabs(x_ - ai_) < width_ / 2 + r) bounce(ai_, 1);
        if (y_ < -r) { points_ += 5; host->score(points_); sound_play(880, 90); serve(); }
        else if (y_ > kField + r) {
            host->status(hearts(--lives_));
            sound_play(220, 120);
            if (!lives_) host->game_over("Game over"); else serve();
        }
    }
    void mark() override {
        host->moved(ball_, {(int)x_ - kBallSize / 2, (int)y_ - kBallSize / 2, kBallSize, kBallSize});
        host->moved(pad_you_, {(int)you_ - width_ / 2, kYouY, width_, kPadH});
        host->moved(pad_ai_, {(int)ai_ - width_ / 2, kAiY, width_, kPadH});
    }
    void draw(Painter &p) override {
        p.rect(0, 0, kField, kField, kTable);
        for (int x = 4; x < kField; x += 20) p.rect(x, kField / 2 - 2, 12, 3, kLine, 1);
        p.rect((int)you_ - width_ / 2, kYouY, width_, kPadH, kYou, 4);
        p.rect((int)ai_ - width_ / 2, kAiY, width_, kPadH, kAi, 4);
        p.rect((int)x_ - kBallSize / 2, (int)y_ - kBallSize / 2, kBallSize, kBallSize, kBall, kBallSize / 2);
    }

private:
    void serve() {
        static const float speed[] = {2.1f, 2.6f, 3.1f};
        x_ = y_ = kField / 2.f;
        vy_ = speed[level_];
        vx_ = (host->random(100) - 50) / 100.f;
        wait_ = 45;
        aim_ = 0;
    }
    void bounce(float pad, int dir) {
        float v = LV_MIN(std::fabs(vy_) * 1.04f, 5.f);
        vy_ = v * dir;
        vx_ = (x_ - pad) / (width_ / 2.f) * v * 0.9f;  // the edge of the paddle gives the angle
        sound_play(dir < 0 ? 520 : 420, 18);
    }
    float x_ = 0, y_ = 0, vx_ = 0, vy_ = 0, you_ = 120, ai_ = 120, aim_ = 0;
    int level_ = 1, width_ = 50, lives_ = 3, points_ = 0, wait_ = 0;
    Rect ball_, pad_you_, pad_ai_;
};

void preview(Painter &p) {
    p.rect(0, 0, 104, 64, kTable);
    for (int x = 4; x < 104; x += 16) p.rect(x, 31, 10, 2, kLine, 1);
    p.rect(20, 6, 34, 7, kAi, 3);
    p.rect(54, 51, 34, 7, kYou, 3);
    p.circle(62, 40, 5, kBall);
}
}  // namespace

const Info kPong = {"pong", "Pong", "Drag anywhere to move your paddle. Three misses end the match.", "Drag to move", [] { return std::unique_ptr<Game>(new Pong); }, preview};
}  // namespace pos::games
