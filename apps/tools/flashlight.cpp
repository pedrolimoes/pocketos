#include "tools.h"

namespace pos {
using namespace ui;

namespace {
struct Light { const char *name; uint32_t rgb; };
const Light kLights[] = {{"Cool", 0xFFFFFF}, {"Neutral", 0xFFF1D8}, {"Warm", 0xFFD28A}, {"Red", 0xFF1A00}};

class Flashlight : public Screen {
public:
    void build(lv_obj_t *root) override {
        root_ = root;
        color_ = LV_CLAMP(0, settings::get_int("flash_color", 0), 3);
        level_ = LV_CLAMP(5, settings::get_int("flash_level", 100), 100);
        on_event(root, LV_EVENT_SHORT_CLICKED, [this](lv_event_t *) { controls_ = !controls_; show_controls(); });

        close_ = button(root, "", [] { nav::back(); }, Btn::Normal, ICON_X);
        lv_obj_set_size(close_, 40, 40);
        lv_obj_set_style_pad_all(close_, 0, 0);
        lv_obj_align(close_, LV_ALIGN_TOP_RIGHT, -10, 10);

        panel_ = card(root);
        lv_obj_set_width(panel_, landscape() ? 280 : 220);
        lv_obj_set_style_pad_row(panel_, 14, 0);
        lv_obj_set_style_bg_color(panel_, pal().bg, 0);
        lv_obj_set_style_border_width(panel_, 1, 0);
        lv_obj_set_style_border_color(panel_, pal().line, 0);
        lv_obj_align(panel_, LV_ALIGN_BOTTOM_MID, 0, -10);
        lv_obj_add_flag(panel_, LV_OBJ_FLAG_CLICKABLE);
        segments(panel_, {kLights[0].name, kLights[1].name, kLights[2].name, kLights[3].name}, color_, [this](int i) {
            color_ = i;
            settings::set_int("flash_color", i);
            paint();
        });
        lv_obj_t *l = line(panel_, 14);
        lv_obj_set_style_pad_right(l, 8, 0);
        lv_obj_set_style_pad_bottom(l, 6, 0);
        lv_obj_add_flag(l, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
        icon(l, ICON_SUN, 20);
        lv_obj_t *s = slider(l, 5, 100, level_, [this](int v, bool released) {
            level_ = v;
            hal().set_backlight(v);
            if (released) settings::set_int("flash_level", v);
        });
        lv_obj_set_width(s, 10);
        lv_obj_set_style_border_width(s, 2, LV_PART_KNOB);  // stays visible on a white panel
        lv_obj_set_style_border_color(s, pal().accent, LV_PART_KNOB);
        grow(s);
        muted(panel_, "Tap the light to hide the controls");
        paint();
        show_controls();
    }
    void on_show() override { hal().set_backlight(level_); }
    void on_hide() override { hal().set_backlight(settings::get_int("brightness", 80)); }
    bool fullscreen() const override { return true; }
    bool keep_awake() const override { return true; }

private:
    void paint() { lv_obj_set_style_bg_color(root_, lv_color_hex(kLights[color_].rgb), 0); }
    void show_controls() { for (lv_obj_t *o : {close_, panel_}) (controls_ ? lv_obj_remove_flag : lv_obj_add_flag)(o, LV_OBJ_FLAG_HIDDEN); }

    lv_obj_t *root_ = nullptr, *close_ = nullptr, *panel_ = nullptr;
    int color_ = 0, level_ = 100;
    bool controls_ = true;
};
}  // namespace

void add_flashlight() {
    apps::add({"flashlight", "Flashlight", ICON_FLASHLIGHT, 0x30A46C, "Tools", "Uses the whole screen as a light", [] { return ScreenPtr(new Flashlight); }, true});
}
}  // namespace pos
