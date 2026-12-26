#include "engine.h"

namespace pos::games {
namespace {
constexpr int kCell = 16, kN = kField / kCell;
constexpr uint32_t kGround = 0x16243A, kCheck = 0x1A2A43, kBody = 0x2FCB8E, kHead = 0x6BF0B8, kFood = 0xFF8A3D;

class Snake final : public Game {
public:
    void start(int level) override {
        level_ = level;
        len_ = 4;
        for (int i = 0; i < len_; i++) at(i) = (int16_t)(7 * kN + 5 - i);
        dx_ = 1; dy_ = 0;
        queued_ = 0;
        wait_ = eaten_ = 0;
        place_food();
    }
    void swipe(Swipe s) override {
        // Two turns can be queued, so a quick U-turn is not lost.
        if (queued_ < 2) queue_[queued_++] = s;
    }
    void step() override {
        static const int period[] = {13, 10, 7};
        if (++wait_ < period[level_] - LV_MIN(eaten_ / 8, 3)) return;
        wait_ = 0;
        if (queued_) {
            static const int8_t d[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
            const int8_t *n = d[(int)queue_[0]];
            queue_[0] = queue_[1];
            queued_--;
            if (n[0] != -dx_ || n[1] != -dy_) { dx_ = n[0]; dy_ = n[1]; }
        }
        int x = at(0) % kN + dx_, y = at(0) / kN + dy_;
        if (x < 0 || y < 0 || x >= kN || y >= kN) {
            if (level_) { host->game_over("You hit the wall"); return; }
            x = (x + kN) % kN;
            y = (y + kN) % kN;
        }
        int next = y * kN + x;
        bool eat = next == food_;
        for (int i = 0; i < len_ - (eat ? 0 : 1); i++) if (at(i) == next) { host->game_over("You bit yourself"); return; }
        cell(at(len_ - 1));
        cell(at(len_ - 2));
        if (eat) len_++;
        head_ = (head_ + kN * kN - 1) % (kN * kN);
        at(0) = (int16_t)next;
        cell(at(0));
        cell(at(1));
        if (!eat) return;
        host->score(++eaten_);
        sound_play(660 + eaten_ % 8 * 40, 40);
        if (len_ >= kN * kN) { host->game_over("The field is full"); return; }
        place_food();
        cell(food_);
    }
    void mark() override {}
    void draw(Painter &p) override {
        p.rect(0, 0, kField, kField, kGround);
        for (int y = 0; y < kN; y++) for (int x = y & 1; x < kN; x += 2) p.rect(x * kCell, y * kCell, kCell, kCell, kCheck);
        int fx = food_ % kN * kCell, fy = food_ / kN * kCell;
        p.rect(fx + 3, fy + 4, 10, 10, kFood, 4);
        p.rect(fx + 8, fy + 1, 4, 4, 0x9BE36B, 1);
        for (int i = len_ - 1; i >= 0; i--) {
            int a = at(i), b = i ? at(i - 1) : a;
            int ax = a % kN, ay = a / kN, bx = b % kN, by = b / kN;
            if (LV_ABS(ax - bx) + LV_ABS(ay - by) > 1) { bx = ax; by = ay; }  // wrapped around the edge
            p.rect(LV_MIN(ax, bx) * kCell + 2, LV_MIN(ay, by) * kCell + 2, ax == bx ? 12 : 28, ay == by ? 12 : 28, kBody, 5);
        }
        int hx = at(0) % kN * kCell, hy = at(0) / kN * kCell;
        p.rect(hx + 1, hy + 1, 14, 14, kHead, 5);
        // Eyes look where the snake goes.
        int cx = hx + 8 + dx_ * 3, cy = hy + 8 + dy_ * 3;
        for (int s : {-1, 1}) p.rect(cx + dy_ * 3 * s - 1, cy + dx_ * 3 * s - 1, 3, 3, 0x0B1D16, 1);
    }

private:
    int16_t &at(int i) { return body_[(head_ + i) % (kN * kN)]; }
    void cell(int c) { host->dirty({c % kN * kCell, c / kN * kCell, kCell, kCell}); }
    void place_food() {
        int free = host->random(kN * kN - len_);
        for (int c = 0; c < kN * kN; c++) {
            bool used = false;
            for (int i = 0; i < len_ && !used; i++) used = at(i) == c;
            if (!used && free-- == 0) { food_ = c; return; }
        }
    }
    int16_t body_[kN * kN] = {};
    int head_ = 0, len_ = 0, dx_ = 1, dy_ = 0, food_ = 0, wait_ = 0, eaten_ = 0, level_ = 1, queued_ = 0;
    Swipe queue_[2] = {};
};

void preview(Painter &p) {
    p.rect(0, 0, 104, 64, kGround);
    for (int y = 0; y < 4; y++) for (int x = y & 1; x < 7; x += 2) p.rect(x * 16, y * 16, 16, 16, kCheck);
    p.rect(18, 34, 44, 12, kBody, 5);
    p.rect(50, 18, 12, 28, kBody, 5);
    p.rect(50, 18, 28, 12, kBody, 5);
    p.rect(65, 17, 14, 14, kHead, 5);
    p.rect(73, 20, 3, 3, 0x0B1D16, 1);
    p.rect(73, 25, 3, 3, 0x0B1D16, 1);
    p.rect(87, 20, 10, 10, kFood, 4);
}
}  // namespace

const Info kSnake = {"snake", "Snake", "Swipe anywhere to turn. On Easy you can cross the edges.", "Swipe to turn", [] { return std::unique_ptr<Game>(new Snake); }, preview};
}  // namespace pos::games
