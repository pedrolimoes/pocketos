// File browser: internal storage, the memory card, and approved folders on the computer.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <system_error>

#include "../simple.h"

namespace pos {
using namespace ui;
namespace fs = std::filesystem;

static const char *glyph_for(const std::string &name, bool dir) {
    if (dir) return ICON_FOLDER;
    std::string e = name.substr(name.rfind('.') == std::string::npos ? name.size() : name.rfind('.'));
    for (auto &c : e) c = (char)tolower((unsigned char)c);
    for (const char *x : {".png", ".jpg", ".jpeg", ".bmp", ".gif"}) if (e == x) return ICON_IMAGE;
    for (const char *x : {".mp3", ".wav", ".ogg", ".flac"}) if (e == x) return ICON_MUSIC;
    for (const char *x : {".txt", ".md", ".log", ".json", ".csv"}) if (e == x) return ICON_FILE_TEXT;
    for (const char *x : {".c", ".cpp", ".h", ".py", ".js", ".ts", ".lua", ".sh", ".toml", ".yaml", ".yml"}) if (e == x) return ICON_CODE;
    return ICON_FILE;
}

struct Entry { std::string name; bool dir; double size; };

// Reads up to 6 KiB from `offset`; `next` is negative at the end.
using ReadPart = std::function<void(int64_t offset, std::function<void(bool ok, std::string text, int64_t next)>)>;

static ScreenPtr text_screen(const std::string &name, ReadPart read) {
    struct State { std::vector<int64_t> starts{0}; bool loaded = false, ok = false; std::string text; int64_t next = -1; };
    auto st = std::make_shared<State>();
    return simple([=](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, name);
        if (!st->loaded) {
            spinner(p.body, 28);
            read(st->starts.back(), s->guard([=](bool ok, std::string t, int64_t next) {
                st->loaded = true;
                st->ok = ok;
                st->text = clean_text(t);
                st->next = next;
                s->refresh();
            }));
            return;
        }
        if (!st->ok) { empty_state(p.body, ICON_FILE, "Cannot show this file", st->text); return; }
        if (st->text.empty()) muted(p.body, "This file is empty.", Font::Body);
        // One label per block keeps text layout cheap while scrolling.
        for (size_t i = 0; i < st->text.size();) {
            size_t e = i + 700 >= st->text.size() ? st->text.size() : st->text.find('\n', i + 600);
            if (e == std::string::npos) e = st->text.size();
            lv_obj_set_width(label(p.body, st->text.substr(i, e - i), Font::Mono), lv_pct(100));
            i = e + 1;
        }
        if (st->starts.size() < 2 && st->next < 0) return;
        lv_obj_t *b = line(p.body, 8), *prev = button(b, "Previous", [=] { st->starts.pop_back(); st->loaded = false; s->refresh(); }), *next = button(b, "Next", [=] { st->starts.push_back(st->next); st->loaded = false; s->refresh(); });
        grow(prev);
        grow(next);
        set_enabled(prev, st->starts.size() > 1);
        set_enabled(next, st->next >= 0);
    });
}

// ---- local ----
static ScreenPtr local_dir(const std::string &title, const std::string &path, bool can_delete) {
    return simple([=](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, title);
        std::vector<Entry> v;
        std::error_code ec;
        for (fs::directory_iterator it(path, ec), end; !ec && it != end && v.size() < 200; it.increment(ec)) {
            std::error_code e2;
            bool dir = it->is_directory(e2);
            v.push_back({it->path().filename().string(), dir, dir ? 0 : (double)it->file_size(e2)});
        }
        if (ec) { empty_state(p.body, ICON_CIRCLE_ALERT, "Cannot read this folder", ec.message()); return; }
        if (v.empty()) { empty_state(p.body, ICON_FOLDER_OPEN, "Empty folder", ""); return; }
        std::sort(v.begin(), v.end(), [](const Entry &a, const Entry &b) { return a.dir != b.dir ? a.dir : a.name < b.name; });
        for (auto &e : v) {
            std::string full = path + "/" + e.name;
            row(p.body, glyph_for(e.name, e.dir), clean_text(e.name), "", e.dir ? "" : fmt_bytes(e.size), [=] {
                if (e.dir) { nav::push(local_dir(e.name, full, can_delete)); return; }
                auto view = [=] {
                    nav::push(text_screen(e.name, [full](int64_t off, auto done) {
                        FILE *f = fopen(full.c_str(), "rb");
                        if (!f) { done(false, "The file could not be opened.", -1); return; }
                        std::string t(6144, 0);
                        fseek(f, (long)off, SEEK_SET);
                        t.resize(fread(&t[0], 1, t.size(), f));
                        bool more = fgetc(f) != EOF;
                        fclose(f);
                        if (t.find('\0') != std::string::npos) done(false, "It is not a text file.", -1);
                        else done(true, t, more ? off + (int64_t)t.size() : -1);
                    }));
                };
                if (!can_delete) { view(); return; }
                choose(e.name, {"Open", "Delete"}, -1, [=](int i) {
                    if (i == 0) { view(); return; }
                    confirm("Delete file?", e.name + " cannot be recovered.", "Delete", Btn::Danger, s->guard([=] {
                        std::error_code ec;
                        fs::remove(full, ec);
                        if (ec) alert("Not deleted", ec.message());
                        s->refresh();
                    }));
                });
            });
        }
    });
}

// ---- computer ----
static ScreenPtr remote_dir(const std::string &title, const std::string &rootid, const std::string &path) {
    struct State { bool loaded = false, cut = false; std::string err; std::vector<Entry> v; };
    auto st = std::make_shared<State>();
    return simple([=](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, title, ICON_REFRESH_CW, [=] { st->loaded = false; s->refresh(); });
        if (offline_state(p.body)) return;
        if (!st->loaded) {
            spinner(p.body, 28);
            link::request("files.list", std::move(Json().set("root", rootid).set("path", path)), s->guard([=](const Reply &r) {
                st->loaded = true;
                st->err = r.ok ? "" : r.msg;
                st->cut = r.data["truncated"].boolean();
                st->v.clear();
                r.data["entries"].each([&](JsonRef e) { st->v.push_back({e["name"].str(), e["dir"].boolean(), e["size"].num()}); });
                s->refresh();
            }));
            return;
        }
        if (!st->err.empty()) { empty_state(p.body, ICON_CIRCLE_ALERT, "Cannot read this folder", st->err); return; }
        if (st->v.empty()) { empty_state(p.body, ICON_FOLDER_OPEN, "Empty folder", ""); return; }
        for (auto &e : st->v) {
            std::string sub = path.empty() ? e.name : path + "/" + e.name, shown = clip(clean_text(e.name), 80);
            row(p.body, glyph_for(e.name, e.dir), shown, "", e.dir ? "" : fmt_bytes(e.size), [=] {
                if (e.dir) { nav::push(remote_dir(shown, rootid, sub)); return; }
                nav::push(text_screen(shown, [=](int64_t off, auto done) {
                    link::request("files.read", std::move(Json().set("root", rootid).set("path", sub).set("offset", (double)off)), [done](const Reply &r) {
                        if (!r.ok) done(false, r.msg, -1);
                        else done(true, r.data["text"].str(), r.data["next"].is_number() ? r.data["next"].i64() : -1);
                    });
                }));
            });
        }
        if (st->cut) muted(p.body, "Only the first 100 entries are shown.");
    });
}

static ScreenPtr files_screen() {
    struct State { bool asked = false; std::string err; std::vector<std::pair<std::string, std::string>> roots; };
    auto st = std::make_shared<State>();
    return simple([=](SimpleScreen *s, lv_obj_t *root) {
        Page p = page(root, "Files");
        s->subs.push_back(subscribe(Topic::Link, [=](const Event &) { st->asked = false; s->refresh(); }));
        section(p.body, "This device");
        StorageInfo d = hal().data(), sd = hal().sd();
        auto usage = [](const StorageInfo &i) { return i.total ? fmt_bytes((double)i.used) + " of " + fmt_bytes((double)i.total) + " used" + (hal().info().simulated ? ", simulated" : "") : std::string(); };
        row(p.body, ICON_HARD_DRIVE, "Internal storage", usage(d), "", [d] { nav::push(local_dir("Internal storage", d.path, false)); });
        if (sd.present) row(p.body, ICON_MEMORY_STICK, "Memory card", usage(sd), "", [sd] { nav::push(local_dir("Memory card", sd.path, true)); });
        else row(p.body, ICON_MEMORY_STICK, "Memory card", "No card inserted");
        if (!link::active()) return;
        section(p.body, link::active()->name);
        if (link::state() != LinkState::Online) { muted(p.body, link::status_text(), Font::Body); return; }
        if (!link::has_cap("files.read")) { lv_obj_set_width(muted(p.body, "File access is off for this device in the companion app.", Font::Body), lv_pct(100)); return; }
        if (!st->asked) {
            st->asked = true;
            link::request("files.roots", Json(), s->guard([=](const Reply &r) {
                st->err = r.ok ? "" : r.msg;
                st->roots.clear();
                r.data["roots"].each([&](JsonRef x) { st->roots.push_back({x["id"].str(), clip(clean_text(x["name"].str()), 48)}); });
                s->refresh();
            }));
        }
        if (!st->err.empty()) muted(p.body, st->err, Font::Body);
        for (auto &r : st->roots) row(p.body, ICON_FOLDER, r.second, "", "", [r] { nav::push(remote_dir(r.second, r.first, "")); }, pal().accent);
    });
}

void add_files() { apps::add({"files", "Files", ICON_FOLDER, 0xC48A1D, "Tools", "Browse storage and approved folders", files_screen}); }

}  // namespace pos
