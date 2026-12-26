#include "calc_eval.h"
#include "tools.h"

namespace pos {
using namespace ui;

namespace {
struct Entry { std::string expr, result; double value; };
std::vector<Entry> g_history;  // newest first
bool g_loaded = false;
constexpr size_t kHistory = 20, kMaxExpr = 60;

void load() {
    if (g_loaded) return;
    g_loaded = true;
    std::string raw;
    if (!store::read("calculator.json", raw)) return;
    Json j = Json::parse(raw);
    j["history"].each([](JsonRef e) {
        if (g_history.size() < kHistory) g_history.push_back({clean_text(e["e"].str()), clean_text(e["r"].str()), e["v"].num()});
    });
}

void save() {
    Json j, a = Json::array();
    for (auto &h : g_history) { Json e; e.set("e", h.expr).set("r", h.result).set("v", h.value); a.push(std::move(e)); }
    j.set("history", std::move(a));
    store::write("calculator.json", j.dump());
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_op(char c) { return c == '+' || c == '-' || c == '*' || c == '/'; }

std::string pretty(const std::string &e, double answer = 0) {
    std::string s;
    for (char c : e) {
        if (c == '*') s += "\xC3\x97";
        else if (c == '/') s += "\xC3\xB7";
        else if (c == '-') s += "\xE2\x80\x93";
        else if (c == 'A') s += calc::format_number(answer);
        else s += c;
    }
    return s;
}

class Calculator : public Screen {
public:
    void build(lv_obj_t *root) override {
        load();
        Page p = page(root, "Calculator", ICON_HISTORY, [this] { nav::push(history()); });
        lv_obj_remove_flag(p.body, LV_OBJ_FLAG_SCROLLABLE);
        bool wide = landscape();
        lv_obj_set_style_pad_bottom(p.body, wide ? 4 : 0, 0);
        lv_obj_set_style_pad_row(p.body, 4, 0);
        lv_obj_set_flex_flow(p.body, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_column(p.body, 8, 0);

        // ---- display ----
        lv_obj_t *d = box(p.body);
        lv_obj_t *text = box(d);
        lv_obj_t *del;
        if (wide) {
            lv_obj_set_size(d, 104, lv_pct(100));
            lv_obj_set_size(text, lv_pct(100), 90);
            del = button(d, "", nullptr, Btn::Normal, ICON_DELETE);
            lv_obj_set_width(del, lv_pct(100));
            lv_obj_align(del, LV_ALIGN_BOTTOM_MID, 0, 0);
        } else {
            lv_obj_set_width(d, lv_pct(100));
            grow(d);
            lv_obj_set_size(text, 220 - 44, lv_pct(100));
            del = icon_button(d, ICON_DELETE, nullptr, 40);
            lv_obj_align(del, LV_ALIGN_RIGHT_MID, 4, 0);
        }
        on_event(del, LV_EVENT_SHORT_CLICKED, [this](lv_event_t *) { sound_tap(); key('<'); });
        on_event(del, LV_EVENT_LONG_PRESSED_REPEAT, [this](lv_event_t *) { key('<'); });
        // Right aligned and clipped: the end of a long expression matters more than its start.
        expr_l_ = label(text, "", Font::Title);
        result_l_ = label(text, "", Font::Big);
        lv_obj_align(expr_l_, LV_ALIGN_TOP_RIGHT, 0, wide ? 8 : 0);
        lv_obj_align(result_l_, LV_ALIGN_BOTTOM_RIGHT, 0, wide ? -8 : 0);

        // ---- keys ----
        const char *keys = wide ? "789/C456*(123-)0.%+=" : "C()/789*456-123+0.%=";
        int cols = wide ? 5 : 4, rows = 20 / cols, gap = wide ? 4 : 3;
        int w = ((wide ? 300 - 104 - 8 : 220) + gap) / cols - gap, h = 36;
        lv_obj_t *grid = box(p.body);
        lv_obj_set_size(grid, cols * (w + gap), rows * (h + gap) - gap);
        for (int i = 0; i < 20; i++) {
            char k = keys[i];
            lv_obj_t *b = button(grid, "", [this, k] { key(k); }, k == '=' ? Btn::Primary : Btn::Normal);
            lv_obj_set_size(b, w, h);
            lv_obj_set_style_pad_all(b, 0, 0);
            lv_obj_set_pos(b, i % cols * (w + gap), i / cols * (h + gap));
            lv_obj_t *t = label(b, pretty(std::string(1, k)), Font::Title);
            if (is_digit(k) || k == '.' || k == '=') continue;
            lv_obj_set_style_bg_color(b, pal().surface, 0);
            color(t, k == 'C' ? pal().danger : pal().info);
        }
        show();
    }

private:
    void key(char k) {
        bool number = is_digit(k) || k == '.';
        error_.clear();
        if (k == 'C') { expr_.clear(); done_ = false; }
        else if (k == '=') error_ = equals();
        else if (k == '<') {
            if (done_) done_ = false;  // back to editing the same expression
            else if (!expr_.empty()) expr_.pop_back();
        } else {
            if (done_) {  // an operator continues from the result, a number starts again
                done_ = false;
                if (number || k == '(') expr_.clear();
                else { expr_ = "A"; answer_ = result_; }
            }
            if (expr_ == "A" && number) expr_.clear();
            if (expr_.size() >= kMaxExpr) { toast("The expression is full"); return; }
            append(k);
        }
        show();
    }

    // Keeps the expression well formed, so that mistakes are rare in the first place.
    void append(char c) {
        char last = expr_.empty() ? 0 : expr_.back();
        if (c == '.') {  // one point per number
            size_t i = expr_.size();
            while (i > 0 && is_digit(expr_[i - 1])) i--;
            if (i > 0 && expr_[i - 1] == '.') return;
            if (!is_digit(last)) expr_ += '0';
        } else if (is_op(c)) {
            // A new operator replaces the last one, except a minus after a multiplication or division.
            if (is_op(last) && !(c == '-' && (last == '*' || last == '/')))
                while (!expr_.empty() && is_op(expr_.back())) expr_.pop_back();
            if (c != '-' && (expr_.empty() || expr_.back() == '(')) return;
        } else if (c == ')') {
            int open = 0;
            for (char x : expr_) open += x == '(' ? 1 : x == ')' ? -1 : 0;
            if (open <= 0 || is_op(last) || last == '(') return;
        } else if (c == '%') {
            if (!last || is_op(last) || last == '(') return;
        }
        expr_ += c;
    }

    std::string equals() {
        if (done_) return "";
        calc::Result r = calc::evaluate(expr_, answer_);
        if (r.status == calc::Status::Empty) return "";
        if (r.status != calc::Status::Ok) return calc::message(r.status);
        std::string e = pretty(expr_, answer_), text = calc::format_number(r.value);
        if (g_history.empty() || g_history.front().expr != e || g_history.front().result != text) {
            g_history.insert(g_history.begin(), Entry{e, text, r.value});
            if (g_history.size() > kHistory) g_history.pop_back();
            save();
        }
        result_ = r.value;
        done_ = true;
        return "";
    }

    void show() {
        std::string preview;
        if (!error_.empty()) preview = error_;
        else if (done_) preview = calc::format_number(result_);
        else if (expr_.find_first_of("+-*/%(") != std::string::npos) {
            calc::Result r = calc::evaluate(expr_, answer_);
            if (r.status == calc::Status::Ok) preview = "= " + calc::format_number(r.value);
        }
        set_text(expr_l_, expr_.empty() ? "0" : pretty(expr_, answer_));
        color(expr_l_, done_ ? pal().muted : pal().text);
        set_text(result_l_, preview);
        color(result_l_, !error_.empty() ? pal().danger : done_ ? pal().text : pal().muted);
        size_t fits = landscape() ? 7 : 11;
        // Errors wrap; numbers never do.
        lv_obj_set_width(result_l_, error_.empty() ? LV_SIZE_CONTENT : lv_pct(100));
        lv_obj_set_style_text_align(result_l_, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_font(result_l_, font(!error_.empty() ? Font::Body : preview.size() > fits ? landscape() ? (preview.size() > 12 ? Font::Small : Font::Body) : Font::Title : Font::Big), 0);
    }

    ScreenPtr history() {
        return simple([this](SimpleScreen *s, lv_obj_t *root) {
            Page p = page(root, "History", g_history.empty() ? nullptr : ICON_TRASH_2, [s] {
                confirm("Clear history?", "", "Clear", Btn::Danger, s->guard([s] { g_history.clear(); save(); s->refresh(); }));
            });
            if (g_history.empty()) { empty_state(p.body, ICON_HISTORY, "No results yet", "Finished calculations appear here."); return; }
            for (auto &h : g_history) {
                double v = h.value;
                Row r = row(p.body, nullptr, h.result, h.expr);
                pressable(r.obj);
                on_click(r.obj, [this, v] {  // continue with this result
                    answer_ = v;
                    expr_ = "A";
                    done_ = false;
                    show();
                    nav::back();
                });
            }
        });
    }

    std::string error_;
    std::string expr_;    // 'A' stands for answer_ at full precision
    double answer_ = 0, result_ = 0;
    bool done_ = false;   // the result of expr_ is on the display
    lv_obj_t *expr_l_ = nullptr, *result_l_ = nullptr;
};
}  // namespace

void add_calculator() {
    apps::add({"calculator", "Calculator", ICON_CALCULATOR, 0x5A6272, "Tools", "Everyday arithmetic with history", [] { return ScreenPtr(new Calculator); }, true});
}
}  // namespace pos
