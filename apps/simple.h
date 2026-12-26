// A screen defined by one build function. refresh() rebuilds it in place and
// keeps the scroll position; it is safe to call from callbacks of its widgets.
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
    void refresh() {
        std::weak_ptr<int> alive = alive_;
        ui_post([this, alive] {
            if (alive.expired() || !root_) return;
            lv_obj_t *old = body();
            int y = old ? lv_obj_get_scroll_y(old) : 0;
            lv_obj_clean(root_);
            build(root_);
            if (lv_obj_t *b = body()) { lv_obj_update_layout(b); lv_obj_scroll_to_y(b, y, LV_ANIM_OFF); }
        });
    }
    // Runs `fn` only while this screen still exists.
    template <class F> auto guard(F fn) {
        std::weak_ptr<int> alive = alive_;
        return [alive, fn](auto &&...a) { if (!alive.expired()) fn(std::forward<decltype(a)>(a)...); };
    }
    void on_show() override { if (shown) shown(); }
    void on_hide() override { if (hidden) hidden(); }

    std::vector<Subscription> subs;
    Timer timer;
    std::function<void()> shown, hidden;

private:
    lv_obj_t *body() { int n = (int)lv_obj_get_child_count(root_); return n > 1 ? lv_obj_get_child(root_, 1) : nullptr; }
    Build build_;
    lv_obj_t *root_ = nullptr;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);
};

inline ScreenPtr simple(SimpleScreen::Build b) { return std::make_unique<SimpleScreen>(std::move(b)); }

}  // namespace pos
