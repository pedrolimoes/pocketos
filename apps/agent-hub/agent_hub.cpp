#include <algorithm>
#include <ctime>

#include "../simple.h"
#include "hub.h"

namespace pos {
using namespace ui;

static ScreenPtr run_screen(const std::string &id);

static lv_color_t state_color(const std::string &s) {
    return s == "done" ? pal().ok : s == "failed" ? pal().danger : s == "waiting" ? pal().warn : s == "cancelled" ? pal().muted : pal().accent;
}

static std::string when(int64_t t) {
    int64_t d = (int64_t)time(nullptr) - t;
    if (t <= 0) return "";
    if (d < 60) return "now";
    if (d < 3600) return format("%d min ago", (int)(d / 60));
    if (d < 86400) return format("%d h ago", (int)(d / 3600));
    return format("%d d ago", (int)(d / 86400));
}

static void compose(const std::string &agent, const std::string &project, const std::string &session, const std::string &initial, bool replace_page = false) {
    const hub::Agent *a = hub::agent(agent);
    if (!a || !a->available) { alert("Agent not available", a ? a->reason : "Choose an agent first."); return; }
    if (project.empty()) { alert("No project", "Approve a project folder in the companion app first."); return; }
    InputOptions o;
    o.title = a->name;
    o.placeholder = "What should " + a->name + " do?";
    o.value = initial;
    o.multiline = true;
    o.action = "Send";
    o.max = 4000;
    input(o, [=](const std::string &text) {
        if (text.find_first_not_of(" \n") == std::string::npos) return;
        toast("Sending", ICON_SEND);
        hub::prompt(agent, project, session, text, [replace_page](const std::string &run, const std::string &err) {
            if (!err.empty()) { alert("Prompt not sent", err); return; }
            if (nav::current_app() != "agents") return;
            if (replace_page) nav::back();
            nav::push(run_screen(run));
        });
    });
}

// ---- one run, live ----
class RunScreen : public Screen {
public:
    explicit RunScreen(std::string id) : id_(std::move(id)) {}
    bool keep_awake() const override { hub::Run *r = hub::run(id_); return r && r->active(); }

    void build(lv_obj_t *root) override {
        views_.clear();
        first_ = -1;
        approval_ = nullptr;
        shown_req_.clear();
        hub::Run *r = hub::run(id_);
        Page p = page(root, r && hub::agent(r->agent) ? hub::agent(r->agent)->name : "Task");
        state_ = line(p.header, 6);
        lv_obj_set_width(state_, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_right(state_, 8, 0);
        dot_ = dot(state_, pal().accent);
        state_text_ = muted(state_, "");
        body_ = p.body;
        lv_obj_set_style_pad_row(body_, 8, 0);
        slot_ = column(root, 0);
        lv_obj_set_style_pad_hor(slot_, 8, 0);
        bar_ = line(root, 0);  // one of the two buttons is always hidden
        lv_obj_set_style_pad_hor(bar_, kPad, 0);
        lv_obj_set_style_pad_ver(bar_, 4, 0);
        stop_ = button(bar_, "Stop", [this] {
            confirm("Stop this task?", "Changes the agent already made stay in place.", "Stop", Btn::Danger, [id = id_] { hub::cancel(id); });
        }, Btn::Danger, ICON_SQUARE);
        follow_ = button(bar_, "Follow up", [this] {
            if (hub::Run *r = hub::run(id_)) compose(r->agent, r->project, r->session, "", true);
        }, Btn::Primary, ICON_MESSAGE_CIRCLE);
        grow(stop_);
        grow(follow_);
        sub_ = hub::listen([this](const std::string &run) { if (run == id_) dirty_ = true; });
        // Events can arrive ten times a second; redrawing is limited to five.
        timer_ = Timer(200, [this] { if (dirty_) { dirty_ = false; update(); } });
        update();
        lv_obj_update_layout(body_);
        lv_obj_scroll_to_y(body_, LV_COORD_MAX, LV_ANIM_OFF);
    }

private:
    struct View { lv_obj_t *obj, *text, *glyph; int rev; };

    void update() {
        hub::Run *r = hub::run(id_);
        if (!r) { nav::back(); return; }
        set_text(state_text_, hub::state_text(*r));
        lv_obj_set_style_bg_color(dot_, state_color(r->state), 0);
        (r->active() ? lv_obj_remove_flag : lv_obj_add_flag)(stop_, LV_OBJ_FLAG_HIDDEN);
        (r->active() || r->session.empty() ? lv_obj_add_flag : lv_obj_remove_flag)(follow_, LV_OBJ_FLAG_HIDDEN);

        bool at_end = lv_obj_get_scroll_bottom(body_) < 30;
        if (first_ < 0) first_ = r->dropped;
        while (first_ < r->dropped && !views_.empty()) { lv_obj_delete(views_.front().obj); views_.pop_front(); first_++; }
        first_ = r->dropped;
        for (size_t i = 0; i < r->entries.size(); i++) {
            hub::Entry &e = r->entries[i];
            if (i >= views_.size()) views_.push_back(make(e));
            else if (views_[i].rev != e.rev) refresh(views_[i], e);
        }
        show_approval(*r);
        if (at_end) { lv_obj_update_layout(body_); lv_obj_scroll_to_y(body_, LV_COORD_MAX, LV_ANIM_OFF); }
    }

    View make(hub::Entry &e) {
        View v{};
        if (e.kind == hub::Entry::Tool) {
            v.obj = line(body_, 8);
            v.glyph = icon(v.obj, ICON_WRENCH, 16);
            v.text = label(v.obj, "", Font::Small);
            lv_obj_set_width(v.text, 10);
            grow(v.text);
            one_line(v.text);
        } else {
            bool user = e.kind == hub::Entry::User;
            v.obj = column(body_, 0);
            if (user) {
                lv_obj_set_style_bg_color(v.obj, pal().raised, 0);
                lv_obj_set_style_bg_opa(v.obj, LV_OPA_COVER, 0);
                lv_obj_set_style_radius(v.obj, kRadius, 0);
                lv_obj_set_style_pad_all(v.obj, 8, 0);
            }
            v.text = label(v.obj, "", e.kind == hub::Entry::Result ? Font::Small : Font::Body);
            lv_obj_set_width(v.text, lv_pct(100));
            if (e.kind == hub::Entry::Error) color(v.text, pal().danger);
            if (e.kind == hub::Entry::Result) color(v.text, pal().muted);
        }
        refresh(v, e);
        return v;
    }
    void refresh(View &v, hub::Entry &e) {
        v.rev = e.rev;
        if (e.kind == hub::Entry::Tool) {
            set_text(v.text, e.detail.empty() ? e.text : e.text + "  " + e.detail);
            color(v.text, pal().muted);
            set_text(v.glyph, e.status == "ok" ? ICON_CHECK : e.status == "error" ? ICON_X : ICON_WRENCH);
            color(v.glyph, e.status == "ok" ? pal().ok : e.status == "error" ? pal().danger : pal().accent);
            return;
        }
        std::string t = e.text;
        while (!t.empty() && t.back() == '\n') t.pop_back();
        t.erase(0, t.find_first_not_of('\n'));
        set_text(v.text, t);
        (t.empty() ? lv_obj_add_flag : lv_obj_remove_flag)(v.obj, LV_OBJ_FLAG_HIDDEN);
    }

    void show_approval(hub::Run &r) {
        if (r.approval.req == shown_req_) return;
        shown_req_ = r.approval.req;
        if (approval_) { lv_obj_delete(approval_); approval_ = nullptr; }
        // The answer gets the whole width; stopping stays possible by denying first.
        (shown_req_.empty() ? lv_obj_remove_flag : lv_obj_add_flag)(bar_, LV_OBJ_FLAG_HIDDEN);
        if (shown_req_.empty()) return;
        approval_ = card(slot_);
        lv_obj_set_style_border_width(approval_, 1, 0);
        lv_obj_set_style_border_color(approval_, pal().warn, 0);
        lv_obj_t *h = line(approval_, 6);
        color(icon(h, ICON_SHIELD, 16), pal().warn);
        lv_obj_t *t = label(h, r.approval.title, Font::Medium);
        lv_obj_set_width(t, 10);
        grow(t);
        lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
        if (r.approval.title.size() > 24) lv_obj_set_height(t, 2 * lv_font_get_line_height(font(Font::Medium)));
        // The exact command or path stays readable in full: the box scrolls instead of cutting it.
        lv_obj_t *box_ = column(approval_, 0);
        lv_obj_set_style_max_height(box_, 96, 0);
        lv_obj_add_flag(box_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(box_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_width(label(box_, r.approval.detail, Font::Mono), lv_pct(100));
        if (!link::has_cap("agent.approve")) {
            lv_obj_set_width(muted(approval_, "This device may not answer. Allow \"Approve agent requests\" for it in the companion app."), lv_pct(100));
            return;
        }
        lv_obj_t *b = line(approval_, 8);
        grow(button(b, "Deny", [id = id_] { hub::answer(id, false); }));
        grow(button(b, "Allow once", [id = id_] { hub::answer(id, true); }, Btn::Primary));
    }

    std::string id_, shown_req_;
    std::deque<View> views_;
    int first_ = -1;
    bool dirty_ = false;
    lv_obj_t *state_ = nullptr, *state_text_ = nullptr, *dot_ = nullptr, *body_ = nullptr, *slot_ = nullptr, *bar_ = nullptr, *stop_ = nullptr, *follow_ = nullptr, *approval_ = nullptr;
    Subscription sub_;
    Timer timer_;
};

static ScreenPtr run_screen(const std::string &id) { return std::make_unique<RunScreen>(id); }

// ---- sessions and history ----
static ScreenPtr history_screen(std::string agent, std::string project, std::string session, std::string title) {
    struct State { bool done = false; std::string err; std::vector<std::pair<bool, std::string>> msgs; };
    auto st = std::make_shared<State>();
    return simple([=](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, title);
        if (!st->done) {
            spinner(empty_state(p.body, ICON_HISTORY, "Loading session", ""), 28);
            link::request("agent.history", std::move(Json().set("agent", agent).set("project", project).set("session", session)), s->guard([st, s](const Reply &r) {
                st->done = true;
                if (!r.ok) st->err = r.msg;
                r.data["messages"].each([&](JsonRef m) { st->msgs.push_back({m["role"].str() == "user", clip(clean_text(m["text"].str()), 1500)}); });
                s->refresh();
            }));
            return;
        }
        if (!st->err.empty()) { empty_state(p.body, ICON_CIRCLE_ALERT, "Could not load", st->err); return; }
        if (st->msgs.empty()) muted(p.body, "No messages to show", Font::Body);
        for (auto &m : st->msgs) {
            lv_obj_t *c = column(p.body, 0);
            if (m.first) {
                lv_obj_set_style_bg_color(c, pal().raised, 0);
                lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
                lv_obj_set_style_radius(c, kRadius, 0);
                lv_obj_set_style_pad_all(c, 8, 0);
            }
            lv_obj_set_width(label(c, m.second), lv_pct(100));
        }
        lv_obj_t *bar = line(root);
        lv_obj_set_style_pad_hor(bar, kPad, 0);
        lv_obj_set_style_pad_ver(bar, 4, 0);
        grow(button(bar, "Continue session", [=] { compose(agent, project, session, ""); }, Btn::Primary, ICON_MESSAGE_CIRCLE));
        lv_obj_update_layout(p.body);
        lv_obj_scroll_to_y(p.body, LV_COORD_MAX, LV_ANIM_OFF);
    });
}

static ScreenPtr sessions_screen() {
    struct Item { std::string id, title; int64_t updated; };
    struct State { bool done = false; std::string err; std::vector<Item> items; };
    auto st = std::make_shared<State>();
    std::string agent = hub::current_agent(), project = hub::current_project();
    return simple([=](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Sessions", ICON_REFRESH_CW, [st, s] { st->done = false; s->refresh(); });
        const hub::Project *pr = hub::project(project);
        const hub::Agent *a = hub::agent(agent);
        if (!pr || !a) { empty_state(p.body, ICON_FOLDER, "No project selected", ""); return; }
        muted(p.body, a->name + " in " + pr->name);
        if (!st->done) {
            spinner(p.body, 28);
            link::request("agent.sessions", std::move(Json().set("agent", agent).set("project", project)), s->guard([st, s](const Reply &r) {
                st->done = true;
                st->err = r.ok ? "" : r.msg;
                st->items.clear();
                r.data["sessions"].each([&](JsonRef x) { st->items.push_back({x["id"].str(), clip(clean_text(x["title"].str("Untitled")), 80), x["updated"].i64()}); });
                s->refresh();
            }));
            return;
        }
        if (!st->err.empty()) { empty_state(p.body, ICON_CIRCLE_ALERT, "Could not load sessions", st->err); return; }
        if (st->items.empty()) empty_state(p.body, ICON_HISTORY, "No sessions yet", "Sessions started here or on the computer appear in this list.");
        for (auto &i : st->items) row(p.body, ICON_MESSAGE_CIRCLE, i.title, when(i.updated), "", [=] { nav::push(history_screen(agent, project, i.id, i.title)); });
    });
}

// ---- templates ----
static ScreenPtr templates_screen() {
    return simple([](SimpleScreen *s, lv_obj_t *root) {
        auto edit = [s](int index) {
            auto list = hub::templates();
            hub::Template t = index < 0 ? hub::Template{} : list[index];
            InputOptions o;
            o.title = "Prompt text";
            o.value = t.text;
            o.multiline = true;
            o.max = 1500;
            o.action = "Next";
            input(o, s->guard([s, index, t](const std::string &text) {
                if (text.empty()) return;
                InputOptions n;
                n.title = "Name";
                n.value = t.name;
                n.max = 40;
                n.action = "Save";
                input(n, s->guard([s, index, text](const std::string &name) {
                    if (name.empty()) return;
                    auto list = hub::templates();
                    if (index < 0) list.push_back({name, text}); else if (index < (int)list.size()) list[index] = {name, text};
                    hub::save_templates(list);
                    s->refresh();
                }));
            }));
        };
        Page p = page(root, "Saved prompts", ICON_PLUS, [edit] { edit(-1); });
        auto list = hub::templates();
        if (list.empty()) empty_state(p.body, ICON_SCROLL_TEXT, "No saved prompts", "Save the prompts you send often.", "New prompt", [edit] { edit(-1); });
        for (int i = 0; i < (int)list.size(); i++) {
            hub::Template t = list[i];
            row(p.body, ICON_SCROLL_TEXT, t.name, clip(t.text, 70), "", [=] {
                choose(t.name, {"Use", "Edit", "Delete"}, -1, s->guard([=](int c) {
                    if (c == 0) compose(hub::current_agent(), hub::current_project(), "", t.text);
                    else if (c == 1) edit(i);
                    else confirm("Delete prompt?", t.name, "Delete", Btn::Danger, s->guard([=] { auto l = hub::templates(); if (i < (int)l.size()) l.erase(l.begin() + i); hub::save_templates(l); s->refresh(); }));
                }));
            });
        }
    });
}

// ---- usage and agent details ----
static ScreenPtr agent_screen() {
    struct State { bool done = false; Json data; std::string err; };
    auto st = std::make_shared<State>();
    std::string id = hub::current_agent();
    return simple([=](SimpleScreen *s, lv_obj_t *root) {
        const hub::Agent *a = hub::agent(id);
        Page p = page(root, a ? a->name : "Agent");
        if (!a) return;
        row(p.body, a->available ? ICON_CIRCLE_CHECK : ICON_CIRCLE_ALERT, a->available ? "Ready" : "Not available", a->available ? "Version " + a->version : a->reason, "", nullptr, a->available ? pal().ok : pal().danger);
        if (a->experimental) row(p.body, ICON_FLASK_CONICAL, "Experimental interface", "The vendor may change it in a later version.");
        section(p.body, "Usage limits");
        if (!st->done) {
            spinner(p.body, 24);
            link::request("agent.usage", std::move(Json().set("agent", id)), s->guard([st, s](const Reply &r) {
                st->done = true;
                if (r.ok) st->data = Json(cJSON_Duplicate(r.data.raw(), true)); else st->err = r.msg;
                s->refresh();
            }));
            return;
        }
        if (!st->err.empty() || !st->data["available"].boolean()) {
            lv_obj_set_width(muted(p.body, st->err.empty() ? clean_text(st->data["reason"].str("The agent does not report usage.")) : st->err, Font::Body), lv_pct(100));
            return;
        }
        st->data["windows"].each([&](JsonRef w) {
            lv_obj_t *c = card(p.body), *l = line(c);
            grow(label(l, clean_text(w["label"].str("Limit")), Font::Medium));
            if (w["used_pct"].is_number()) {
                label(l, format("%.0f%% used", w["used_pct"].num()));
                progress(c, (int)w["used_pct"].num(), w["used_pct"].num() > 85 ? pal().danger : pal().accent);
            } else muted(l, "Not reported");
            int64_t left = w["resets_at"].i64() - (int64_t)time(nullptr);
            if (left > 0) muted(c, "Resets in " + fmt_duration(left));
        });
        muted(p.body, "Reported by " + a->name);
    });
}

// The end of a path says more than its beginning.
static std::string path_end(const std::string &p) {
    if (p.size() <= 26) return p;
    size_t cut = p.find_first_of("/\\", p.size() - 26);
    return "\xE2\x80\xA6" + (cut == std::string::npos ? "/" + p.substr(p.find_last_of("/\\") + 1) : p.substr(cut));
}

// ---- main page ----
static ScreenPtr hub_screen() {
    return simple([](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Agent Hub", ICON_SCROLL_TEXT, [] { nav::push(templates_screen()); });
        // Projects and sign-ins change on the computer while the link stays up.
        s->shown = [] { if (link::state() == LinkState::Online && link::has_cap("agent.use")) hub::reload(); };
        s->subs.push_back(subscribe(Topic::Link, [s](const Event &) { s->refresh(); }));
        if (offline_state(p.body)) return;
        if (!link::has_cap("agent.use")) { empty_state(p.body, ICON_SHIELD, "Not allowed", "Agent access is turned off for this device in the companion app."); return; }
        auto pending = std::make_shared<bool>(false);
        s->subs.push_back(hub::listen([s, pending](const std::string &) {
            if (*pending) return;
            *pending = true;
            after(300, s->guard([s] { s->refresh(); }));
        }));
        if (!hub::loaded()) { spinner(empty_state(p.body, ICON_BOT, "Loading agents", ""), 28); return; }
        if (hub::agents().empty()) { empty_state(p.body, ICON_BOT, "No agents", hub::load_error().empty() ? "Install Claude Code or Codex on the computer." : hub::load_error(), "Try again", [] { hub::reload(); }); return; }

        std::string cur = hub::current_agent();
        const hub::Agent *a = hub::agent(cur);
        std::vector<std::string> names;
        int sel = 0;
        for (int i = 0; i < (int)hub::agents().size(); i++) { names.push_back(hub::agents()[i].name); if (hub::agents()[i].id == cur) sel = i; }
        segments(p.body, names, sel, [](int i) { hub::select_agent(hub::agents()[i].id); });

        Row st = row(p.body, ICON_MONITOR, link::active()->name, a->available ? a->name + " ready" : a->reason, "", [] { nav::push(agent_screen()); });
        color(st.sub, a->available ? pal().ok : pal().danger);

        const hub::Project *pr = hub::project(hub::current_project());
        if (pr) one_line(row(p.body, ICON_FOLDER, pr->name, path_end(pr->path), "", [] {
            std::vector<std::string> n;
            int k = 0;
            for (int i = 0; i < (int)hub::projects().size(); i++) { n.push_back(hub::projects()[i].name); if (hub::projects()[i].id == hub::current_project()) k = i; }
            choose("Project", n, k, [](int i) { hub::select_project(hub::projects()[i].id); });
        }, pal().accent).sub);
        else row(p.body, ICON_FOLDER, "No approved project", "Add a folder in the companion app", "", [] { hub::reload(); }, pal().warn);

        bool ready = a->available && pr;
        lv_obj_t *np = button(p.body, "New prompt", [] { compose(hub::current_agent(), hub::current_project(), "", ""); }, Btn::Primary, ICON_PENCIL);
        lv_obj_set_width(np, lv_pct(100));
        set_enabled(np, ready);

        lv_obj_t *quick = line(p.body, 6);
        auto t = hub::templates();
        for (int i = 0; i < 3 && i < (int)t.size(); i++) {
            std::string text = t[i].text, first = t[i].name;
            if (first == "Continue development") first = "Continue";
            lv_obj_t *b = button(quick, "", [text] { compose(hub::current_agent(), hub::current_project(), "", text); });
            lv_obj_set_width(b, 10);
            grow(b);
            lv_obj_set_style_pad_hor(b, 4, 0);
            one_line(label(b, first, Font::Small));
            set_enabled(b, ready);
        }

        if (!hub::runs().empty()) section(p.body, "Tasks");
        int shown = 0;
        for (auto &r : hub::runs()) {
            if (shown++ >= 5) break;
            std::string id = r.id;
            const hub::Agent *ra = hub::agent(r.agent);
            Row x = row(p.body, r.active() ? nullptr : r.state == "done" ? ICON_CIRCLE_CHECK : r.state == "failed" ? ICON_CIRCLE_X : ICON_CIRCLE_STOP, r.title,
                        std::string(hub::state_text(r)) + (ra ? "  " + ra->name : "") + (r.active() ? "" : "  " + when(r.started)), "", [id] { nav::push(run_screen(id)); }, state_color(r.state));
            color(x.sub, state_color(r.state));
            if (r.active()) lv_obj_move_to_index(r.state == "waiting" ? [&] { lv_obj_t *i = icon(x.obj, ICON_SHIELD, 20); color(i, pal().warn); return i; }() : spinner(x.obj, 20), 0);
        }
        section(p.body, "More");
        row(p.body, ICON_HISTORY, "Sessions", "Continue earlier work", "", [] { nav::push(sessions_screen()); });
        row(p.body, ICON_SCROLL_TEXT, "Saved prompts", "", "", [] { nav::push(templates_screen()); });
        row(p.body, ICON_GAUGE, "Agent and usage", "", "", [] { nav::push(agent_screen()); });
    });
}

void add_agent_hub() {
    hub::start();
    apps::add({"agents", "Agent Hub", ICON_BOT, 0, "Connect", "Run Claude Code and Codex", hub_screen});
}

}  // namespace pos
