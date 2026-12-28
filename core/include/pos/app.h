// Applications, screens and navigation.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "lvgl.h"
#include "pos/os.h"

namespace pos {

// One page of an app. The object tree under `root` is created by build() and
// deleted by the system. Members holding Timer/Subscription release themselves.
class Screen {
public:
    virtual ~Screen() = default;
    virtual void build(lv_obj_t *root) = 0;
    virtual void on_show() {}   // became visible
    virtual void on_hide() {}   // covered, or app suspended: stop polling here
    virtual bool on_back() { return false; }  // true = handled
    virtual bool fullscreen() const { return false; }  // hides status bar and home handle
    virtual bool keep_awake() const { return false; }
};
using ScreenPtr = std::unique_ptr<Screen>;

struct AppInfo {
    const char *id;
    const char *name;
    const char *glyph;
    uint32_t color;
    const char *category;      // Connect, Play, Tools, System
    const char *description;
    std::function<ScreenPtr()> create;
    bool removable = false;    // may be hidden in the App Center
    bool hidden = false;       // never listed; opened by the system
};

namespace apps {
void add(AppInfo info);
const std::vector<AppInfo> &all();
const AppInfo *find(const std::string &id);
bool enabled(const std::string &id);
void set_enabled(const std::string &id, bool on);
}  // namespace apps

namespace nav {
void open(const std::string &app_id);  // resumes the app when it is still suspended
void push(ScreenPtr screen);           // next page inside the current app
void back();
void home();                           // suspends the current app
void close_app(const std::string &app_id);
std::string current_app();             // empty on the home screen
std::vector<std::string> recents();    // most recent first
Screen *top();
void rebuild();                        // after a theme or orientation change
}  // namespace nav

// Standard page: back button, title, optional action, scrolling body.
struct Page { lv_obj_t *header, *title, *body; };
Page page(lv_obj_t *root, const std::string &title, const char *action_glyph = nullptr, std::function<void()> action = nullptr);

namespace os {
// After set_hal() and LVGL display/input setup. `offer_setup` opens the first-time setup on a new device.
void start(bool show_boot = true, bool offer_setup = true);
void tick();                        // one main-loop pass; returns after LVGL ran
void user_activity();
bool asleep();
void lock();
void apply_display();               // brightness, orientation, theme from settings
}  // namespace os

}  // namespace pos
