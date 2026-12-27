// Settings, Appearance: the colours and the picture behind the home and lock screens.
#include "../remote_image.h"
#include "../simple.h"
#include "wallpaper.h"

namespace pos {
using namespace ui;

static lv_obj_t *preview(lv_obj_t *parent, const char *id) {
    lv_obj_t *holder = box(parent);
    lv_obj_set_size(holder, lv_pct(100), 104);
    lv_obj_t *f = box(holder);
    lv_obj_set_size(f, 160, 104);
    lv_obj_center(f);
    lv_obj_set_style_radius(f, kRadius, 0);
    wallpaper::paint_preview(f, id);
    return f;
}

ScreenPtr wall_colors_screen() {
    return simple([](SimpleScreen *s, lv_obj_t *root) {
        static const uint32_t kColors[] = {0x0B0D12, 0x3A4152, 0x1E2A5A, 0x2F5FA8, 0x12606B, 0x1F6B4A,
                                           0x7A8B2E, 0xB07A1E, 0xC2521C, 0x9A2F3A, 0x8A3A6E, 0x553A9A};
        Page p = page(root, "Colors");
        preview(p.body, "colors");
        for (bool top : {true, false}) {
            section(p.body, top ? "Top" : "Bottom");
            for (int r = 0; r < 2; r++) {
                lv_obj_t *l = line(p.body, 0);
                lv_obj_set_flex_align(l, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
                for (int i = r * 6; i < r * 6 + 6; i++) {
                    lv_obj_t *o = box(l);
                    lv_obj_set_size(o, 32, 32);
                    lv_obj_set_ext_click_area(o, 3);
                    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
                    lv_obj_set_style_bg_color(o, lv_color_hex(kColors[i]), 0);
                    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
                    lv_obj_set_style_border_width(o, 1, 0);
                    lv_obj_set_style_border_color(o, pal().line, 0);
                    if (kColors[i] == wallpaper::color(top)) { lv_obj_t *c = icon(o, ICON_CHECK, 20); color(c, lv_color_white()); lv_obj_center(c); }
                    int value = (int)kColors[i];
                    on_click(o, [s, top, value] { settings::set_int(top ? "wall_top" : "wall_bottom", value); s->refresh(); });
                }
            }
        }
    });
}

ScreenPtr wall_picture_screen() {
    struct State { bool busy = false; std::string problem; };
    auto st = std::make_shared<State>();
    return simple([st](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Picture");
        auto fail = [st, s](const std::string &why) { st->busy = false; st->problem = why; s->refresh(); };
        s->subs.push_back(subscribe(Topic::Link, [st, s, fail](const Event &) {
            if (st->busy && link::state() != LinkState::Online) fail("The connection was lost. Try again.");
            else if (!st->busy) s->refresh();
        }));
        bool have = wallpaper::has_picture();
        if (have) preview(p.body, "picture");
        if (st->busy) {
            lv_obj_t *l = line(p.body);
            spinner(l);
            label(l, "Getting the picture");
            return;
        }
        if (!st->problem.empty()) {
            lv_obj_t *t = label(p.body, st->problem);
            lv_obj_set_width(t, lv_pct(100));
            color(t, pal().warn);
        }
        lv_obj_set_width(muted(p.body, "On your computer, open PocketOS Companion, Settings, and choose a device background. Then get it here.", Font::Body), lv_pct(100));
        if (link::state() == LinkState::Online) {
            button(p.body, have ? "Get it again" : "Get picture", [st, s, fail] {
                if (st->busy) return;
                st->busy = true;
                st->problem.clear();
                s->refresh();
                auto get = [](int w, int h, std::function<void(std::shared_ptr<RemoteImage>, const std::string &)> done) {
                    remote_image("pc.background", std::move(Json().set("w", w).set("h", h)), [=](std::shared_ptr<RemoteImage> i, const std::string &err) {
                        bool fits = i && i->dsc.header.w == w && i->dsc.header.h == h;
                        done(fits ? i : nullptr, i && !fits ? "The computer sent an unusable picture." : err);
                    });
                };
                using wallpaper::kLong, wallpaper::kShort;
                get(kShort, kLong, s->guard([=](std::shared_ptr<RemoteImage> tall, const std::string &err) {
                    if (!st->busy) return;
                    if (!tall) { fail(err); return; }
                    get(kLong, kShort, s->guard([=](std::shared_ptr<RemoteImage> wide, const std::string &err2) {
                        if (!st->busy) return;
                        if (!wide) { fail(err2); return; }
                        wallpaper::save_picture(tall, wide, s->guard([=](bool ok) {
                            if (!ok) { fail("The picture could not be saved. The storage may be full."); return; }
                            st->busy = false;
                            toast("Background changed", ICON_CHECK);
                            s->refresh();
                        }));
                    }));
                }));
            }, Btn::Primary, ICON_DOWNLOAD);
        } else {
            row(p.body, ICON_LINK, link::active() ? "Not connected" : "No computer yet", link::status_text(), "", [] { nav::open("devices"); });
        }
        if (have) button(p.body, "Remove picture", [s] { wallpaper::remove_picture(); s->refresh(); }, Btn::Normal, ICON_TRASH_2);
    });
}

}  // namespace pos
