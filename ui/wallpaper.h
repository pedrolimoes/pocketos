// The picture behind the home and lock screens: built in, two colours, or a
// picture that was fetched from the computer and is kept in internal storage.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "kit.h"
#include "src/misc/cache/instance/lv_image_cache.h"

namespace pos::ui {

// Pixels in the format of the display, with the header LVGL needs. Widgets do not
// own their picture: show_picture() keeps it alive for as long as the widget.
struct Picture {
    std::vector<uint8_t> px;
    lv_image_dsc_t dsc{};
    Picture(int w, int h, std::vector<uint8_t> pixels);
    Picture(const Picture &) = delete;
    Picture &operator=(const Picture &) = delete;
    ~Picture() { lv_image_cache_drop(&dsc); }
};
lv_obj_t *show_picture(lv_obj_t *parent, std::shared_ptr<Picture> p);

namespace wallpaper {
inline constexpr int kShort = 240, kLong = 320;  // one picture is stored for each orientation

std::string current();  // "dusk", "tide", "ember", "none", "colors" or "picture"
uint32_t color(bool top);
bool has_picture();
std::shared_ptr<Picture> picture(bool wide);  // nullptr when there is none
// Stores both orientations and shows them; `done` gets false when storage is full.
void save_picture(std::shared_ptr<Picture> tall, std::shared_ptr<Picture> wide, std::function<void(bool)> done);
void remove_picture();

// Fills `o`. `dim` darkens the picture; bright ones get more, so white text stays readable.
void paint(lv_obj_t *o, lv_opa_t dim);
void paint_preview(lv_obj_t *o, const std::string &id);
}  // namespace wallpaper

}  // namespace pos::ui
