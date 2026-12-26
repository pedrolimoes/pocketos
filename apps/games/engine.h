// Small game engine. A game is pure logic on a 240x240 field: step() runs at a
// fixed rate, mark() reports what moved, and only those rectangles are redrawn,
// because sending a full frame over SPI takes a large part of the frame time.
#pragma once
#include <memory>
#include <string>

#include "../apps.h"

namespace pos::games {

inline constexpr int kField = 240;     // logical width and height
inline constexpr int kStep = 16;       // ms per step()

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool operator==(const Rect &o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
    bool hits(const Rect &o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
};

// Pixel art: one character per pixel, looked up in a palette; space is transparent.
struct Swatch { char key; uint32_t rgb; };
class Sprite {
public:
    Sprite(int w, int h, int scale, const char *pixels, std::initializer_list<Swatch> palette);
    int w, h;
    const lv_image_dsc_t *image() const { return &dsc_; }
private:
    std::vector<uint8_t> data_;
    lv_image_dsc_t dsc_{};
};

// Draws in field coordinates and skips what lies outside the area being refreshed.
class Painter {
public:
    Painter(lv_layer_t *layer, int ox, int oy) : l_(layer), ox_(ox), oy_(oy), clip_(layer->_clip_area) {}
    void rect(int x, int y, int w, int h, uint32_t rgb, int radius = 0);
    void circle(int cx, int cy, int r, uint32_t rgb) { rect(cx - r, cy - r, 2 * r, 2 * r, rgb, r); }
    void sprite(const Sprite &s, int x, int y);
    void glyph(const char *icon, int cx, int cy, uint32_t rgb);  // 28 px icon, centred
    bool visible(int x, int y, int w, int h) const;
private:
    lv_layer_t *l_;
    int ox_, oy_;
    lv_area_t clip_;
};

enum class Swipe { Left, Right, Up, Down };

// What a game may ask from the screen that runs it.
class Host {
public:
    virtual ~Host() = default;
    virtual void dirty(const Rect &r) = 0;          // redraw this part of the field
    virtual void moved(Rect &shown, const Rect &now) = 0;  // redraw both places and remember
    virtual void score(int value) = 0;
    virtual void status(const std::string &text) = 0;      // lives or time, next to the score
    virtual void game_over(const char *title) = 0;
    virtual int random(int n) = 0;                  // 0 .. n-1
};

class Game {
public:
    virtual ~Game() = default;
    virtual void start(int level) = 0;  // 0 easy, 1 normal, 2 hard
    virtual void step() = 0;
    virtual void mark() = 0;            // once per frame, after the steps
    virtual void draw(Painter &p) = 0;
    // Touch in field coordinates; the finger may be outside the field.
    virtual void press(int, int) {}
    virtual void drag(int, int) {}
    virtual void release() {}
    virtual void swipe(Swipe) {}
    Host *host = nullptr;
};

struct Info {
    const char *id, *name;
    const char *how;       // one line on the start card
    const char *hint;      // short reminder while playing
    std::unique_ptr<Game> (*create)();
    void (*preview)(Painter &p);  // 104 x 64
};
extern const Info kSnake, kPong, kBreakout, kSkyHop, kRooftop, kMemory;
inline const Info *const kGames[] = {&kSnake, &kPong, &kBreakout, &kSkyHop, &kRooftop, &kMemory};

inline const char *const kLevels[] = {"Easy", "Normal", "Hard"};
struct Record { int best[3] = {0, 0, 0}; int level = 1; int plays = 0; };
Record &record(const Info &g);
bool save_records();
void reset_records();
int records_version();  // changes whenever something was saved

ScreenPtr game_screen(const Info &g);

}  // namespace pos::games
