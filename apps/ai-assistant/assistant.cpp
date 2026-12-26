// General text chat. The model runs behind the companion; this device holds no key.
#include <algorithm>
#include <ctime>

#include "../simple.h"

namespace pos {
using namespace ui;

namespace {
struct Msg { bool user; std::string text; };
struct Chat { std::string id, title; int64_t updated = 0; std::vector<Msg> msgs; };
constexpr size_t kMaxChats = 12, kMaxMsgs = 40, kMaxMsg = 6000;

std::vector<Chat> g_chats;
bool g_loaded = false;

void save() {
    while (g_chats.size() > kMaxChats) g_chats.pop_back();
    Json a = Json::array();
    for (auto &c : g_chats) {
        Json m = Json::array();
        for (auto &x : c.msgs) m.push(std::move(Json().set("u", x.user).set("t", x.text)));
        a.push(std::move(Json().set("id", c.id).set("title", c.title).set("updated", (double)c.updated).set("msgs", std::move(m))));
    }
    store::write("chats.json", a.dump());
}
void load() {
    if (g_loaded) return;
    g_loaded = true;
    std::string s;
    if (!store::read("chats.json", s)) return;
    Json::parse(s).ref().each([](JsonRef c) {
        Chat x{c["id"].str(), c["title"].str(), c["updated"].i64(), {}};
        c["msgs"].each([&](JsonRef m) { x.msgs.push_back({m["u"].boolean(), m["t"].str()}); });
        g_chats.push_back(std::move(x));
    });
}
Chat *find(const std::string &id) { for (auto &c : g_chats) if (c.id == id) return &c; return nullptr; }
std::string new_id() { uint8_t r[8]; hal().random(r, sizeof r); return hex_encode(r, sizeof r); }

struct Backend { std::string id, name, reason; bool available; std::vector<std::string> models; };
void backends(std::function<void(std::vector<Backend>, std::string)> done) {
    link::request("assistant.models", Json(), [done](const Reply &r) {
        std::vector<Backend> v;
        r.data["backends"].each([&](JsonRef b) {
            Backend x{b["id"].str(), clip(clean_text(b["name"].str()), 32), clip(clean_text(b["reason"].str()), 160), b["available"].boolean(), {}};
            b["models"].each([&](JsonRef m) { x.models.push_back(clip(clean_text(m.str()), 60)); });
            v.push_back(std::move(x));
        });
        done(std::move(v), r.ok ? "" : r.msg);
    });
}
}  // namespace

static ScreenPtr model_screen() {
    struct State { bool loaded = false; std::string err; std::vector<Backend> b; };
    auto st = std::make_shared<State>();
    return simple([=](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Model");
        if (offline_state(p.body)) return;
        if (!st->loaded) {
            spinner(p.body, 28);
            backends(s->guard([=](std::vector<Backend> b, std::string err) { st->b = std::move(b); st->err = err; st->loaded = true; s->refresh(); }));
            return;
        }
        if (!st->err.empty()) { empty_state(p.body, ICON_CIRCLE_ALERT, "Could not load", st->err); return; }
        if (st->b.empty()) { empty_state(p.body, ICON_SPARKLES, "No assistant set up", "Choose a backend in the companion app."); return; }
        std::string cb = settings::get("ai_backend"), cm = settings::get("ai_model");
        auto pick = [=](const std::string &b, const std::string &m) { settings::set("ai_backend", b); settings::set("ai_model", m); s->refresh(); };
        row(p.body, cb.empty() ? ICON_CIRCLE_CHECK : ICON_CIRCLE, "Automatic", "First backend that is ready", "", [=] { pick("", ""); });
        for (auto &b : st->b) {
            section(p.body, b.name);
            if (!b.available) { lv_obj_set_width(muted(p.body, b.reason, Font::Body), lv_pct(100)); continue; }
            row(p.body, cb == b.id && cm.empty() ? ICON_CIRCLE_CHECK : ICON_CIRCLE, "Default model", "", "", [=] { pick(b.id, ""); });
            for (auto &m : b.models) row(p.body, cb == b.id && cm == m ? ICON_CIRCLE_CHECK : ICON_CIRCLE, m, "", "", [=] { pick(b.id, m); });
        }
    });
}

class ChatScreen : public Screen {
public:
    explicit ChatScreen(std::string id) : id_(std::move(id)) {}
    ~ChatScreen() override { if (!run_.empty()) link::request("assistant.cancel", std::move(Json().set("run", run_))); }
    bool keep_awake() const override { return busy_; }

    void build(lv_obj_t *root) override {
        Page p = page(root, "Assistant", ICON_ELLIPSIS, [this] { menu(); });
        body_ = p.body;
        live_ = nullptr;
        work_ = nullptr;
        Chat *c = find(id_);
        if (!c || c->msgs.empty()) {
            if (link::state() != LinkState::Online) offline_state(body_);
            else empty_state(body_, ICON_SPARKLES, "Ask anything", "Answers come from the assistant your companion app is set up with.");
        } else {
            for (auto &m : c->msgs) bubble(m.user, m.text);
        }
        lv_obj_t *l = line(root, 8);
        lv_obj_set_style_pad_hor(l, kPad, 0);
        lv_obj_set_style_pad_ver(l, 4, 0);
        ask_ = button(l, "Write a message", [this] { compose(); }, Btn::Primary, ICON_PENCIL);
        stop_ = button(l, "Stop", [this] { link::request("assistant.cancel", std::move(Json().set("run", run_))); }, Btn::Normal, ICON_SQUARE);
        grow(ask_);
        grow(stop_);
        events_ = subscribe(Topic::LinkEvent, [this](const Event &e) { if (e.name == "assistant.event") event(e.data); });
        link_ = subscribe(Topic::Link, [this](const Event &) { if (busy_ && link::state() != LinkState::Online) finish("The connection was lost before the answer was complete."); });
        if (busy_) live_ = nullptr;
        show_busy();
        bottom();
    }

private:
    lv_obj_t *bubble(bool user, const std::string &t) {
        lv_obj_t *c = column(body_, 0);
        if (user) {
            lv_obj_set_style_bg_color(c, pal().raised, 0);
            lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(c, kRadius, 0);
            lv_obj_set_style_pad_all(c, 8, 0);
        }
        lv_obj_t *l = label(c, t);
        lv_obj_set_width(l, lv_pct(100));
        return l;
    }
    void bottom() { lv_obj_update_layout(body_); lv_obj_scroll_to_y(body_, LV_COORD_MAX, LV_ANIM_OFF); }
    void show_busy() {
        (busy_ ? lv_obj_add_flag : lv_obj_remove_flag)(ask_, LV_OBJ_FLAG_HIDDEN);
        (busy_ ? lv_obj_remove_flag : lv_obj_add_flag)(stop_, LV_OBJ_FLAG_HIDDEN);
        if (busy_ && !work_) work_ = spinner(body_, 20);
        if (!busy_ && work_) { lv_obj_delete(work_); work_ = nullptr; }
    }
    void compose() {
        if (link::state() != LinkState::Online) { alert("Not connected", link::status_text()); return; }
        InputOptions o;
        o.title = "Message";
        o.multiline = true;
        o.action = "Send";
        o.max = 4000;
        std::weak_ptr<int> a = alive_;
        input(o, [this, a](const std::string &t) { if (!a.expired() && t.find_first_not_of(" \n") != std::string::npos) ask(t); });
    }
    void ask(const std::string &t) {
        Chat *c = find(id_);
        if (!c) { g_chats.insert(g_chats.begin(), {id_, clip(clean_text(t.substr(0, t.find('\n'))), 60), 0, {}}); c = &g_chats.front(); lv_obj_clean(body_); }
        c->msgs.push_back({true, t});
        c->updated = time(nullptr);
        while (c->msgs.size() > kMaxMsgs) c->msgs.erase(c->msgs.begin());
        save();
        bubble(true, t);
        answer_.clear();
        live_ = nullptr;
        busy_ = true;
        run_.clear();
        show_busy();
        bottom();
        Json p;
        p.set("chat", id_).set("text", t);
        if (!settings::get("ai_backend").empty()) p.set("backend", settings::get("ai_backend"));
        if (!settings::get("ai_model").empty()) p.set("model", settings::get("ai_model"));
        std::weak_ptr<int> a = alive_;
        link::request("assistant.ask", std::move(p), [this, a](const Reply &r) {
            if (a.expired()) return;
            if (!r.ok) finish(r.msg);
            else if (busy_) run_ = r.data["run"].str();
        });
    }
    void event(JsonRef d) {
        std::string run = d["run"].str();
        if (!busy_ || (!run_.empty() && run != run_)) return;
        run_ = run;
        std::string k = d["kind"].str();
        if (k == "text") {
            if (answer_.size() < kMaxMsg) answer_ += clean_text(d["text"].str());
            if (!live_) { live_ = bubble(false, ""); if (work_) lv_obj_move_to_index(work_, -1); }
            bool end = lv_obj_get_scroll_bottom(body_) < 40;
            set_text(live_, answer_);
            if (end) bottom();
        } else if (k == "error") finish(clean_text(d["text"].str("The assistant reported an error.")));
        else if (k == "done") finish("");
    }
    void finish(const std::string &error) {
        busy_ = false;
        run_.clear();
        if (!answer_.empty()) if (Chat *c = find(id_)) { c->msgs.push_back({false, answer_}); c->updated = time(nullptr); save(); }
        answer_.clear();
        show_busy();
        if (!error.empty()) {
            lv_obj_t *l = label(body_, clip(error, 400));
            color(l, pal().danger);
            lv_obj_set_width(l, lv_pct(100));
        }
        bottom();
    }
    void menu();

    std::string id_, run_, answer_;
    bool busy_ = false;
    lv_obj_t *body_ = nullptr, *live_ = nullptr, *work_ = nullptr, *ask_ = nullptr, *stop_ = nullptr;
    Subscription events_, link_;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);
};

static ScreenPtr chats_screen() {
    return simple([](SimpleScreen *s, lv_obj_t *root) {
        load();
        Page p = page(root, "Assistant", ICON_PLUS, [] { nav::push(std::make_unique<ChatScreen>(new_id())); });
        s->shown = [s, first = std::make_shared<bool>(true)] { if (!*first) s->refresh(); *first = false; };
        std::string m = settings::get("ai_model"), b = settings::get("ai_backend");
        row(p.body, ICON_SPARKLES, "Model", "", m.empty() ? (b.empty() ? "Automatic" : b) : m, [] { nav::push(model_screen()); });
        lv_obj_set_width(button(p.body, "New chat", [] { nav::push(std::make_unique<ChatScreen>(new_id())); }, Btn::Primary, ICON_MESSAGE_CIRCLE), lv_pct(100));
        std::vector<const Chat *> v;
        for (auto &c : g_chats) v.push_back(&c);
        std::sort(v.begin(), v.end(), [](auto *a, auto *b) { return a->updated > b->updated; });
        if (!v.empty()) section(p.body, "Chats");
        for (auto *c : v) row(p.body, ICON_MESSAGE_CIRCLE, c->title, c->msgs.empty() ? "" : clip(c->msgs.back().text, 48), "", [id = c->id] { nav::push(std::make_unique<ChatScreen>(id)); });
    });
}

void ChatScreen::menu() {
    std::weak_ptr<int> a = alive_;
    choose("Chat", {"Choose model", "Delete chat"}, -1, [this, a](int i) {
        if (i == 0) { nav::push(model_screen()); return; }
        confirm("Delete chat?", "It is removed from this device and from the companion.", "Delete", Btn::Danger, [this, a] {
            if (a.expired()) return;
            for (size_t k = 0; k < g_chats.size(); k++) if (g_chats[k].id == id_) { g_chats.erase(g_chats.begin() + k); break; }
            save();
            link::request("assistant.reset", std::move(Json().set("chat", id_)));
            nav::back();
        });
    });
}

void add_assistant() { apps::add({"assistant", "Assistant", ICON_SPARKLES, 0x7A4FBF, "Connect", "Chat with an AI model", chats_screen}); }

}  // namespace pos
