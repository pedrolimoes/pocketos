// Agent Hub service: mirrors the agent state held by the companion. It lives
// for the whole uptime, so runs keep updating while the app is closed.
#pragma once
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "pos/link.h"
#include "pos/os.h"

namespace pos::hub {

struct Agent {
    std::string id, name, reason, version;
    bool available = false, experimental = false, can_resume = false, can_cancel = false, can_approve = false, can_usage = false;
};
struct Project { std::string id, name, path; };
struct Entry {
    enum Kind { User, Text, Tool, Error, Result } kind;
    std::string id, text, detail, status;  // status: running, ok, error (tools only)
    int rev = 0;                           // rises on every change
};
struct Approval { std::string req, title, detail; uint32_t deadline = 0; };
struct Run {
    std::string id, agent, project, session, title, state;
    int last_n = 0;
    int64_t started = 0;
    std::deque<Entry> entries;
    int dropped = 0;  // entries removed from the front to bound memory
    Approval approval;
    bool active() const { return state == "starting" || state == "working" || state == "waiting"; }
};

void start();
bool loaded();
std::string load_error();
const std::vector<Agent> &agents();
const std::vector<Project> &projects();
const Agent *agent(const std::string &id);
const Project *project(const std::string &id);
std::string current_agent();
std::string current_project();
void select_agent(const std::string &id);
void select_project(const std::string &id);
std::deque<Run> &runs();  // newest first
Run *run(const std::string &id);
void reload();

using Started = std::function<void(const std::string &run, const std::string &error)>;
void prompt(const std::string &agent, const std::string &project, const std::string &session, const std::string &text, Started done);
void cancel(const std::string &run);
void answer(const std::string &run, bool allow);

// Fires on the UI thread. `run` is empty for list changes.
using Listener = std::function<void(const std::string &run)>;
Subscription listen(Listener l);

const char *state_text(const Run &r);

struct Template { std::string name, text; };
std::vector<Template> templates();
void save_templates(const std::vector<Template> &t);

}  // namespace pos::hub
