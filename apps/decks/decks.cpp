// Decks: data-driven packages. A deck is a JSON file with buttons that call
// companion methods; it contains no code and can do nothing the user did not
// already allow for this device. Format: docs/SDK.md.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <system_error>

#include "../simple.h"

namespace pos {
using namespace ui;
namespace fs = std::filesystem;

namespace {
struct Action { std::string method; std::string params; };
struct Button { std::string name, icon; lv_color_t color; bool tinted; std::vector<Action> actions; };
struct Deck { std::string name, icon, about, source; std::vector<Button> buttons; };

// One step is one of: key, text, launch, macro, media.
bool parse_action(JsonRef s, Action &a, std::string &err) {
    Json p;
    if (s["key"]) {
        Json mods = Json::array();
        s["mods"].each([&](JsonRef m) { mods.push(m.str()); });
        p.set("key", s["key"].str()).set("mods", std::move(mods));
        a.method = "input.key";
    } else if (s["text"]) { p.set("text", s["text"].str().substr(0, 500)); a.method = "input.text"; }
    else if (s["launch"]) { p.set("id", s["launch"].str()); a.method = "pc.launch"; }
    else if (s["macro"]) { p.set("id", s["macro"].str()); a.method = "pc.macro_run"; }
    else if (s["media"]) { p.set("cmd", s["media"].str()); a.method = "media.cmd"; }
    else { err = "a step has no known action"; return false; }
    a.params = p.dump();
    return true;
}

bool parse_deck(const std::string &raw, Deck &d, std::string &err) {
    Json j = Json::parse(raw);
    if (!j.valid()) { err = "not valid JSON"; return false; }
    if ((int)j["pocketos_deck"].num() != 1) { err = "not a version 1 deck"; return false; }
    d.name = clip(clean_text(j["name"].str("Deck")), 40);
    d.about = clip(clean_text(j["description"].str()), 120);
    d.icon = j["icon"].str("layout-grid");
    bool ok = true;
    j["buttons"].each([&](JsonRef b) {
        if (!ok || d.buttons.size() >= 24) return;
        Button x;
        x.name = clip(clean_text(b["name"].str()), 24);
        x.icon = b["icon"].str();
        x.tinted = b["color"] ? true : false;
        x.color = parse_color(b["color"].str(), pal().accent);
        b["steps"].each([&](JsonRef s) {
            Action a;
            if (ok && x.actions.size() < 8) { ok = parse_action(s, a, err); if (ok) x.actions.push_back(std::move(a)); }
        });
        if (ok && x.actions.empty()) { ok = false; err = "button '" + x.name + "' does nothing"; }
        d.buttons.push_back(std::move(x));
    });
    if (ok && d.buttons.empty()) { ok = false; err = "no buttons"; }
    return ok;
}

const char *kBuiltIn[] = {
    R"({"pocketos_deck":1,"name":"Presentation","icon":"monitor","description":"Slides in any app","buttons":[
      {"name":"Previous","icon":"chevron-left","steps":[{"key":"left"}]},{"name":"Next","icon":"chevron-right","color":"#ff8a1e","steps":[{"key":"right"}]},
      {"name":"Start","icon":"play","steps":[{"key":"f5"}]},{"name":"Black screen","icon":"moon","steps":[{"key":"b"}]},{"name":"End","icon":"x","steps":[{"key":"esc"}]}]})",
    R"({"pocketos_deck":1,"name":"Code editor","icon":"code","description":"VS Code and Cursor shortcuts","buttons":[
      {"name":"Commands","icon":"terminal","steps":[{"key":"p","mods":["ctrl","shift"]}]},{"name":"Find file","icon":"search","steps":[{"key":"p","mods":["ctrl"]}]},
      {"name":"Terminal","icon":"terminal","steps":[{"key":"`","mods":["ctrl"]}]},{"name":"Run","icon":"play","color":"#35c26e","steps":[{"key":"f5"}]},
      {"name":"Stop","icon":"square","steps":[{"key":"f5","mods":["shift"]}]},{"name":"Save","icon":"save","steps":[{"key":"s","mods":["ctrl"]}]}]})"};

std::vector<Deck> load_decks(std::vector<std::string> &problems) {
    std::vector<Deck> v;
    auto take = [&](const std::string &raw, const std::string &source) {
        Deck d;
        std::string err;
        d.source = source;
        if (parse_deck(raw, d, err)) v.push_back(std::move(d)); else problems.push_back(source + ": " + err);
    };
    for (auto *b : kBuiltIn) take(b, "Built in");
    StorageInfo sd = hal().sd();
    if (!sd.present) return v;
    std::error_code ec;
    for (fs::directory_iterator it(sd.path + "/pocketos/decks", ec), end; !ec && it != end && v.size() < 24; it.increment(ec)) {
        std::string name = it->path().filename().string();
        if (name.size() < 6 || name.compare(name.size() - 5, 5, ".json") != 0) continue;
        FILE *f = fopen(it->path().string().c_str(), "rb");
        if (!f) continue;
        std::string raw(16385, 0);
        raw.resize(fread(&raw[0], 1, raw.size(), f));
        fclose(f);
        if (raw.size() > 16384) problems.push_back(name + ": larger than 16 KB"); else take(raw, name);
    }
    return v;
}

void run_from(std::shared_ptr<std::vector<Action>> a, size_t i) {
    if (i >= a->size()) return;
    link::request((*a)[i].method, Json::parse((*a)[i].params), [a, i](const Reply &r) {
        if (!r.ok) { alert("That did not work", r.msg); return; }
        run_from(a, i + 1);
    });
}
}  // namespace

static ScreenPtr deck_screen(Deck deck) {
    return simple([deck = std::move(deck)](SimpleScreen *, lv_obj_t *root) {
        Page p = page(root, deck.name);
        if (offline_state(p.body)) return;
        lv_obj_t *g = column(p.body, 8);
        lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_style_pad_column(g, 8, 0);
        for (auto &b : deck.buttons) {
            lv_obj_t *c = box(g);
            lv_obj_set_size(c, 106, 66);
            lv_obj_set_style_bg_color(c, pal().raised, 0);
            lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(c, kRadius, 0);
            lv_obj_t *i = icon(c, icon_by_name(b.icon, ICON_ZAP), 20);
            if (b.tinted) color(i, b.color);
            lv_obj_align(i, LV_ALIGN_TOP_MID, 0, 12);
            lv_obj_t *l = label(c, b.name, Font::Small);
            lv_obj_set_width(l, 98);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            one_line(l);
            lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -9);
            pressable(c);
            on_click(c, [a = b.actions] { run_from(std::make_shared<std::vector<Action>>(a), 0); });
        }
    });
}

static ScreenPtr decks_screen() {
    return simple([](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Decks", ICON_REFRESH_CW, [s] { s->refresh(); });
        std::vector<std::string> problems;
        for (auto &d : load_decks(problems)) row(p.body, icon_by_name(d.icon, ICON_LAYOUT_GRID), d.name, d.about.empty() ? d.source : d.about, "", [d] { nav::push(deck_screen(d)); });
        for (auto &e : problems) color(row(p.body, ICON_CIRCLE_ALERT, "Deck not loaded", clean_text(e)).sub, pal().danger);
        lv_obj_set_width(muted(p.body, "Add your own: put deck files in pocketos/decks on the memory card."), lv_pct(100));
    });
}

void add_decks() { apps::add({"decks", "Decks", ICON_BLOCKS, 0x0E8FA8, "Connect", "Buttons for your computer", decks_screen, true}); }

}  // namespace pos
