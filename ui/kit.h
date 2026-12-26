// PocketOS UI kit: design tokens and the components every screen is built from.
// Sizes assume the 2.8" panel (143 ppi): the smallest touch target is 36 px (6.4 mm).
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "icons.h"
#include "lvgl.h"

extern "C" {
LV_FONT_DECLARE(pos_font_12);
LV_FONT_DECLARE(pos_font_14);
LV_FONT_DECLARE(pos_font_14m);
LV_FONT_DECLARE(pos_font_17);
LV_FONT_DECLARE(pos_font_24);
LV_FONT_DECLARE(pos_font_52);
LV_FONT_DECLARE(pos_mono_11);
LV_FONT_DECLARE(pos_icons_16);
LV_FONT_DECLARE(pos_icons_20);
LV_FONT_DECLARE(pos_icons_28);
LV_IMAGE_DECLARE(logo_20);
LV_IMAGE_DECLARE(logo_84);
LV_IMAGE_DECLARE(wall_dusk);
LV_IMAGE_DECLARE(wall_tide);
LV_IMAGE_DECLARE(wall_ember);
}

namespace pos::ui {

struct Palette {
    lv_color_t bg, surface, raised, line, text, muted, accent, on_accent, ok, warn, danger, info;
};
const Palette &pal();
void load_theme();  // reads the settings "theme" and "accent"; open screens must be rebuilt

struct AccentChoice { const char *name; uint32_t rgb; };
extern const AccentChoice kAccents[6];
inline constexpr int kGap = 8, kPad = 10, kRadius = 10, kStatusH = 24, kHeaderH = 40, kNavH = 12;
enum class Font { Small, Body, Medium, Title, Big, Clock, Mono };
const lv_font_t *font(Font f);
using Fn = std::function<void()>;
// ---- basics ----
lv_obj_t *box(lv_obj_t *parent);                                 // invisible container, no scroll
lv_obj_t *column(lv_obj_t *parent, int gap = kGap);              // full width, height of its content
lv_obj_t *line(lv_obj_t *parent, int gap = kGap);                // horizontal flex, centred vertically
lv_obj_t *card(lv_obj_t *parent);                                // padded surface, vertical flex
lv_obj_t *label(lv_obj_t *parent, const std::string &text, Font f = Font::Body);
lv_obj_t *muted(lv_obj_t *parent, const std::string &text, Font f = Font::Small);
lv_obj_t *icon(lv_obj_t *parent, const char *glyph, int size = 20);  // 16, 20 or 28
void set_text(lv_obj_t *label, const std::string &text);         // skips the redraw when unchanged
void color(lv_obj_t *label, lv_color_t c);
void grow(lv_obj_t *obj);
void one_line(lv_obj_t *label);                                  // ellipsis instead of wrapping
void on_click(lv_obj_t *obj, Fn fn);
void on_event(lv_obj_t *obj, lv_event_code_t code, std::function<void(lv_event_t *)> fn);
void pressable(lv_obj_t *obj);                                   // pressed feedback
const char *icon_by_name(const std::string &name, const char *fallback = ICON_APP_WINDOW);
lv_color_t parse_color(const std::string &hex, lv_color_t fallback);
// ---- controls ----
enum class Btn { Normal, Primary, Danger, Ghost };
lv_obj_t *button(lv_obj_t *parent, const std::string &text, Fn fn, Btn kind = Btn::Normal, const char *glyph = nullptr);
lv_obj_t *icon_button(lv_obj_t *parent, const char *glyph, Fn fn, int size = 36);
void set_enabled(lv_obj_t *obj, bool on);
// Settings-style row. `value` is optional; a chevron appears when `fn` is set.
struct Row { lv_obj_t *obj, *title, *sub, *value; };
Row row(lv_obj_t *parent, const char *glyph, const std::string &title, const std::string &sub = "", const std::string &value = "", Fn fn = nullptr, lv_color_t tint = lv_color_hex(0));
lv_obj_t *toggle_row(lv_obj_t *parent, const char *glyph, const std::string &title, const std::string &sub, bool on, std::function<void(bool)> fn);
lv_obj_t *slider_row(lv_obj_t *parent, const char *glyph, const std::string &title, int min, int max, int value, const char *unit, std::function<void(int value, bool released)> fn);
lv_obj_t *slider(lv_obj_t *parent, int min, int max, int value, std::function<void(int, bool)> fn);
lv_obj_t *section(lv_obj_t *parent, const std::string &title);
// Segmented control; returns the container. The callback gets the chosen index.
lv_obj_t *segments(lv_obj_t *parent, const std::vector<std::string> &names, int selected, std::function<void(int)> fn);
lv_obj_t *dot(lv_obj_t *parent, lv_color_t c);
lv_obj_t *chip(lv_obj_t *parent, const std::string &text, lv_color_t c);
lv_obj_t *spinner(lv_obj_t *parent, int size = 20);
lv_obj_t *progress(lv_obj_t *parent, int value, lv_color_t c);
// Centred message for empty, offline and error states, with an optional action.
lv_obj_t *empty_state(lv_obj_t *parent, const char *glyph, const std::string &title, const std::string &text, const std::string &action = "", Fn fn = nullptr);
// Coloured rounded tile with a glyph, as used for app icons.
lv_obj_t *app_tile(lv_obj_t *parent, const char *glyph, lv_color_t c, int size = 48);
struct Gauge { lv_obj_t *obj, *arc, *value; };
Gauge gauge(lv_obj_t *parent, const std::string &name, lv_color_t c, int size = 66);
void set_gauge(Gauge &g, double percent, bool valid);
// Fixed-capacity history plot. NAN marks a gap.
class Spark {
public:
    void build(lv_obj_t *parent, int height, lv_color_t c, bool grid = false);
    void set(const std::vector<float> &values, float max);
    lv_obj_t *obj = nullptr;
private:
    std::vector<float> v_;
    float max_ = 100;
    lv_color_t c_{};
    bool grid_ = false;
    static void draw(lv_event_t *e);
};
// ---- overlays ----
void toast(const std::string &text, const char *glyph = nullptr);
void confirm(const std::string &title, const std::string &text, const std::string &action, Btn kind, Fn yes, Fn no = nullptr);
void alert(const std::string &title, const std::string &text);
void choose(const std::string &title, const std::vector<std::string> &options, int selected, std::function<void(int)> fn);
struct InputOptions { std::string title, value, placeholder, action = "Done"; bool password = false, multiline = false, numeric = false; size_t max = 512; };
// Full-screen text entry with the on-screen keyboard.
void input(const InputOptions &o, std::function<void(const std::string &)> done);
bool overlay_open();
bool close_overlay();  // true when something was closed
// Asks before a long text the user is writing is lost. Returns false when there
// is none; otherwise `then` runs after the user chose to discard it.
bool ask_unsaved(Fn then = nullptr);
bool inject_text(const char *text, bool backspace = false);  // host keyboard, simulator only

}  // namespace pos::ui
