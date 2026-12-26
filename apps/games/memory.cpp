#include "engine.h"

namespace pos::games {
namespace {
constexpr uint32_t kTable = 0x1D2B26, kBack = 0x3E7A64, kBackIn = 0x4E947A, kFace = 0xF4F1E8, kDone = 0x2A4038;
constexpr int kSeconds = 90;
struct Face { const char *glyph; uint32_t rgb; };
const Face kFaces[10] = {{ICON_STAR, 0xE39A00}, {ICON_HEART, 0xE5484D}, {ICON_MOON, 0x4B5BD6}, {ICON_ZAP, 0xF76B15}, {ICON_MUSIC, 0x8E4EC6},
                         {ICON_PLANE, 0x0091C7}, {ICON_SUN, 0xD98200}, {ICON_CAMERA, 0x5A6272}, {ICON_KEY_ROUND, 0x9A6A28}, {ICON_FLASK_CONICAL, 0x1D8A55}};

class Memory final : public Game {
public:
    void start(int level) override {
        cols_ = level == 0 ? 3 : 4;
        rows_ = level == 2 ? 5 : 4;
        n_ = cols_ * rows_;
        for (int i = 0; i < n_; i++) { card_[i] = i / 2; state_[i] = Hidden; }
        for (int i = n_ - 1; i > 0; i--) { int k = host->random(i + 1); std::swap(card_[i], card_[k]); }
        first_ = second_ = -1;
        found_ = wait_ = steps_ = 0;
        show_time();
    }
    void press(int x, int y) override {
        if (x < 0 || y < 0 || x >= kField || y >= kField || found_ * 2 == n_) return;
        if (wait_) settle();  // an impatient tap turns the wrong pair back at once
        int i = y * rows_ / kField * cols_ + x * cols_ / kField;
        if (state_[i] != Hidden) return;
        state_[i] = Open;
        redraw(i);
        sound_play(520, 18);
        if (first_ < 0) { first_ = i; return; }
        second_ = i;
        if (card_[first_] == card_[i]) {
            state_[first_] = state_[i] = Found;
            redraw(first_);
            first_ = second_ = -1;
            host->score(++found_ * 10);
            sound_play(880, 80);
            if (found_ * 2 == n_) wait_ = 40;
        } else wait_ = 50;
    }
    void step() override {
        if (found_ * 2 == n_) {
            if (--wait_ > 0) return;
            host->score(found_ * 10 + left());  // the seconds left are a bonus
            host->game_over("All pairs found");
            return;
        }
        if (wait_ && --wait_ == 0) settle();
        if (++steps_ % (1000 / kStep) == 0) show_time();
        if (!left()) host->game_over("Time is over");
    }
    void mark() override {}
    void draw(Painter &p) override {
        p.rect(0, 0, kField, kField, kTable);
        int w = kField / cols_, h = kField / rows_;
        for (int i = 0; i < n_; i++) {
            int x = i % cols_ * w, y = i / cols_ * h;
            if (!p.visible(x, y, w, h)) continue;
            const Face &f = kFaces[card_[i]];
            if (state_[i] == Hidden) {
                p.rect(x + 3, y + 3, w - 6, h - 6, kBack, 8);
                p.rect(x + 9, y + 9, w - 18, h - 18, kBackIn, 5);
            } else {
                p.rect(x + 3, y + 3, w - 6, h - 6, state_[i] == Found ? kDone : kFace, 8);
                p.glyph(f.glyph, x + w / 2, y + h / 2, f.rgb);
            }
        }
    }

private:
    enum { Hidden, Open, Found };
    int left() const { int s = kSeconds - steps_ * kStep / 1000; return s > 0 ? s : 0; }
    void show_time() { host->status(format("%d:%02d", left() / 60, left() % 60)); }
    void redraw(int i) { int w = kField / cols_, h = kField / rows_; host->dirty({i % cols_ * w, i / cols_ * h, w, h}); }
    void settle() {
        wait_ = 0;
        for (int i : {first_, second_}) if (i >= 0 && state_[i] == Open) { state_[i] = Hidden; redraw(i); }
        first_ = second_ = -1;
    }
    int cols_ = 4, rows_ = 4, n_ = 16, first_ = -1, second_ = -1, found_ = 0, wait_ = 0, steps_ = 0;
    uint8_t card_[20] = {}, state_[20] = {};
};

void preview(Painter &p) {
    p.rect(0, 0, 104, 64, kTable);
    for (int i = 0; i < 3; i++) {
        int x = 6 + i * 32;
        p.rect(x, 12, 28, 40, i == 1 ? kBack : kFace, 6);
        if (i == 1) p.rect(x + 5, 17, 18, 30, kBackIn, 4);
        else p.glyph(ICON_STAR, x + 14, 32, 0xE39A00);
    }
}
}  // namespace

const Info kMemory = {"memory", "Memory", "Tap two cards to find a pair. 90 seconds, spare time counts.", "Find the pairs", [] { return std::unique_ptr<Game>(new Memory); }, preview};
}  // namespace pos::games
