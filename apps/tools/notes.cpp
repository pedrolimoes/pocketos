// Notes: one text file per note plus an index with title, preview and date, so
// that saving one note never rewrites the others.
#include <algorithm>

#include "tools.h"

namespace pos {
using namespace ui;

namespace {
struct Note { int id; std::string title, preview; int64_t time; };
std::vector<Note> g_notes;  // most recently changed first
bool g_loaded = false;
constexpr size_t kMaxNotes = 50, kMaxChars = 4000, kSearchFrom = 5;
const char *const kIndex = "notes.json";

std::string file(int id) { return format("note_%d.txt", id); }

std::string text_of(int id) {
    std::string s;
    store::read(file(id), s);
    return clean_text(s);
}

void load() {
    if (g_loaded) return;
    g_loaded = true;
    std::string raw;
    if (!store::read(kIndex, raw)) return;
    Json j = Json::parse(raw);
    if (!j.valid()) { log(LogLevel::Error, "notes", "the index is damaged"); return; }
    j["notes"].each([](JsonRef n) {
        int id = (int)n["id"].num();
        if (id > 0 && g_notes.size() < kMaxNotes) g_notes.push_back({id, clean_text(n["title"].str()), clean_text(n["preview"].str()), n["time"].i64()});
    });
}

bool save_index() {
    Json j, a = Json::array();
    for (auto &n : g_notes) { Json e; e.set("id", n.id).set("title", n.title).set("preview", n.preview).set("time", (double)n.time); a.push(std::move(e)); }
    j.set("notes", std::move(a));
    return store::write(kIndex, j.dump());
}

// The first two lines that are not blank.
void summarize(const std::string &text, std::string &title, std::string &preview) {
    title.clear();
    preview.clear();
    for (size_t i = 0; i < text.size() && preview.empty();) {
        size_t e = std::min(text.find('\n', i), text.size());
        size_t a = text.find_first_not_of(" \t", i);
        if (a < e) (title.empty() ? title : preview) = clip(text.substr(a, e - a), 80);
        i = e + 1;
    }
}

// Returns the id, or 0 when nothing was stored. The text goes first: an index
// entry never points to a missing file.
int save_note(int id, const std::string &text) {
    Note n{id, "", "", hal().time_valid() ? (int64_t)time(nullptr) : 0};
    summarize(text, n.title, n.preview);
    if (!id) for (auto &x : g_notes) n.id = std::max(n.id, x.id);
    if (!id) n.id++;
    if (!store::write(file(n.id), text)) return 0;
    auto before = g_notes;
    g_notes.erase(std::remove_if(g_notes.begin(), g_notes.end(), [&](const Note &x) { return x.id == n.id; }), g_notes.end());
    g_notes.insert(g_notes.begin(), n);
    if (!save_index()) { g_notes = before; return 0; }
    return n.id;
}

void delete_note(int id) {
    g_notes.erase(std::remove_if(g_notes.begin(), g_notes.end(), [&](const Note &x) { return x.id == id; }), g_notes.end());
    save_index();
    store::remove(file(id));
}

// Lower case for ASCII and the accented Latin letters of the fonts.
std::string fold(std::string s) {
    for (size_t i = 0; i < s.size(); i++) {
        uint8_t c = s[i];
        if (c >= 'A' && c <= 'Z') s[i] += 32;
        else if (c == 0xC3 && i + 1 < s.size()) { uint8_t d = s[++i]; if (d >= 0x80 && d <= 0x9E && d != 0x97) s[i] = (char)(d + 32); }
    }
    return s;
}

std::string when(int64_t t) {
    if (!t) return "";
    tm v = local_time(t);
    if (hal().time_valid()) {
        tm n = local_time((int64_t)time(nullptr));
        if (n.tm_yday == v.tm_yday && n.tm_year == v.tm_year) return time_label(v.tm_hour, v.tm_min);
    }
    char b[24];
    strftime(b, sizeof b, "%b %d", &v);
    return b;
}

void edit(int id, std::function<void(int)> saved) {
    if (!id && g_notes.size() >= kMaxNotes) { alert("Notes are full", format("There is room for %d notes. Delete one to add another.", (int)kMaxNotes)); return; }
    InputOptions o;
    o.title = id ? "Edit note" : "New note";
    o.value = id ? text_of(id) : "";
    o.placeholder = "Write something";
    o.action = "Save";
    o.multiline = true;
    o.max = kMaxChars;
    input(o, [id, saved](const std::string &t) {
        if (t.find_first_not_of(" \n\t") == std::string::npos) { toast("An empty note was not saved"); return; }
        int n = save_note(id, t);
        if (!n) alert("Could not save", "The internal storage did not accept the note. Free some space and try again.");
        else saved(n);
    });
}

ScreenPtr note_screen(int id) {
    return simple([id](SimpleScreen *s, lv_obj_t *root) {
        std::string title = "Note", date;
        for (auto &n : g_notes) if (n.id == id) { title = n.title; date = when(n.time); }
        Page p = page(root, title);
        icon_button(p.header, ICON_TRASH_2, [id] {
            confirm("Delete note?", "This cannot be undone.", "Delete", Btn::Danger, [id] { delete_note(id); toast("Note deleted"); nav::back(); });
        });
        icon_button(p.header, ICON_PENCIL, [s, id] { edit(id, s->guard([s](int) { s->refresh(); })); });
        if (!date.empty()) muted(p.body, "Changed " + date);
        lv_obj_set_width(label(p.body, text_of(id)), lv_pct(100));
    });
}

ScreenPtr notes_screen() {
    auto query = std::make_shared<std::string>();
    auto stale = std::make_shared<bool>(false);
    return simple([query, stale](SimpleScreen *s, lv_obj_t *root) {
        load();
        s->hidden = [stale] { *stale = true; };
        s->shown = [s, stale] { if (*stale) { *stale = false; s->refresh(); } };
        auto open = s->guard([](int id) { nav::push(note_screen(id)); });
        auto create = [open] { edit(0, open); };
        Page p = page(root, "Notes", ICON_PLUS, create);
        if (g_notes.empty()) { empty_state(p.body, ICON_NOTEBOOK_PEN, "No notes yet", "Keep short texts on this device.", "New note", create); return; }
        if (g_notes.size() >= kSearchFrom || !query->empty()) {
            auto ask = [s, query] {
                InputOptions o;
                o.title = "Search notes";
                o.value = *query;
                o.action = "Search";
                o.max = 40;
                input(o, s->guard([s, query](const std::string &q) { *query = q; s->refresh(); }));
            };
            lv_obj_t *l = line(p.body, 6);
            lv_obj_t *b = button(l, query->empty() ? "Search" : clip(*query, 18), ask, Btn::Normal, ICON_SEARCH);
            grow(b);
            if (!query->empty()) icon_button(l, ICON_X, [s, query] { query->clear(); s->refresh(); }, 38);
        }
        std::string q = fold(*query);
        int hits = 0;
        for (auto &n : g_notes) {
            if (!q.empty() && fold(text_of(n.id)).find(q) == std::string::npos) continue;
            hits++;
            int id = n.id;
            Row r = row(p.body, nullptr, n.title, n.preview, when(n.time));
            if (r.sub) one_line(r.sub);
            lv_obj_set_style_min_height(r.obj, 48, 0);
            pressable(r.obj);
            on_click(r.obj, [open, id] { open(id); });
        }
        if (!hits) empty_state(p.body, ICON_SEARCH, "Nothing found", "No note contains \"" + *query + "\".");
    });
}
}  // namespace

void add_notes() {
    apps::add({"notes", "Notes", ICON_NOTEBOOK_PEN, 0xE0A100, "Tools", "Short texts, stored on this device", notes_screen, true});
}
}  // namespace pos
