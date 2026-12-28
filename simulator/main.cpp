// PocketOS desktop simulator. Runs the same core, UI and apps as the firmware.
#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>

#include "hal_sim.h"
#include "lvgl.h"
#include "pos/app.h"
#include "pos/link.h"
#include "ui/kit.h"

using namespace pos;

static uint16_t g_fb[320 * 320];
static int g_w = 240, g_h = 320;
static bool g_dirty = true;
static uint64_t g_flushed_px = 0;
static struct { int x = 0, y = 0; bool down = false; } g_touch;

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
    g_w = lv_display_get_horizontal_resolution(d);
    g_h = lv_display_get_vertical_resolution(d);
    int w = lv_area_get_width(a);
    for (int y = a->y1; y <= a->y2; y++, px += w * 2) memcpy(&g_fb[y * g_w + a->x1], px, w * 2);
    g_flushed_px += lv_area_get_size(a);
    g_dirty = true;
    lv_display_flush_ready(d);
}

// ---- PNG (stored deflate blocks: larger files, no dependency) ----
static bool write_png(const std::string &path) {
    static uint32_t table[256];
    if (!table[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ c >> 1 : c >> 1; table[i] = c; }
    std::string raw;
    for (int y = 0; y < g_h; y++) {
        raw += '\0';
        for (int x = 0; x < g_w; x++) {
            uint16_t p = g_fb[y * g_w + x];
            int r = p >> 11, g = p >> 5 & 63, b = p & 31;
            raw += (char)(r << 3 | r >> 2); raw += (char)(g << 2 | g >> 4); raw += (char)(b << 3 | b >> 2);
        }
    }
    auto be = [](uint32_t v) { return std::string{(char)(v >> 24), (char)(v >> 16), (char)(v >> 8), (char)v}; };
    std::string z = "\x78\x01";
    for (size_t i = 0; i < raw.size(); i += 65535) {
        size_t n = std::min<size_t>(65535, raw.size() - i);
        z += i + n == raw.size() ? '\1' : '\0';
        z += (char)n; z += (char)(n >> 8); z += (char)~n; z += (char)(~n >> 8);
        z.append(raw, i, n);
    }
    uint32_t a = 1, b = 0;
    for (unsigned char c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    z += be(b << 16 | a);
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) return false;
    auto chunk = [&](std::string type, const std::string &d) {
        type += d;
        uint32_t c = ~0u;
        for (unsigned char x : type) c = table[(c ^ x) & 255] ^ c >> 8;
        std::string o = be((uint32_t)d.size()) + type + be(~c);
        fwrite(o.data(), 1, o.size(), f);
    };
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    chunk("IHDR", be(g_w) + be(g_h) + std::string("\x08\x02\x00\x00\x00", 5));
    chunk("IDAT", z);
    chunk("IEND", "");
    return fclose(f) == 0;
}

// ---- finding widgets by their text, for scripts ----
static bool shown(lv_obj_t *o) {
    for (; o; o = lv_obj_get_parent(o)) if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return false;
    return true;
}
static void walk(lv_obj_t *o, const std::function<bool(lv_obj_t *)> &f, lv_obj_t *&hit) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    for (int i = (int)lv_obj_get_child_count(o) - 1; i >= 0 && !hit; i--) walk(lv_obj_get_child(o, i), f, hit);
    if (!hit && f(o)) hit = o;
}
static std::string text_of(lv_obj_t *o) {
    if (lv_obj_check_type(o, &lv_label_class)) return lv_label_get_text(o);
    if (lv_obj_check_type(o, &lv_textarea_class)) return lv_textarea_get_text(o);
    return "";
}
static lv_obj_t *find_text(const std::string &t, bool exact) {
    lv_obj_t *hit = nullptr;
    for (lv_obj_t *root : {lv_layer_sys(), lv_layer_top(), lv_screen_active()}) {
        walk(root, [&](lv_obj_t *o) { std::string s = text_of(o); return exact ? s == t : s.find(t) != std::string::npos; }, hit);
        if (hit) break;
    }
    return hit;
}
static lv_obj_t *find_text(const std::string &t) { lv_obj_t *o = find_text(t, true); return o ? o : find_text(t, false); }

// ---- script engine: one command per line, see simulator/README.md ----
struct Script {
    std::deque<std::string> lines;
    std::mutex m;
    bool interactive = false, failed = false, quit = false;
    uint32_t until = 0;
    std::string shots = ".";
    std::string waiting_text;
    std::vector<std::array<int, 3>> path;  // touch samples: x, y, down
    size_t step = 0;

    void press(int x, int y, int hold) {
        path.clear();
        step = 0;
        for (int i = 0; i < 1 + hold / 10; i++) path.push_back({x, y, 1});
        for (int i = 0; i < 4; i++) path.push_back({x, y, 0});
    }
    void fail(const std::string &why) { printf("SCRIPT FAIL: %s\n", why.c_str()); fflush(stdout); failed = true; }

    void run(SimHal &h) {
        uint32_t now = h.ms();
        if (step < path.size()) {
            static uint32_t last = 0;
            if (now - last < 10) return;
            last = now;
            g_touch = {path[step][0], path[step][1], path[step][2] != 0};
            step++;
            return;
        }
        if (!waiting_text.empty()) {
            if (find_text(waiting_text)) { waiting_text.clear(); until = now; ok(); }
            else if ((int)(now - until) >= 0) { fail("text did not appear: " + waiting_text); waiting_text.clear(); }
            return;
        }
        if ((int)(now - until) < 0) return;
        std::string l;
        {
            std::lock_guard<std::mutex> g(m);
            if (lines.empty()) { if (!interactive) quit = true; return; }
            l = lines.front();
            lines.pop_front();
        }
        if (l.empty() || l[0] == '#') return;
        exec(l, h);
        until = std::max(until, now + 30);
    }
    void ok() { if (interactive) { printf("ok\n"); fflush(stdout); } }

    void exec(const std::string &l, SimHal &h) {
        std::istringstream s(l);
        std::string c, rest;
        s >> c;
        std::getline(s >> std::ws, rest);
        std::istringstream a(rest);
        bool before = failed;
        if (c == "wait") until = h.ms() + atoi(rest.c_str());
        else if (c == "wait_text") {  // wait_text <ms> <text>
            int ms; a >> ms; std::getline(a >> std::ws, waiting_text);
            until = h.ms() + ms;
            return;
        } else if (c == "tap") { int x, y; a >> x >> y; press(x, y, 40); }
        else if (c == "hold") { int x, y, t; a >> x >> y >> t; press(x, y, t); }
        else if (c == "drag") {
            int x1, y1, x2, y2, t = 150; a >> x1 >> y1 >> x2 >> y2 >> t;
            path.clear(); step = 0;
            int n = std::max(3, t / 10);
            for (int i = 0; i <= n; i++) path.push_back({x1 + (x2 - x1) * i / n, y1 + (y2 - y1) * i / n, 1});
            for (int i = 0; i < 4; i++) path.push_back({x2, y2, 0});
        } else if (c == "tap_text" || c == "scroll_to") {
            lv_obj_t *o = find_text(rest);
            if (!o) fail("no such text on screen: " + rest);
            else {
                lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF);
                lv_obj_update_layout(o);
                lv_area_t r;
                lv_obj_get_coords(o, &r);
                if (c == "tap_text") press((r.x1 + r.x2) / 2, (r.y1 + r.y2) / 2, 40);
            }
        } else if (c == "expect") { if (!find_text(rest)) fail("expected text: " + rest); }
        else if (c == "expect_not") { if (find_text(rest)) fail("unexpected text: " + rest); }
        else if (c == "open") nav::open(rest);
        else if (c == "back") nav::back();
        else if (c == "home") nav::home();
        else if (c == "crash") { fflush(nullptr); std::_Exit(0); }  // a start that never became healthy
        else if (c == "close") nav::close_app(rest);
        else if (c == "expect_app") { if (nav::current_app() != (rest == "home" ? "" : rest)) fail("current app is '" + nav::current_app() + "', expected " + rest); }
        else if (c == "type") { if (!ui::inject_text(rest.c_str())) fail("no text field is open"); }
        else if (c == "set") { std::string k, v; a >> k; std::getline(a >> std::ws, v); settings::set(k, v); }
        else if (c == "expect_setting") { std::string k, v; a >> k; std::getline(a >> std::ws, v); if (settings::get(k) != v) fail(k + " is '" + settings::get(k) + "', expected '" + v + "'"); }
        else if (c == "apply") { os::apply_display(); nav::rebuild(); }
        else if (c == "notify") notifications::push("pc", rest, "Simulator test notification", "info");
        else if (c == "shot") { lv_refr_now(nullptr); if (!write_png(shots + "/" + rest + ".png")) fail("cannot write " + rest); }
        else if (c == "dump") {
            lv_obj_t *none = nullptr;
            for (lv_obj_t *r : {lv_screen_active(), lv_layer_top(), lv_layer_sys()})
                walk(r, [](lv_obj_t *o) { std::string t = text_of(o); if (!t.empty()) printf("| %s\n", t.c_str()); return false; }, none);
        } else if (c == "hit") {  // the widget chain under a point, for layout debugging
            lv_point_t at{};
            a >> at.x >> at.y;
            lv_obj_t *o = nullptr;
            for (lv_obj_t *r : {lv_layer_sys(), lv_layer_top(), lv_screen_active()}) if (!o) o = lv_indev_search_obj(r, &at);
            for (; o; o = lv_obj_get_parent(o))
                printf("| %dx%d%s%s%s top %d bottom %d \"%s\"\n", (int)lv_obj_get_width(o), (int)lv_obj_get_height(o), lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) ? " scroll" : "",
                       lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLL_CHAIN_VER) ? " chain" : "", lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE) ? " click" : "", (int)lv_obj_get_scroll_top(o), (int)lv_obj_get_scroll_bottom(o), text_of(o).c_str());
        } else if (c == "stats") {
            lv_mem_monitor_t mon;
            lv_mem_monitor(&mon);
            printf("flushed_px %llu recents %d\n", (unsigned long long)g_flushed_px, (int)nav::recents().size());
        } else if (c == "search_port") link::set_discovery_port(atoi(rest.c_str()));
        else if (c == "search") {  // prints the computers that answer
            link::discover([](std::vector<FoundPc> all) { for (auto &f : all) printf("found %s at %s\n", f.name.c_str(), f.host.c_str()); printf("search done\n"); });
        } else if (c == "quit") quit = true;
        else fail("unknown command: " + c);
        if (failed == before || !interactive) ok(); else failed = before;
    }
};

int main(int argc, char **argv) {
    std::string state = "simulator/state", script_path, cmds;
    int scale = 2;
    bool headless = false, fast = false, boot = true, setup = true, from_stdin = false;
    Script script;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--state") state = next();
        else if (a == "--scale") scale = std::max(1, atoi(next().c_str()));
        else if (a == "--headless") headless = true;
        else if (a == "--fast") fast = true;
        else if (a == "--no-boot") boot = false;
        else if (a == "--no-setup") setup = false;
        else if (a == "--script") script_path = next();
        else if (a == "--do") cmds = next();
        else if (a == "--stdin") from_stdin = true;
        else if (a == "--shots") script.shots = next();
        else {
            printf("pocketos-sim [--scale N] [--state DIR] [--headless] [--fast] [--no-boot] [--no-setup]\n"
                   "             [--script FILE | --do \"cmd; cmd\" | --stdin] [--shots DIR]\n");
            return a == "--help" ? 0 : 2;
        }
    }
    bool scripted = !script_path.empty() || !cmds.empty() || from_stdin;
    if (!script_path.empty()) {
        std::ifstream f(script_path);
        if (!f) { printf("cannot open %s\n", script_path.c_str()); return 2; }
        for (std::string l; std::getline(f, l);) { if (!l.empty() && l.back() == '\r') l.pop_back(); script.lines.push_back(l); }
    }
    std::stringstream ss(cmds);
    for (std::string l; std::getline(ss, l, ';');) { l.erase(0, l.find_first_not_of(' ')); script.lines.push_back(l); }
    if (from_stdin) {
        script.interactive = true;
        std::thread([&script] {
            for (std::string l; std::getline(std::cin, l);) { std::lock_guard<std::mutex> g(script.m); script.lines.push_back(l); }
            std::lock_guard<std::mutex> g(script.m);
            script.lines.push_back("quit");
        }).detach();
    }

    SDL_Window *win = nullptr;
    SDL_Renderer *ren = nullptr;
    SDL_Texture *tex = nullptr;
    int tw = 0;
    SDL_SetMainReady();
    if (!headless) {
        if (SDL_Init(SDL_INIT_VIDEO) != 0) { printf("SDL: %s\n", SDL_GetError()); return 1; }
        win = SDL_CreateWindow("PocketOS Simulator", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 240 * scale, 320 * scale, 0);
        ren = SDL_CreateRenderer(win, -1, 0);
        SDL_StartTextInput();
    }

    static SimHal hw(state, !headless, fast);
    set_hal(&hw);
    lv_init();
    lv_tick_set_cb([] { return hal().ms(); });
    lv_display_t *disp = lv_display_create(240, 320);
    static uint8_t b1[320 * 40 * 2], b2[320 * 40 * 2];  // same partial buffers as the firmware
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(disp, b1, b2, sizeof b1, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(disp, flush);
    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, [](lv_indev_t *, lv_indev_data_t *d) {
        d->point.x = g_touch.x;
        d->point.y = g_touch.y;
        d->state = g_touch.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
        if (g_touch.down) os::user_activity();
    });
    lv_timer_set_period(lv_indev_get_read_timer(in), 10);

    os::start(boot, setup);
    bool running = true;
    int shown_light = -1;
    while (running) {
        if (!headless) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_QUIT) running = false;
                if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) g_touch = {e.button.x / scale, e.button.y / scale, e.type == SDL_MOUSEBUTTONDOWN};
                if (e.type == SDL_MOUSEMOTION && g_touch.down) { g_touch.x = e.motion.x / scale; g_touch.y = e.motion.y / scale; }
                if (e.type == SDL_TEXTINPUT) ui::inject_text(e.text.text);
                if (e.type == SDL_KEYDOWN) {
                    if (e.key.keysym.sym == SDLK_BACKSPACE) ui::inject_text("", true);
                    if (e.key.keysym.sym == SDLK_RETURN) ui::inject_text("\n");
                    if (e.key.keysym.sym == SDLK_ESCAPE) nav::back();
                    if (e.key.keysym.sym == SDLK_HOME) nav::home();
                }
            }
        }
        os::tick();
        if (scripted) { script.run(hw); if (script.quit) running = false; }
        if (hw.reboot_requested) { printf("restart requested\n"); running = false; }
        if (!headless && (g_dirty || shown_light != hw.backlight)) {
            if (tw != g_w || !tex) {
                if (tex) SDL_DestroyTexture(tex);
                tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, g_w, g_h);
                SDL_SetWindowSize(win, g_w * scale, g_h * scale);
                tw = g_w;
            }
            int light = hw.backlight;
            Uint8 m = light ? (Uint8)(70 + 185 * light / 100) : 0;
            SDL_SetTextureColorMod(tex, m, m, m);
            SDL_UpdateTexture(tex, nullptr, g_fb, g_w * 2);
            SDL_RenderClear(ren);
            SDL_RenderCopy(ren, tex, nullptr, nullptr);
            SDL_RenderPresent(ren);
            g_dirty = false;
            shown_light = light;
        }
        if (fast) hw.advance(5); else SDL_Delay(4);
    }
    fflush(stdout);
    hw.kv_set("system", "boots", "0");  // a clean exit is not a failed start
    // Network threads are detached; leave without running their destructors.
    fflush(nullptr);
    std::_Exit(script.failed ? 1 : 0);  // quick_exit does not exist on macOS
}
