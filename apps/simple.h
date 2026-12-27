// A screen defined by one build function. refresh() rebuilds it in place and
// keeps the scroll position, after any touch has ended; it is safe to call from callbacks of its widgets.
#pragma once
#include <memory>

#include "apps.h"

namespace pos {

class SimpleScreen : public Screen {
public:
    using Build = std::function<void(SimpleScreen *, lv_obj_t *)>;
    explicit SimpleScreen(Build b) : build_(std::move(b)) {}
    void build(lv_obj_t *root) override {
        root_ = root;
        subs.clear();
        timer.stop();
        build_(this, root);
    }
    // Runs `fn` only while this screen still exists. Defined before its first use: GCC needs that for `auto`.
    template <class F> auto guard(F fn) {
        std::weak_ptr<int> alive = alive_;
        return [alive, fn](auto &&...a) { if (!alive.expired()) fn(std::forward<decltype(a)>(a)...); };
    }
    void refresh() {
        if (pending_) return;  // the rebuild that is on its way shows the newest state
        pending_ = true;
        ui_post(guard([this] { rebuild(); }));
    }
    void on_show() override { if (shown) shown(); }
    void on_hide() override { if (hidden) hidden(); }

    std::vector<Subscription> subs;
    Timer timer;
    std::function<void()> shown, hidden;

private:
    // A rebuild under a finger would delete the pressed widget and lose the tap.
    static bool touched() {
        for (lv_indev_t *i = lv_indev_get_next(nullptr); i; i = lv_indev_get_next(i))
            if (lv_indev_get_type(i) == LV_INDEV_TYPE_POINTER && lv_indev_get_state(i) == LV_INDEV_STATE_PRESSED) return true;
        return false;
    }
    void rebuild() {
        if (!root_) { pending_ = false; return; }
        if (touched()) { after(30, guard([this] { rebuild(); })); return; }
        pending_ = false;
        lv_obj_t *old = body();
        int y = old ? lv_obj_get_scroll_y(old) : 0;
        lv_obj_clean(root_);
        build(root_);
        if (lv_obj_t *b = body()) { lv_obj_update_layout(b); lv_obj_scroll_to_y(b, y, LV_ANIM_OFF); }
    }
    lv_obj_t *body() { int n = (int)lv_obj_get_child_count(root_); return n > 1 ? lv_obj_get_child(root_, 1) : nullptr; }
    Build build_;
    lv_obj_t *root_ = nullptr;
    bool pending_ = false;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);
};

inline ScreenPtr simple(SimpleScreen::Build b) { return std::make_unique<SimpleScreen>(std::move(b)); }

}  // namespace pos
