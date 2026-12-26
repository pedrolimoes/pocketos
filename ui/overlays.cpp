// Dialogs, toasts, pickers and the on-screen keyboard. They live on the top
// layer above every app and stack in the order they were opened.
#include <cstring>

#include "kit.h"
#include "pos/os.h"

namespace pos::ui {

namespace {
struct Overlay { lv_obj_t *root; Fn on_dismiss; };
std::vector<Overlay> g_stack;
lv_obj_t *g_toast;
lv_obj_t *g_input_area;  // text area of the open keyboard, for injected keystrokes
std::string g_input_start;  // its text when it was opened
}

bool overlay_open() { return !g_stack.empty(); }

static void remove_overlay(lv_obj_t *root) {
    for (size_t i = 0; i < g_stack.size(); i++)
        if (g_stack[i].root == root) { g_stack.erase(g_stack.begin() + i); break; }
    lv_obj_delete_async(root);
    lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
}

bool close_overlay() {
    if (g_stack.empty()) return false;
    Overlay o = g_stack.back();
    remove_overlay(o.root);
    if (o.on_dismiss) o.on_dismiss();
    return true;
}

static lv_obj_t *scrim(Fn on_dismiss) {
    lv_obj_t *s = box(lv_layer_top());
    lv_obj_set_size(s, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s, LV_OPA_60, 0);
    lv_obj_set_style_text_color(s, pal().text, 0);
    lv_obj_set_style_text_font(s, font(Font::Body), 0);
    lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
    g_stack.push_back({s, std::move(on_dismiss)});
    return s;
}

static lv_obj_t *sheet(lv_obj_t *root) {
    lv_obj_t *c = card(root);
    lv_obj_set_width(c, LV_MIN(lv_display_get_horizontal_resolution(nullptr) - 24, 260));
    lv_obj_set_style_pad_all(c, 14, 0);
    lv_obj_set_style_radius(c, 14, 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_border_color(c, pal().line, 0);
    lv_obj_center(c);
    return c;
}

bool ask_unsaved(Fn then) {
    if (!g_input_area || g_stack.empty() || lv_textarea_get_one_line(g_input_area)) return false;
    lv_obj_t *root = lv_obj_get_parent(g_input_area);
    bool open = false;
    for (auto &o : g_stack) open |= o.root == root;
    if (!open || g_input_start == lv_textarea_get_text(g_input_area)) return false;
    // The question is already on screen: back closes it, going home waits for the answer.
    if (g_stack.back().root != root) return then != nullptr;
    confirm("Discard text?", "What you wrote is not saved yet.", "Discard", Btn::Danger, [root, then] {
        remove_overlay(root);
        if (then) then();
    });
    return true;
}

void confirm(const std::string &title, const std::string &text, const std::string &action, Btn kind, Fn yes, Fn no) {
    lv_obj_t *root = scrim(no), *c = sheet(root);
    lv_obj_set_style_pad_row(c, 8, 0);
    lv_obj_t *t = label(c, title, Font::Title);
    lv_obj_set_width(t, lv_pct(100));
    if (!text.empty()) {
        lv_obj_t *wrap = column(c, 0);
        lv_obj_set_style_max_height(wrap, lv_display_get_vertical_resolution(nullptr) - 150, 0);
        lv_obj_add_flag(wrap, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(wrap, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_width(muted(wrap, text, Font::Body), lv_pct(100));
    }
    lv_obj_t *b = line(c, 8);
    lv_obj_set_style_margin_top(b, 6, 0);
    if (yes || no) {
        lv_obj_t *cancel = button(b, "Cancel", [] { close_overlay(); });
        grow(cancel);
    }
    grow(button(b, action, [root, yes] { remove_overlay(root); if (yes) yes(); }, kind));
}

void alert(const std::string &title, const std::string &text) { confirm(title, text, "OK", Btn::Normal, nullptr); }

void choose(const std::string &title, const std::vector<std::string> &options, int selected, std::function<void(int)> fn) {
    lv_obj_t *root = scrim(nullptr), *c = sheet(root);
    on_click(root, [] { close_overlay(); });
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    label(c, title, Font::Title);
    lv_obj_t *list = column(c, 4);
    lv_obj_set_style_max_height(list, lv_display_get_vertical_resolution(nullptr) - 90, 0);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < (int)options.size(); i++) {
        lv_obj_t *r = line(list, 8);
        lv_obj_set_height(r, 38);
        lv_obj_set_style_radius(r, 8, 0);
        lv_obj_set_style_pad_hor(r, 8, 0);
        pressable(r);
        lv_obj_t *t = label(r, options[i], i == selected ? Font::Medium : Font::Body);
        lv_obj_set_width(t, 10);
        grow(t);
        one_line(t);
        if (i == selected) { color(t, pal().accent); color(icon(r, ICON_CHECK, 16), pal().accent); }
        on_click(r, [root, fn, i] { remove_overlay(root); fn(i); });
    }
}

void toast(const std::string &text, const char *glyph) {
    if (g_toast) lv_obj_delete(g_toast);
    lv_obj_t *t = line(lv_layer_sys(), 8);
    g_toast = t;
    on_event(t, LV_EVENT_DELETE, [t](lv_event_t *) { if (g_toast == t) g_toast = nullptr; });
    lv_obj_set_width(t, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(t, lv_display_get_horizontal_resolution(nullptr) - 20, 0);
    lv_obj_set_style_bg_color(t, pal().raised, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(t, 1, 0);
    lv_obj_set_style_border_color(t, pal().line, 0);
    lv_obj_set_style_radius(t, 12, 0);
    lv_obj_set_style_pad_hor(t, 12, 0);
    lv_obj_set_style_pad_ver(t, 8, 0);
    lv_obj_set_style_text_color(t, pal().text, 0);
    lv_obj_align(t, LV_ALIGN_BOTTOM_MID, 0, -22);
    if (glyph) color(icon(t, glyph, 16), pal().accent);
    lv_obj_t *l = label(t, text);
    lv_obj_set_style_max_width(l, lv_display_get_horizontal_resolution(nullptr) - (glyph ? 72 : 46), 0);
    lv_obj_delete_delayed(t, 2400);
}

// ---- keyboard ----
// Keys are drawn by one button matrix; a bubble above the finger shows the key,
// because a 24 px key disappears under a fingertip.
namespace {
#define BK ICON_DELETE
#define SH ICON_ARROW_BIG_UP
#define SP ICON_SPACE
const char *const kLower[] = {"q","w","e","r","t","y","u","i","o","p","\n","a","s","d","f","g","h","j","k","l","\n",SH,"z","x","c","v","b","n","m",BK,"\n","123","\xC3\xA1\xC3\xA7",",",SP,".",ICON_CORNER_DOWN_LEFT,""};
const char *const kUpper[] = {"Q","W","E","R","T","Y","U","I","O","P","\n","A","S","D","F","G","H","J","K","L","\n",SH,"Z","X","C","V","B","N","M",BK,"\n","123","\xC3\xA1\xC3\xA7",",",SP,".",ICON_CORNER_DOWN_LEFT,""};
const char *const kSym1[] = {"1","2","3","4","5","6","7","8","9","0","\n","@","#","$","%","&","-","+","(",")","/","\n","#+=","*","\"","'",":",";","!","?",BK,"\n","abc","\xC3\xA1\xC3\xA7",",",SP,".",ICON_CORNER_DOWN_LEFT,""};
const char *const kSym2[] = {"[","]","{","}","<",">","\\","|","_","~","\n","`","^","=","\xE2\x80\xA2","\xC2\xB0","\xC2\xA3","\xC2\xA5","\xC2\xA7","\xC2\xAB","\xC2\xBB","\n","123","*","\"","'",":",";","!","?",BK,"\n","abc","\xC3\xA1\xC3\xA7",",",SP,".",ICON_CORNER_DOWN_LEFT,""};
const char *const kAccent[] = {"\xC3\xA1","\xC3\xA0","\xC3\xA2","\xC3\xA3","\xC3\xA4","\xC3\xA9","\xC3\xA8","\xC3\xAA","\xC3\xAB","\xC3\xA7","\n","\xC3\xAD","\xC3\xAC","\xC3\xAE","\xC3\xAF","\xC3\xB3","\xC3\xB2","\xC3\xB4","\xC3\xB5","\xC3\xB6","\xC3\xB1","\n",SH,"\xC3\xBA","\xC3\xB9","\xC3\xBB","\xC3\xBC","\xC3\xBD","\xC3\x9F","\xC3\xB8",BK,"\n","abc","123",",",SP,".",ICON_CORNER_DOWN_LEFT,""};
const char *const kDigits[] = {"1","2","3","\n","4","5","6","\n","7","8","9","\n",".","0",BK,""};

struct Kb {
    lv_obj_t *root, *area, *matrix, *bubble, *bubble_text;
    const char *const *map;
    bool shift = false, caps = false, multiline;
    std::function<void()> submit;

    void use(const char *const *m) {
        map = m;
        lv_buttonmatrix_set_map(matrix, (const char **)m);
        int i = 0;
        for (const char *const *p = m; **p; p++) {
            if (!strcmp(*p, "\n")) continue;
            bool special = is_special(*p);
            lv_buttonmatrix_set_button_width(matrix, i, !strcmp(*p, SP) ? 5 : (!strcmp(*p, "\xC3\xA1\xC3\xA7") || !strcmp(*p, "abc") || !strcmp(*p, "123") || !strcmp(*p, ICON_CORNER_DOWN_LEFT) || !strcmp(*p, SH) || !strcmp(*p, BK) || !strcmp(*p, "#+=")) ? 3 : 2);
            if (special) lv_buttonmatrix_set_button_ctrl(matrix, i, LV_BUTTONMATRIX_CTRL_CHECKED);
            if (strcmp(*p, BK)) lv_buttonmatrix_set_button_ctrl(matrix, i, LV_BUTTONMATRIX_CTRL_NO_REPEAT);
            i++;
        }
    }
    static bool is_special(const char *k) {
        return !strcmp(k, SH) || !strcmp(k, BK) || !strcmp(k, "123") || !strcmp(k, "abc") || !strcmp(k, "#+=") || !strcmp(k, "\xC3\xA1\xC3\xA7") || !strcmp(k, ICON_CORNER_DOWN_LEFT);
    }
    void key(const char *k) {
        if (!strcmp(k, BK)) lv_textarea_delete_char(area);
        else if (!strcmp(k, SH)) {
            if (map == kAccent) { use(kUpper); return; }
            if (shift && !caps) caps = true; else { shift = !shift; caps = false; }
            use(shift || caps ? kUpper : kLower);
        } else if (!strcmp(k, "123")) use(kSym1);
        else if (!strcmp(k, "#+=")) use(kSym2);
        else if (!strcmp(k, "abc")) { shift = caps = false; use(kLower); }
        else if (!strcmp(k, "\xC3\xA1\xC3\xA7")) use(kAccent);
        else if (!strcmp(k, ICON_CORNER_DOWN_LEFT)) { if (multiline) lv_textarea_add_char(area, '\n'); else submit(); }
        else {
            lv_textarea_add_text(area, !strcmp(k, SP) ? " " : k);
            if (shift && !caps && map == kUpper) { shift = false; use(kLower); }
        }
    }
};
}  // namespace

void input(const InputOptions &o, std::function<void(const std::string &)> done) {
    lv_obj_t *root = scrim(nullptr);
    lv_obj_set_style_bg_color(root, pal().bg, 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 6, 0);
    lv_obj_set_style_pad_row(root, 6, 0);
    int hres = lv_display_get_horizontal_resolution(nullptr), vres = lv_display_get_vertical_resolution(nullptr);
    bool wide = hres > vres;

    lv_obj_t *head = line(root, 4);
    icon_button(head, ICON_X, [] { if (!ask_unsaved()) close_overlay(); });
    lv_obj_t *t = label(head, o.title, Font::Medium);
    lv_obj_set_width(t, 10);
    grow(t);
    one_line(t);

    auto kb = std::make_shared<Kb>();
    kb->root = root;
    kb->multiline = o.multiline;
    lv_obj_t *a = lv_textarea_create(root);
    kb->area = a;
    g_input_area = a;
    lv_obj_set_width(a, lv_pct(100));
    lv_textarea_set_one_line(a, !o.multiline);
    if (o.multiline) grow(a);
    lv_textarea_set_password_mode(a, o.password);
    lv_textarea_set_max_length(a, (uint32_t)o.max);
    if (o.numeric) lv_textarea_set_accepted_chars(a, "0123456789.");
    lv_textarea_set_text(a, o.value.c_str());
    g_input_start = lv_textarea_get_text(a);
    lv_textarea_set_placeholder_text(a, o.placeholder.c_str());
    lv_obj_set_style_text_color(a, pal().muted, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_bg_color(a, pal().surface, 0);
    lv_obj_set_style_bg_opa(a, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(a, 1, 0);
    lv_obj_set_style_border_color(a, pal().accent, 0);
    lv_obj_set_style_radius(a, kRadius, 0);
    lv_obj_set_style_pad_all(a, 9, 0);
    lv_obj_set_style_border_color(a, pal().accent, (int)LV_PART_CURSOR | (int)LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(a, 2, (int)LV_PART_CURSOR | (int)LV_STATE_FOCUSED);
    lv_obj_set_style_border_side(a, LV_BORDER_SIDE_LEFT, (int)LV_PART_CURSOR | (int)LV_STATE_FOCUSED);
    lv_obj_set_style_anim_duration(a, 500, (int)LV_PART_CURSOR | (int)LV_STATE_FOCUSED);
    lv_obj_add_state(a, LV_STATE_FOCUSED);
    if (!o.multiline) { lv_obj_t *fill = box(root); lv_obj_set_width(fill, 1); grow(fill); }

    kb->submit = [root, a, done] {
        std::string v = lv_textarea_get_text(a);
        remove_overlay(root);
        done(v);
    };
    button(head, o.action, [kb] { kb->submit(); }, Btn::Primary);

    lv_obj_t *m = lv_buttonmatrix_create(root);
    kb->matrix = m;
    lv_obj_set_size(m, lv_pct(100), wide ? 144 : 176);
    lv_obj_set_style_pad_gap(m, 3, 0);
    lv_obj_set_style_text_font(m, font(Font::Title), LV_PART_ITEMS);
    lv_obj_set_style_text_color(m, pal().text, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(m, pal().raised, LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_radius(m, 6, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(m, pal().surface, (int)LV_PART_ITEMS | (int)LV_STATE_CHECKED);
    lv_obj_set_style_text_font(m, font(Font::Medium), (int)LV_PART_ITEMS | (int)LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(m, pal().accent, (int)LV_PART_ITEMS | (int)LV_STATE_PRESSED);
    lv_obj_set_style_text_color(m, pal().on_accent, (int)LV_PART_ITEMS | (int)LV_STATE_PRESSED);
    kb->use(o.numeric ? kDigits : kLower);

    lv_obj_t *b = box(root);
    kb->bubble = b;
    lv_obj_add_flag(b, LV_OBJ_FLAG_FLOATING);
    lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_size(b, 36, 40);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_bg_color(b, pal().accent, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    kb->bubble_text = label(b, "", Font::Big);
    color(kb->bubble_text, pal().on_accent);
    lv_obj_center(kb->bubble_text);

    on_event(m, LV_EVENT_VALUE_CHANGED, [kb](lv_event_t *) {
        uint32_t id = lv_buttonmatrix_get_selected_button(kb->matrix);
        const char *k = lv_buttonmatrix_get_button_text(kb->matrix, id);
        if (k) { sound_tap(); kb->key(std::string(k).c_str()); }
    });
    auto show = [kb](lv_event_t *) {
        uint32_t id = lv_buttonmatrix_get_selected_button(kb->matrix);
        const char *k = id == LV_BUTTONMATRIX_BUTTON_NONE ? nullptr : lv_buttonmatrix_get_button_text(kb->matrix, id);
        if (!k || Kb::is_special(k) || !strcmp(k, SP) || (uint8_t)k[0] >= 0x80) { lv_obj_add_flag(kb->bubble, LV_OBJ_FLAG_HIDDEN); return; }
        lv_point_t p;
        lv_indev_get_point(lv_indev_active(), &p);
        set_text(kb->bubble_text, k);
        int w = lv_display_get_horizontal_resolution(nullptr);
        lv_obj_set_pos(kb->bubble, LV_CLAMP(0, p.x - 24, w - 48), p.y - 80);
        lv_obj_remove_flag(kb->bubble, LV_OBJ_FLAG_HIDDEN);
    };
    on_event(m, LV_EVENT_PRESSED, show);
    on_event(m, LV_EVENT_PRESSING, show);
    auto hide = [kb](lv_event_t *) { lv_obj_add_flag(kb->bubble, LV_OBJ_FLAG_HIDDEN); };
    on_event(m, LV_EVENT_RELEASED, hide);
    on_event(m, LV_EVENT_PRESS_LOST, hide);
    on_event(root, LV_EVENT_DELETE, [kb](lv_event_t *) { if (g_input_area == kb->area) g_input_area = nullptr; });
}

// Text typed on the host keyboard while the simulator shows an input field.
bool inject_text(const char *text, bool backspace) {
    if (!g_input_area || g_stack.empty() || lv_obj_has_flag(lv_obj_get_parent(g_input_area), LV_OBJ_FLAG_HIDDEN)) return false;
    if (backspace) lv_textarea_delete_char(g_input_area); else lv_textarea_add_text(g_input_area, text);
    return true;
}

}  // namespace pos::ui
