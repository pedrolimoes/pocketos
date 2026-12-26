#include "kit.h"

#include <cmath>
#include <cstring>
#include <memory>

#include "pos/os.h"

namespace pos::ui {

// ---- theme ----
const AccentChoice kAccents[6] = {{"Orange", 0xFF8A1E}, {"Coral", 0xFF6B5E}, {"Yellow", 0xF6C445}, {"Green", 0x4CCB7A}, {"Cyan", 0x3CC4DB}, {"Violet", 0x9C85FF}};
static Palette g_pal;
static lv_style_t st_card, st_pressed, st_disabled, st_scroll;
const Palette &pal() { return g_pal; }

static lv_color_t hex(uint32_t v) { return lv_color_hex(v); }

void load_theme() {
    std::string t = settings::get("theme", "dark");
    int a = settings::get_int("accent", 0);
    if (a < 0 || a >= 6) a = 0;
    lv_color_t accent = hex(kAccents[a].rgb), on = hex(0x1B0F02);
    if (t == "light") {
        g_pal = {hex(0xEEF0F4), hex(0xFFFFFF), hex(0xE2E5EB), hex(0xCDD2DB), hex(0x15181E), hex(0x5C6470), lv_color_darken(accent, 40), hex(0xFFFFFF), hex(0x178347), hex(0x9A6A00), hex(0xC8322B), hex(0x1D6FC4)};
    } else if (t == "black") {
        g_pal = {hex(0x000000), hex(0x0E1014), hex(0x1B1E25), hex(0x2A2E37), hex(0xF5F6F8), hex(0x9BA2AF), accent, on, hex(0x3DD07F), hex(0xF6C445), hex(0xFF6259), hex(0x4AA8FF)};
    } else {
        g_pal = {hex(0x0B0D12), hex(0x171A22), hex(0x242833), hex(0x323846), hex(0xF5F6F8), hex(0xA0A7B5), accent, on, hex(0x3DD07F), hex(0xF6C445), hex(0xFF6259), hex(0x4AA8FF)};
    }
    static bool once = false;
    for (auto *s : {&st_card, &st_pressed, &st_disabled, &st_scroll}) { if (once) lv_style_reset(s); else lv_style_init(s); }
    once = true;
    lv_style_set_bg_color(&st_card, g_pal.surface);
    lv_style_set_bg_opa(&st_card, LV_OPA_COVER);
    lv_style_set_radius(&st_card, kRadius);
    lv_style_set_pad_all(&st_card, kPad);
    lv_style_set_bg_color(&st_pressed, g_pal.line);
    lv_style_set_bg_opa(&st_pressed, LV_OPA_COVER);
    lv_style_set_opa(&st_disabled, LV_OPA_40);
    lv_style_set_bg_color(&st_scroll, g_pal.muted);
    lv_style_set_bg_opa(&st_scroll, LV_OPA_50);
    lv_style_set_width(&st_scroll, 3);
    lv_style_set_radius(&st_scroll, 2);
    lv_style_set_pad_right(&st_scroll, 2);
}

const lv_font_t *font(Font f) {
    switch (f) {
        case Font::Small: return &pos_font_12;
        case Font::Body: return &pos_font_14;
        case Font::Medium: return &pos_font_14m;
        case Font::Title: return &pos_font_17;
        case Font::Big: return &pos_font_24;
        case Font::Clock: return &pos_font_52;
        case Font::Mono: return &pos_mono_11;
    }
    return &pos_font_14;
}

// ---- events ----
namespace {
struct Handler { lv_event_code_t code; std::function<void(lv_event_t *)> fn; };
}

void on_event(lv_obj_t *o, lv_event_code_t code, std::function<void(lv_event_t *)> fn) {
    auto *h = new std::shared_ptr<Handler>(new Handler{code, std::move(fn)});
    lv_obj_add_event_cb(o, [](lv_event_t *e) {
        auto *h = (std::shared_ptr<Handler> *)lv_event_get_user_data(e);
        lv_event_code_t c = lv_event_get_code(e);
        if (c == LV_EVENT_DELETE && lv_event_get_target(e) == lv_event_get_current_target(e)) {
            if ((*h)->code == LV_EVENT_DELETE) (*h)->fn(e);
            delete h;
        } else if (c == (*h)->code) {
            auto keep = *h;  // the handler may delete its own widget
            keep->fn(e);
        }
    }, LV_EVENT_ALL, h);
}

// LVGL reports a click even when the finger slid far away before lifting.
static bool lifted_outside(lv_obj_t *o) {
    lv_indev_t *in = lv_indev_active();
    if (!in || lv_indev_get_type(in) != LV_INDEV_TYPE_POINTER) return false;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    constexpr int kSlack = 14;
    return p.x < a.x1 - kSlack || p.x > a.x2 + kSlack || p.y < a.y1 - kSlack || p.y > a.y2 + kSlack;
}
void on_click(lv_obj_t *o, Fn fn) {
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    on_event(o, LV_EVENT_CLICKED, [o, fn](lv_event_t *) {
        if (lifted_outside(o)) return;
        auto run = fn;  // the callback may delete the widget that owns it
        sound_tap();
        run();
    });
}

void pressable(lv_obj_t *o) {
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_style(o, &st_pressed, LV_STATE_PRESSED);
}

// ---- basics ----
lv_obj_t *box(lv_obj_t *p) {
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(o, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    return o;
}
lv_obj_t *column(lv_obj_t *p, int gap) {
    lv_obj_t *o = box(p);
    lv_obj_set_width(o, lv_pct(100));
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(o, gap, 0);
    return o;
}
lv_obj_t *line(lv_obj_t *p, int gap) {
    lv_obj_t *o = box(p);
    lv_obj_set_width(o, lv_pct(100));
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(o, gap, 0);
    return o;
}
lv_obj_t *card(lv_obj_t *p) {
    lv_obj_t *o = column(p, 6);
    lv_obj_add_style(o, &st_card, 0);
    return o;
}
lv_obj_t *label(lv_obj_t *p, const std::string &t, Font f) {
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_text(l, t.c_str());
    lv_obj_set_style_text_font(l, font(f), 0);
    return l;
}
lv_obj_t *muted(lv_obj_t *p, const std::string &t, Font f) {
    lv_obj_t *l = label(p, t, f);
    color(l, g_pal.muted);
    return l;
}
lv_obj_t *icon(lv_obj_t *p, const char *g, int size) {
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_text(l, g);
    lv_obj_set_style_text_font(l, size <= 16 ? &pos_icons_16 : size <= 20 ? &pos_icons_20 : &pos_icons_28, 0);
    return l;
}
void set_text(lv_obj_t *l, const std::string &t) {
    if (t != lv_label_get_text(l)) lv_label_set_text(l, t.c_str());
}
void color(lv_obj_t *l, lv_color_t c) { lv_obj_set_style_text_color(l, c, 0); }
void grow(lv_obj_t *o) { lv_obj_set_flex_grow(o, 1); }
void one_line(lv_obj_t *l) {
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(l, lv_font_get_line_height(lv_obj_get_style_text_font(l, LV_PART_MAIN)));
}

const char *icon_by_name(const std::string &n, const char *fb) {
    for (auto &i : kIconNames) if (n == i.name) return i.glyph;
    return fb;
}
lv_color_t parse_color(const std::string &h, lv_color_t fb) {
    if (h.size() != 7 || h[0] != '#') return fb;
    char *end;
    unsigned long v = strtoul(h.c_str() + 1, &end, 16);
    return *end ? fb : lv_color_hex(v);
}

// ---- controls ----
lv_obj_t *button(lv_obj_t *p, const std::string &t, Fn fn, Btn kind, const char *glyph) {
    lv_obj_t *b = line(p, 6);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 38);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_radius(b, kRadius, 0);
    lv_obj_set_style_pad_hor(b, 12, 0);
    lv_color_t bg = kind == Btn::Primary ? g_pal.accent : kind == Btn::Danger ? lv_color_mix(g_pal.danger, g_pal.surface, 56) : g_pal.raised;
    lv_color_t fg = kind == Btn::Primary ? g_pal.on_accent : kind == Btn::Danger ? g_pal.danger : g_pal.text;
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_bg_opa(b, kind == Btn::Ghost ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(b, fg, 0);
    if (kind == Btn::Primary) {
        lv_obj_set_style_bg_color(b, lv_color_darken(bg, 50), LV_STATE_PRESSED);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    } else {
        pressable(b);
        lv_obj_set_style_bg_color(b, g_pal.line, LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    }
    lv_obj_add_style(b, &st_disabled, LV_STATE_DISABLED);
    if (glyph) icon(b, glyph, 16);
    if (!t.empty()) label(b, t, Font::Medium);
    if (fn) on_click(b, std::move(fn));
    return b;
}

lv_obj_t *icon_button(lv_obj_t *p, const char *glyph, Fn fn, int size) {
    lv_obj_t *b = button(p, "", std::move(fn), Btn::Ghost);
    lv_obj_set_size(b, size, size);
    lv_obj_set_style_pad_all(b, 0, 0);
    icon(b, glyph, 20);
    return b;
}

void set_enabled(lv_obj_t *o, bool on) {
    if (on) lv_obj_remove_state(o, LV_STATE_DISABLED); else lv_obj_add_state(o, LV_STATE_DISABLED);
}

Row row(lv_obj_t *p, const char *glyph, const std::string &title, const std::string &sub, const std::string &value, Fn fn, lv_color_t tint) {
    Row r{};
    r.obj = line(p, 10);
    lv_obj_add_style(r.obj, &st_card, 0);
    lv_obj_set_style_pad_ver(r.obj, 6, 0);
    // LVGL cannot centre a content-sized track inside min_height, so single-line rows get a fixed height.
    if (sub.empty()) lv_obj_set_height(r.obj, 42);
    lv_obj_add_style(r.obj, &st_disabled, LV_STATE_DISABLED);
    if (glyph) {
        lv_obj_t *i = icon(r.obj, glyph, 20);
        if (!lv_color_eq(tint, lv_color_hex(0))) color(i, tint);
    }
    lv_obj_t *mid = column(r.obj, 1);
    lv_obj_set_width(mid, 10);
    grow(mid);
    r.title = label(mid, title, Font::Medium);
    lv_obj_set_width(r.title, lv_pct(100));
    one_line(r.title);
    if (!sub.empty()) {
        r.sub = muted(mid, sub);
        lv_obj_set_width(r.sub, lv_pct(100));
        lv_label_set_long_mode(r.sub, LV_LABEL_LONG_MODE_WRAP);
    }
    if (!value.empty()) {
        r.value = muted(r.obj, value);
        lv_obj_set_style_max_width(r.value, 86, 0);
        one_line(r.value);
    }
    if (fn) {
        color(icon(r.obj, ICON_CHEVRON_RIGHT, 16), g_pal.muted);
        pressable(r.obj);
        on_click(r.obj, std::move(fn));
    }
    return r;
}

lv_obj_t *toggle_row(lv_obj_t *p, const char *glyph, const std::string &title, const std::string &sub, bool on, std::function<void(bool)> fn) {
    Row r = row(p, glyph, title, sub);
    lv_obj_t *s = lv_switch_create(r.obj);
    lv_obj_set_size(s, 40, 22);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, g_pal.line, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, (int)LV_PART_INDICATOR | (int)LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(s, g_pal.accent, (int)LV_PART_INDICATOR | (int)LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_bg_color(s, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, -3, LV_PART_KNOB);
    if (on) lv_obj_add_state(s, LV_STATE_CHECKED);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_CLICKABLE);  // the whole row is the target
    pressable(r.obj);
    on_click(r.obj, [s, fn] {
        bool now = !lv_obj_has_state(s, LV_STATE_CHECKED);
        if (now) lv_obj_add_state(s, LV_STATE_CHECKED); else lv_obj_remove_state(s, LV_STATE_CHECKED);
        fn(now);
    });
    return r.obj;
}

lv_obj_t *slider(lv_obj_t *p, int min, int max, int value, std::function<void(int, bool)> fn) {
    lv_obj_t *s = lv_slider_create(p);
    lv_obj_set_size(s, lv_pct(100), 8);
    lv_obj_set_ext_click_area(s, 14);
    lv_slider_set_range(s, min, max);
    lv_slider_set_value(s, value, LV_ANIM_OFF);
    for (auto part : {LV_PART_MAIN, LV_PART_INDICATOR, LV_PART_KNOB}) {
        lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, part);
        lv_obj_set_style_bg_opa(s, LV_OPA_COVER, part);
    }
    lv_obj_set_style_bg_color(s, g_pal.line, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, g_pal.accent, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 5, LV_PART_KNOB);
    lv_obj_set_style_border_width(s, 2, LV_PART_KNOB);  // visible on white cards too
    lv_obj_set_style_border_color(s, g_pal.accent, LV_PART_KNOB);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLL_CHAIN);
    if (fn) {
        on_event(s, LV_EVENT_VALUE_CHANGED, [s, fn](lv_event_t *) { fn(lv_slider_get_value(s), false); });
        on_event(s, LV_EVENT_RELEASED, [s, fn](lv_event_t *) { fn(lv_slider_get_value(s), true); });
    }
    return s;
}

lv_obj_t *slider_row(lv_obj_t *p, const char *glyph, const std::string &title, int min, int max, int value, const char *unit, std::function<void(int, bool)> fn) {
    lv_obj_t *c = card(p);
    lv_obj_set_style_pad_row(c, 10, 0);
    lv_obj_set_style_pad_bottom(c, 16, 0);
    lv_obj_t *t = line(c, 10);
    icon(t, glyph, 20);
    grow(label(t, title, Font::Medium));
    std::string u = unit;
    lv_obj_t *v = muted(t, std::to_string(value) + u);
    lv_obj_t *w = box(c);
    lv_obj_set_width(w, lv_pct(100));
    lv_obj_set_style_pad_hor(w, 8, 0);
    lv_obj_add_flag(w, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    slider(w, min, max, value, [v, u, fn](int x, bool rel) { set_text(v, std::to_string(x) + u); fn(x, rel); });
    return c;
}

lv_obj_t *section(lv_obj_t *p, const std::string &t) {
    lv_obj_t *l = muted(p, t);
    lv_obj_set_style_pad_top(l, 4, 0);
    lv_obj_set_style_pad_left(l, 2, 0);
    return l;
}

lv_obj_t *segments(lv_obj_t *p, const std::vector<std::string> &names, int sel, std::function<void(int)> fn) {
    lv_obj_t *c = line(p, 2);
    lv_obj_set_height(c, 34);
    lv_obj_set_style_bg_color(c, g_pal.surface, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, kRadius, 0);
    lv_obj_set_style_pad_all(c, 3, 0);
    for (int i = 0; i < (int)names.size(); i++) {
        lv_obj_t *b = box(c);
        lv_obj_set_height(b, lv_pct(100));
        grow(b);
        lv_obj_set_style_radius(b, kRadius - 3, 0);
        lv_obj_set_ext_click_area(b, 4);
        lv_obj_set_style_bg_color(b, g_pal.accent, LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_CHECKED);
        lv_obj_set_style_text_color(b, g_pal.muted, 0);
        lv_obj_set_style_text_color(b, g_pal.on_accent, LV_STATE_CHECKED);
        lv_obj_center(label(b, names[i], names.size() > 3 ? Font::Small : Font::Medium));
        if (i == sel) lv_obj_add_state(b, LV_STATE_CHECKED);
        on_click(b, [c, b, i, fn] {
            if (lv_obj_has_state(b, LV_STATE_CHECKED)) return;
            for (uint32_t k = 0; k < lv_obj_get_child_count(c); k++) lv_obj_remove_state(lv_obj_get_child(c, k), LV_STATE_CHECKED);
            lv_obj_add_state(b, LV_STATE_CHECKED);
            fn(i);
        });
    }
    return c;
}

lv_obj_t *dot(lv_obj_t *p, lv_color_t c) {
    lv_obj_t *o = box(p);
    lv_obj_set_size(o, 8, 8);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, c, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

lv_obj_t *chip(lv_obj_t *p, const std::string &t, lv_color_t c) {
    lv_obj_t *o = box(p);
    lv_obj_set_style_radius(o, 6, 0);
    lv_obj_set_style_bg_color(o, lv_color_mix(c, g_pal.surface, 48), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(o, 6, 0);
    lv_obj_set_style_pad_ver(o, 2, 0);
    color(label(o, t, Font::Small), c);
    return o;
}

lv_obj_t *spinner(lv_obj_t *p, int size) {
    lv_obj_t *s = lv_spinner_create(p);
    lv_spinner_set_anim_params(s, 900, 260);
    lv_obj_set_size(s, size, size);
    int w = size > 24 ? 4 : 3;
    lv_obj_set_style_arc_width(s, w, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s, w, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s, g_pal.line, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s, g_pal.accent, LV_PART_INDICATOR);
    return s;
}

lv_obj_t *progress(lv_obj_t *p, int value, lv_color_t c) {
    lv_obj_t *b = lv_bar_create(p);
    lv_obj_set_size(b, lv_pct(100), 6);
    for (auto part : {LV_PART_MAIN, LV_PART_INDICATOR}) {
        lv_obj_set_style_radius(b, 3, part);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, part);
    }
    lv_obj_set_style_bg_color(b, g_pal.line, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, c, LV_PART_INDICATOR);
    lv_bar_set_value(b, value, LV_ANIM_OFF);
    return b;
}

lv_obj_t *empty_state(lv_obj_t *p, const char *glyph, const std::string &title, const std::string &text, const std::string &action, Fn fn) {
    lv_obj_t *c = column(p, 8);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_ver(c, 24, 0);
    lv_obj_set_style_pad_hor(c, 12, 0);
    color(icon(c, glyph, 28), g_pal.muted);
    lv_obj_t *t = label(c, title, Font::Title);
    lv_obj_set_width(t, lv_pct(100));
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    if (!text.empty()) {
        lv_obj_t *m = muted(c, text, Font::Body);
        lv_obj_set_width(m, lv_pct(100));
        lv_obj_set_style_text_align(m, LV_TEXT_ALIGN_CENTER, 0);
    }
    if (!action.empty()) lv_obj_set_style_margin_top(button(c, action, std::move(fn), Btn::Primary), 6, 0);
    return c;
}

lv_obj_t *app_tile(lv_obj_t *p, const char *glyph, lv_color_t c, int size) {
    lv_obj_t *t = box(p);
    lv_obj_set_size(t, size, size);
    lv_obj_set_style_radius(t, size * 28 / 100, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_t *g = icon(t, glyph, size >= 44 ? 28 : size >= 30 ? 20 : 16);
    lv_obj_center(g);
    if (lv_color_eq(c, lv_color_hex(0))) {  // the flagship tile follows the accent colour
        lv_obj_set_style_bg_color(t, lv_color_hex(0x15120F), 0);
        lv_obj_set_style_border_width(t, 2, 0);
        lv_obj_set_style_border_color(t, g_pal.accent, 0);
        color(g, g_pal.accent);
    } else {
        lv_obj_set_style_bg_color(t, c, 0);
        color(g, lv_color_white());
    }
    return t;
}

Gauge gauge(lv_obj_t *p, const std::string &name, lv_color_t c, int size) {
    Gauge g{};
    g.obj = box(p);
    lv_obj_set_size(g.obj, size, size);
    g.arc = lv_arc_create(g.obj);
    lv_obj_set_size(g.arc, size, size);
    lv_arc_set_bg_angles(g.arc, 135, 45);
    lv_arc_set_range(g.arc, 0, 1000);
    lv_arc_set_value(g.arc, 0);
    lv_obj_remove_flag(g.arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_opa(g.arc, LV_OPA_TRANSP, LV_PART_KNOB);
    for (auto part : {LV_PART_MAIN, LV_PART_INDICATOR}) {
        lv_obj_set_style_arc_width(g.arc, 6, part);
        lv_obj_set_style_arc_rounded(g.arc, true, part);
    }
    lv_obj_set_style_arc_color(g.arc, g_pal.line, LV_PART_MAIN);
    lv_obj_set_style_arc_color(g.arc, c, LV_PART_INDICATOR);
    g.value = label(g.obj, "--", Font::Title);
    lv_obj_align(g.value, LV_ALIGN_CENTER, 0, -2);
    lv_obj_align(muted(g.obj, name), LV_ALIGN_BOTTOM_MID, 0, 0);
    return g;
}

void set_gauge(Gauge &g, double v, bool valid) {
    if (!valid) { set_text(g.value, "n/a"); lv_arc_set_value(g.arc, 0); return; }
    set_text(g.value, format("%.0f%%", v));
    int n = (int)(v * 10);
    if (n != lv_arc_get_value(g.arc)) lv_arc_set_value(g.arc, n);
}

// ---- sparkline ----
void Spark::build(lv_obj_t *p, int h, lv_color_t c, bool grid) {
    c_ = c;
    grid_ = grid;
    obj = box(p);
    lv_obj_set_size(obj, lv_pct(100), h);
    lv_obj_add_event_cb(obj, draw, LV_EVENT_DRAW_MAIN, this);
}
void Spark::set(const std::vector<float> &v, float max) {
    v_ = v;
    max_ = max > 0 ? max : 1;
    if (obj) lv_obj_invalidate(obj);
}
void Spark::draw(lv_event_t *e) {
    auto *s = (Spark *)lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(s->obj, &a);
    int w = lv_area_get_width(&a), h = lv_area_get_height(&a);
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    auto seg = [&](float x1, float y1, float x2, float y2) {
        d.p1.x = (lv_value_precise_t)x1; d.p1.y = (lv_value_precise_t)y1;
        d.p2.x = (lv_value_precise_t)x2; d.p2.y = (lv_value_precise_t)y2;
        lv_draw_line(layer, &d);
    };
    if (s->grid_) {
        d.color = g_pal.line;
        d.width = 1;
        for (int i = 0; i <= 4; i++) seg((float)a.x1, a.y1 + (h - 1) * i / 4.f, (float)a.x2, a.y1 + (h - 1) * i / 4.f);
    }
    int n = (int)s->v_.size();
    if (n < 2) return;
    auto x = [&](int i) { return a.x1 + (w - 1) * (float)i / (n - 1); };
    auto y = [&](int i) { float t = s->v_[i] / s->max_; t = t < 0 ? 0 : t > 1 ? 1 : t; return a.y2 - 1 - t * (h - 3); };
    if (s->grid_) {
        lv_draw_rect_dsc_t r;
        lv_draw_rect_dsc_init(&r);
        r.bg_color = s->c_;
        r.bg_opa = LV_OPA_20;
        for (int px = 0; px < w; px += 3) {
            float f = (float)px / (w - 1) * (n - 1);
            int i = (int)f;
            if (i >= n - 1 || std::isnan(s->v_[i]) || std::isnan(s->v_[i + 1])) continue;
            float yy = y(i) + (y(i + 1) - y(i)) * (f - i);
            lv_area_t b{a.x1 + px, (int32_t)yy, a.x1 + px + 2, a.y2};
            lv_draw_rect(layer, &r, &b);
        }
    }
    d.color = s->c_;
    d.width = 2;
    d.round_start = d.round_end = 1;
    for (int i = 0; i + 1 < n; i++)
        if (!std::isnan(s->v_[i]) && !std::isnan(s->v_[i + 1])) seg(x(i), y(i), x(i + 1), y(i + 1));
}

}  // namespace pos::ui
