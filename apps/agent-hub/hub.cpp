#include "hub.h"

#include <algorithm>
#include <cmath>
#include <ctime>

namespace pos::hub {

static std::vector<Agent> g_agents;
static std::vector<Project> g_projects;
static std::deque<Run> g_runs;
static bool g_loaded = false;
static std::string g_error;
constexpr size_t kMaxRuns = 8, kMaxEntries = 90, kMaxText = 1200;

static void changed(const std::string &run = "") { publish(Topic::LinkEvent, "hub", Json().set("run", run).ref()); }

Subscription listen(Listener l) {
    return subscribe(Topic::LinkEvent, [l](const Event &e) { if (e.name == "hub") l(e.data["run"].str()); });
}

bool loaded() { return g_loaded; }
std::string load_error() { return g_error; }
const std::vector<Agent> &agents() { return g_agents; }
const std::vector<Project> &projects() { return g_projects; }
const Agent *agent(const std::string &id) { for (auto &a : g_agents) if (a.id == id) return &a; return nullptr; }
const Project *project(const std::string &id) { for (auto &p : g_projects) if (p.id == id) return &p; return nullptr; }
std::deque<Run> &runs() { return g_runs; }
Run *run(const std::string &id) { for (auto &r : g_runs) if (r.id == id) return &r; return nullptr; }

std::string current_agent() {
    std::string id = settings::get("hub_agent");
    if (agent(id)) return id;
    for (auto &a : g_agents) if (a.available) return a.id;
    return g_agents.empty() ? "" : g_agents[0].id;
}
std::string current_project() {
    std::string id = settings::get("hub_project");
    if (project(id)) return id;
    return g_projects.empty() ? "" : g_projects[0].id;
}
void select_agent(const std::string &id) { settings::set("hub_agent", id); changed(); }
void select_project(const std::string &id) { settings::set("hub_project", id); changed(); }

const char *state_text(const Run &r) {
    if (r.state == "starting") return "Starting";
    if (r.state == "working") return "Working";
    if (r.state == "waiting") return "Needs approval";
    if (r.state == "done") return "Finished";
    if (r.state == "failed") return "Failed";
    if (r.state == "cancelled") return "Stopped";
    return "Unknown";
}

static Entry &add(Run &r, Entry::Kind k) {
    r.entries.push_back({k, "", "", "", "", 0});
    while (r.entries.size() > kMaxEntries) { r.entries.pop_front(); r.dropped++; }
    return r.entries.back();
}

static void on_agent_event(JsonRef d) {
    Run *r = run(d["run"].str());
    if (!r) return;
    int n = (int)d["n"].num();
    if (n <= r->last_n) return;  // replay overlap after a reconnect
    r->last_n = n;
    std::string k = d["kind"].str();
    const Agent *a = agent(r->agent);
    std::string who = a ? a->name : "Agent";
    bool fresh = std::abs((double)time(nullptr) - d["ts"].num()) < 90;  // do not notify about replayed history
    if (k == "state") {
        r->state = d["state"].str();
        if (d["session"]) r->session = d["session"].str();
        if (r->state != "waiting") r->approval = {};
        if (fresh && r->state == "done") notifications::push("agents", who + " finished", r->title, "success");
        if (fresh && r->state == "failed") notifications::push("agents", who + " failed", r->title, "error");
        if (!r->active()) for (auto &e : r->entries) if (e.kind == Entry::Tool && e.status == "running") { e.status = "error"; e.rev++; }
    } else if (k == "text") {
        std::string t = clean_text(d["text"].str());
        // Long answers are split so that one label never has to lay out the whole text again.
        size_t pos = 0;
        while (pos < t.size()) {
            Entry *e = !r->entries.empty() && r->entries.back().kind == Entry::Text ? &r->entries.back() : nullptr;
            if (!e || (e->text.size() > kMaxText && e->text.back() == '\n') || e->text.size() > kMaxText * 2) e = &add(*r, Entry::Text);
            size_t nl = e->text.size() > kMaxText / 2 ? t.find('\n', pos) : std::string::npos;
            size_t end = nl == std::string::npos ? t.size() : nl + 1;
            e->text += t.substr(pos, end - pos);
            e->rev++;
            pos = end;
        }
    } else if (k == "tool") {
        std::string id = d["id"].str();
        Entry *e = nullptr;
        for (auto &x : r->entries) if (x.kind == Entry::Tool && x.id == id) e = &x;
        if (!e) { e = &add(*r, Entry::Tool); e->id = id; }
        if (d["name"]) e->text = clip(clean_text(d["name"].str()), 60);
        if (d["detail"]) e->detail = clip(clean_text(d["detail"].str()), 160);
        e->status = d["status"].str("running");
        e->rev++;
    } else if (k == "approval") {
        r->approval = {d["req"].str(), clip(clean_text(d["title"].str("Permission request")), 120), clip(clean_text(d["detail"].str()), 1500), hal().ms() + (uint32_t)d["expires_in"].num(300) * 1000};
        r->state = "waiting";
        notifications::push("agents", who + " needs approval", r->approval.title, "warning");
    } else if (k == "approval_done") {
        if (r->approval.req == d["req"].str()) r->approval = {};
        if (r->state == "waiting") r->state = "working";
        std::string by = d["by"].str(), dec = d["decision"].str();
        Entry &e = add(*r, Entry::Tool);
        e.text = dec == "allow" ? "Allowed" : "Denied";
        e.detail = by == "timeout" ? "No answer in time" : by == "computer" ? "On the computer" : "On this device";
        e.status = dec == "allow" ? "ok" : "error";
    } else if (k == "error") {
        add(*r, Entry::Error).text = clip(clean_text(d["text"].str()), 1500);
    } else if (k == "result") {
        std::string s;
        if (d["duration_ms"].is_number()) s += fmt_duration(d["duration_ms"].i64() / 1000);
        auto tok = [](double v) { return v >= 10000 ? format("%.0fk", v / 1000) : format("%.0f", v); };
        if (d["tokens_in"].is_number() && d["tokens_out"].is_number()) s += (s.empty() ? "" : "  ") + tok(d["tokens_in"].num()) + " in, " + tok(d["tokens_out"].num()) + " out";
        if (!s.empty()) add(*r, Entry::Result).text = s;
    }
    changed(r->id);
}

static void attach(Run &r) {
    std::string id = r.id;
    link::request("agent.attach", std::move(Json().set("run", id).set("from", r.last_n + 1)), [id](const Reply &rep) {
        Run *r = run(id);
        if (!r) return;
        if (rep.ok) r->state = rep.data["state"].str(r->state.c_str());
        else if (rep.code == "not_found" && r->active()) r->state = "failed";
        changed(id);
    });
}

void reload() {
    g_error.clear();
    link::request("agent.list", Json(), [](const Reply &r) {
        if (!r.ok) { g_error = r.msg; g_loaded = true; changed(); return; }
        g_agents.clear();
        r.data["agents"].each([](JsonRef a) {
            JsonRef c = a["can"];
            g_agents.push_back({a["id"].str(), clip(clean_text(a["name"].str()), 24), clip(clean_text(a["reason"].str()), 160), clip(clean_text(a["version"].str()), 24), a["available"].boolean(), a["experimental"].boolean(), c["resume"].boolean(), c["cancel"].boolean(), c["approve"].boolean(), c["usage"].boolean()});
        });
        g_loaded = true;
        changed();
    });
    link::request("agent.projects", Json(), [](const Reply &r) {
        if (!r.ok) return;
        g_projects.clear();
        r.data["projects"].each([](JsonRef p) { g_projects.push_back({p["id"].str(), clip(clean_text(p["name"].str()), 48), clip(clean_text(p["path"].str()), 160)}); });
        changed();
    });
    link::request("agent.runs", Json(), [](const Reply &r) {
        if (!r.ok) return;
        std::vector<std::string> todo;
        r.data["runs"].each([&](JsonRef x) {
            std::string id = x["run"].str();
            Run *k = run(id);
            if (!k) {
                if (g_runs.size() >= kMaxRuns) return;
                Run n;
                n.id = id; n.agent = x["agent"].str(); n.project = x["project"].str(); n.session = x["session"].str();
                n.title = clip(clean_text(x["title"].str("Task")), 90);
                n.started = x["started"].i64();
                g_runs.push_back(n);
                k = &g_runs.back();
            }
            k->state = x["state"].str();
            if ((int)x["last_n"].num() > k->last_n) todo.push_back(id);
        });
        std::sort(g_runs.begin(), g_runs.end(), [](const Run &a, const Run &b) { return a.started > b.started; });
        for (auto &id : todo) if (Run *k = run(id)) attach(*k);
        changed();
    });
}

void start() {
    static std::vector<Subscription> subs;
    if (!subs.empty()) return;
    static std::string pc;
    static bool online = false;
    subs.push_back(subscribe(Topic::Link, [](const Event &) {
        bool now = link::state() == LinkState::Online && link::has_cap("agent.use");
        std::string id = link::active() ? link::active()->id : "";
        if (id != pc) { pc = id; g_runs.clear(); g_agents.clear(); g_projects.clear(); g_loaded = false; }
        if (now && !online) reload();
        online = now;
    }));
    subs.push_back(subscribe(Topic::LinkEvent, [](const Event &e) { if (e.name == "agent.event") on_agent_event(e.data); }));
}

void prompt(const std::string &ag, const std::string &proj, const std::string &session, const std::string &text, Started done) {
    Json p;
    p.set("agent", ag).set("project", proj).set("text", text);
    if (!session.empty()) p.set("session", session);
    link::request("agent.start", std::move(p), [=](const Reply &r) {
        if (!r.ok) { done("", r.msg); return; }
        Run n;
        n.id = r.data["run"].str();
        n.agent = ag; n.project = proj; n.session = session;
        n.title = clip(clean_text(text.substr(0, text.find('\n'))), 90);
        n.state = "starting";
        n.started = time(nullptr);
        Run *have = run(n.id);  // events may overtake the reply
        if (!have) { g_runs.push_front(std::move(n)); have = &g_runs.front(); }
        while (g_runs.size() > kMaxRuns) g_runs.pop_back();
        have->entries.push_front({Entry::User, "", clean_text(text), "", "", 0});
        std::string id = have->id;
        attach(*have);
        done(id, "");
        changed(id);
    });
}

void cancel(const std::string &id) {
    link::request("agent.cancel", std::move(Json().set("run", id)), [](const Reply &r) { if (!r.ok) notifications::push("agents", "Could not stop the task", r.msg, "error"); });
}

void answer(const std::string &id, bool allow) {
    Run *r = run(id);
    if (!r || r->approval.req.empty()) return;
    link::request("agent.approve", std::move(Json().set("run", id).set("req", r->approval.req).set("decision", allow ? "allow" : "deny")), [](const Reply &rep) {
        if (!rep.ok) notifications::push("agents", "Answer not delivered", rep.msg, "error");
    });
}

std::vector<Template> templates() {
    std::vector<Template> v;
    std::string raw;
    if (store::read("prompts.json", raw)) {
        Json j = Json::parse(raw);
        j.ref().each([&](JsonRef t) { v.push_back({t["name"].str(), t["text"].str()}); });
        if (j.valid()) return v;
    }
    return {{"Continue development", "Continue with the next step of the current work. Explain briefly what you are going to do first."},
            {"Run tests", "Run the project's test suite and report what failed and why. Do not change any code."},
            {"Fix errors", "Find the current build or test errors, fix them, and confirm the fix by running the checks again."},
            {"Summarize progress", "Summarize the state of this project in at most ten lines: what works, what is in progress, what is next."},
            {"Review recent changes", "Review the most recent changes in this repository for bugs and risky code. List findings by severity. Do not edit files."},
            {"Development report", "Write a short development report: completed work, open problems, test status and next steps."}};
}

void save_templates(const std::vector<Template> &t) {
    Json a = Json::array();
    for (auto &x : t) a.push(std::move(Json().set("name", x.name).set("text", x.text)));
    store::write("prompts.json", a.dump());
}

}  // namespace pos::hub
