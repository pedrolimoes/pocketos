// Game Center: the list of games and the score table.
#include "../simple.h"
#include "engine.h"

namespace pos {
using namespace ui;
using namespace games;

static ScreenPtr game_center() {
    auto tab = std::make_shared<int>(0);
    auto seen = std::make_shared<int>(0);
    return simple([tab, seen](SimpleScreen *s, lv_obj_t *root) {
        *seen = records_version();
        s->shown = [s, seen] { if (*seen != records_version()) s->refresh(); };
        Page p = page(root, "Game Center");
        segments(p.body, {"Games", "Scores"}, *tab, [s, tab, body = p.body](int i) { *tab = i; lv_obj_scroll_to_y(body, 0, LV_ANIM_OFF); s->refresh(); });
        if (*tab == 0) {
            bool wide = lv_display_get_horizontal_resolution(nullptr) > 300;
            int cols = wide ? 3 : 2, gap = wide ? 8 : 12, w = ((wide ? 300 : 220) + gap) / cols - gap;  // 104, the width of a preview
            lv_obj_t *grid = box(p.body);
            lv_obj_set_width(grid, lv_pct(100));
            lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
            lv_obj_set_style_pad_row(grid, 10, 0);
            lv_obj_set_style_pad_column(grid, gap, 0);
            for (const Info *g : kGames) {
                lv_obj_t *c = card(grid);
                lv_obj_set_width(c, w);
                lv_obj_set_style_pad_all(c, 0, 0);
                lv_obj_set_style_pad_bottom(c, 7, 0);
                lv_obj_set_style_pad_row(c, 1, 0);
                pressable(c);
                lv_obj_t *art = box(c);
                lv_obj_set_size(art, lv_pct(100), 64);
                lv_obj_set_style_margin_bottom(art, 5, 0);
                lv_obj_add_event_cb(art, [](lv_event_t *e) {
                    lv_area_t a;
                    lv_obj_get_coords((lv_obj_t *)lv_event_get_target(e), &a);
                    Painter paint(lv_event_get_layer(e), a.x1 + (lv_area_get_width(&a) - 104) / 2, a.y1);
                    ((const Info *)lv_event_get_user_data(e))->preview(paint);
                }, LV_EVENT_DRAW_MAIN, (void *)g);
                Record &r = record(*g);
                int best = LV_MAX(r.best[0], LV_MAX(r.best[1], r.best[2]));
                lv_obj_t *n = label(c, g->name, Font::Medium), *b = muted(c, best ? format("Best %d", best) : "Not played yet");
                for (lv_obj_t *l : {n, b}) lv_obj_set_style_margin_left(l, 8, 0);
                on_click(c, [g] { nav::push(game_screen(*g)); });
            }
            return;
        }
        bool any = false;
        for (const Info *g : kGames) {
            Record &r = record(*g);
            if (!r.plays && !r.best[0] && !r.best[1] && !r.best[2]) continue;
            any = true;
            lv_obj_t *c = card(p.body);
            lv_obj_t *l = line(c, 6);
            grow(label(l, g->name, Font::Medium));
            muted(l, format(r.plays == 1 ? "%d game" : "%d games", r.plays));
            l = line(c, 6);
            for (int i = 0; i < 3; i++) {
                lv_obj_t *x = column(l, 0);
                lv_obj_set_width(x, 10);
                grow(x);
                muted(x, kLevels[i]);
                label(x, r.best[i] ? std::to_string(r.best[i]) : "\xE2\x80\x93", Font::Title);
            }
        }
        if (!any) { empty_state(p.body, ICON_TROPHY, "No scores yet", "Your best results appear here after the first game."); return; }
        lv_obj_t *b = button(p.body, "Reset scores", [s] {
            confirm("Reset all scores?", "This cannot be undone.", "Reset", Btn::Danger, s->guard([s] { reset_records(); s->refresh(); }));
        }, Btn::Danger, ICON_TRASH_2);
        lv_obj_set_width(b, lv_pct(100));
    });
}

void add_games() {
    apps::add({"games", "Game Center", ICON_GAMEPAD_2, 0x7B5CFF, "Play", "Six small games with high scores", game_center, true});
}
}  // namespace pos
