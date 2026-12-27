#include "wallpaper.h"

#include <algorithm>
#include <cstdlib>

#include "pos/os.h"

namespace pos::ui {

Picture::Picture(int w, int h, std::vector<uint8_t> pixels) : px(std::move(pixels)) {
    dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    dsc.header.w = w;
    dsc.header.h = h;
    dsc.header.stride = w * 2;
    dsc.data_size = (uint32_t)px.size();
    dsc.data = px.data();
}

lv_obj_t *show_picture(lv_obj_t *parent, std::shared_ptr<Picture> p) {
    lv_obj_t *i = lv_image_create(parent);
    lv_image_set_src(i, &p->dsc);
    on_event(i, LV_EVENT_DELETE, [p](lv_event_t *) {});
    return i;
}

namespace wallpaper {
namespace {
constexpr size_t kBytes = (size_t)kShort * kLong * 2;
const char *file(bool wide) { return wide ? "wall-wide.bin" : "wall-tall.bin"; }

struct Loaded { std::weak_ptr<Picture> picture; int bright = 0; };
Loaded g_loaded[2];

int luma(int r, int g, int b) { return (r * 54 + g * 183 + b * 18) >> 8; }

// The level that nine tenths of the pixels stay under, 0 to 255.
int brightness(const Picture &p) {
    int count[32] = {}, seen = 0;
    for (size_t i = 0; i + 1 < p.px.size(); i += 2 * 7) {
        int v = p.px[i] | p.px[i + 1] << 8;
        count[luma((v >> 11) << 3, (v >> 5 & 63) << 2, (v & 31) << 3) >> 3]++;
        seen++;
    }
    int above = 0;
    for (int l = 31; l > 0; l--) if ((above += count[l]) * 10 > seen) return l * 8 + 7;
    return 0;
}

const lv_image_dsc_t *built_in(const std::string &id) {
    return id == "tide" ? &wall_tide : id == "ember" ? &wall_ember : id == "dusk" ? &wall_dusk : nullptr;
}

void fill(lv_obj_t *o) {
    lv_obj_set_style_bg_color(o, lv_color_hex(0x0B0D12), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
}

// The display has 32 levels of red and blue, which shows as stripes in a dark
// gradient. A fixed 4 x 4 pattern mixes neighbouring levels; a narrow strip is
// computed and repeated. `dim` is part of it, because an overlay would bring stripes back.
void fill_colors(lv_obj_t *o, int dim) {
    static const uint8_t kPattern[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    constexpr int kW = 32;
    lv_obj_update_layout(o);
    int h = std::max<int>(lv_obj_get_height(o), 2);
    uint32_t from = color(true), to = color(false);
    std::vector<uint8_t> px((size_t)kW * h * 2);
    for (int y = 0; y < h; y++) {
        int level[3];  // 0 to 255 * 16
        for (int c = 0; c < 3; c++) {
            int a = from >> (16 - 8 * c) & 255, b = to >> (16 - 8 * c) & 255;
            level[c] = (a * 16 + (b - a) * 16 * y / (h - 1)) * (255 - dim) / 255;
        }
        for (int x = 0; x < kW; x++) {
            int t = kPattern[y & 3][x & 3];
            auto q = [&](int c, int max) { return std::min(max, (level[c] * max + t * 255 + 127) / (255 * 16)); };
            int v = q(0, 31) << 11 | q(1, 63) << 5 | q(2, 31);
            size_t at = ((size_t)y * kW + x) * 2;
            px[at] = v & 255;
            px[at + 1] = v >> 8;
        }
    }
    lv_obj_t *i = show_picture(o, std::make_shared<Picture>(kW, h, std::move(px)));
    lv_obj_add_flag(i, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_size(i, lv_pct(100), h);
    lv_image_set_inner_align(i, LV_IMAGE_ALIGN_TILE);
}

// White text on a level of 120 has a contrast of 4.5 to 1.
int dim_for(int bright, int least) { return bright > 120 ? std::max(least, 255 - 255 * 120 / bright) : least; }
}  // namespace

std::string current() {
    std::string w = settings::get("wallpaper", "dusk");
    if (w == "none" || w == "colors" || built_in(w)) return w;
    return w == "picture" && has_picture() ? w : "dusk";
}

uint32_t color(bool top) {
    int v = settings::get_int(top ? "wall_top" : "wall_bottom", top ? 0x1E2A5A : 0x8A3A6E);
    return (uint32_t)v & 0xFFFFFF;
}

bool has_picture() { return settings::get_bool("wall_saved", false); }

std::shared_ptr<Picture> picture(bool wide) {
    if (!has_picture()) return nullptr;
    Loaded &l = g_loaded[wide];
    if (auto p = l.picture.lock()) return p;
    std::string raw;
    if (!store::read(file(wide), raw) || raw.size() != kBytes) return nullptr;
    auto p = std::make_shared<Picture>(wide ? kLong : kShort, wide ? kShort : kLong, std::vector<uint8_t>(raw.begin(), raw.end()));
    l.bright = brightness(*p);
    l.picture = p;
    return p;
}

void save_picture(std::shared_ptr<Picture> tall, std::shared_ptr<Picture> wide, std::function<void(bool)> done) {
    if (tall->px.size() != kBytes || wide->px.size() != kBytes) { done(false); return; }
    auto ok = std::make_shared<bool>(false);
    run_background([=] {  // writing flash takes long enough to be felt
        *ok = store::write(file(false), std::string(tall->px.begin(), tall->px.end())) &&
              store::write(file(true), std::string(wide->px.begin(), wide->px.end()));
    }, [=] {
        for (Loaded &l : g_loaded) l.picture.reset();
        if (*ok) {
            settings::set_bool("wall_saved", true);
            if (settings::get("wallpaper") == "picture") publish(Topic::Settings, "wallpaper");
            else settings::set("wallpaper", "picture");
        } else {
            remove_picture();  // one of the two may be new and the other old
        }
        done(*ok);
    });
}

void remove_picture() {
    for (Loaded &l : g_loaded) l.picture.reset();
    settings::set_bool("wall_saved", false);
    store::remove(file(false));
    store::remove(file(true));
    if (settings::get("wallpaper") == "picture") settings::set("wallpaper", "dusk");
}

void paint(lv_obj_t *o, lv_opa_t dim) {
    fill(o);
    std::string id = current();
    int bright = 0;
    lv_obj_t *i = nullptr;
    if (id == "colors") {
        for (bool top : {true, false}) {
            uint32_t c = color(top);
            bright = std::max(bright, luma(c >> 16, c >> 8 & 255, c & 255));
        }
        fill_colors(o, dim_for(bright, dim));
        return;
    } else if (id == "picture") {
        bool wide = lv_display_get_horizontal_resolution(nullptr) > lv_display_get_vertical_resolution(nullptr);
        if (auto p = picture(wide)) { i = show_picture(o, p); bright = g_loaded[wide].bright; }
        else id = "dusk";
    }
    if (const lv_image_dsc_t *w = built_in(id)) {
        i = lv_image_create(o);
        lv_image_set_src(i, w);
    }
    if (i) {
        lv_obj_add_flag(i, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_align(i, LV_ALIGN_BOTTOM_MID, 0, 0);
    }
    dim = dim_for(bright, dim);
    if (!dim) return;
    lv_obj_t *d = box(o);
    lv_obj_add_flag(d, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_size(d, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(d, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(d, dim, 0);
}

void paint_preview(lv_obj_t *o, const std::string &id) {
    fill(o);
    lv_obj_set_style_clip_corner(o, true, 0);
    if (id == "colors") { fill_colors(o, 0); return; }
    if (id == "picture") {
        if (auto p = picture(false)) lv_obj_center(show_picture(o, p));
        else lv_obj_center(icon(o, ICON_IMAGE, 20));
        return;
    }
    if (const lv_image_dsc_t *w = built_in(id)) {  // crop of the real picture; no scaling needed
        lv_obj_t *i = lv_image_create(o);
        lv_image_set_src(i, w);
        bool ember = id == "ember";
        lv_obj_align(i, LV_ALIGN_CENTER, ember ? -100 : 0, ember ? -20 : -44);
    }
}
}  // namespace wallpaper

}  // namespace pos::ui
