#include "pos/link.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>

#include "mbedtls/constant_time.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"
#include "pos/os.h"
#include "tls_client.h"

namespace pos {

// ---- protocol crypto (section 3) ----
namespace linkcrypto {
using Bytes = std::vector<uint8_t>;

static void add(std::string &s, const Bytes &b) { s.append((const char *)b.data(), b.size()); }

static Bytes sha(const std::string &s) {
    Bytes out(32);
    mbedtls_sha256((const unsigned char *)s.data(), s.size(), out.data(), 0);
    return out;
}

std::string auth_mac(const char *label, const Bytes &secret, const std::string &dev, const Bytes &n1, const Bytes &n2, const Bytes &fp) {
    std::string m = label + dev;
    add(m, n1); add(m, n2); add(m, fp);
    uint8_t out[32];
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), secret.data(), secret.size(), (const unsigned char *)m.data(), m.size(), out);
    return b64_encode(out, 32);
}

std::string pair_commit(const Bytes &nd, const std::string &dev, const Bytes &fp) {
    std::string m = "pocketos-pair-v1";
    add(m, nd); m += dev; add(m, fp);
    return b64_encode(sha(m).data(), 32);
}

std::string pair_code(const Bytes &fp, const Bytes &nd, const Bytes &ns, const std::string &dev) {
    std::string m = "pocketos-sas-v1";
    add(m, fp); add(m, nd); add(m, ns); m += dev;
    Bytes h = sha(m);
    uint32_t v = (uint32_t)h[0] << 24 | h[1] << 16 | h[2] << 8 | h[3];
    return format("%06u", (unsigned)(v % 1000000));
}

static bool same(const std::string &a, const std::string &b) {
    return a.size() == b.size() && mbedtls_ct_memcmp(a.data(), b.data(), a.size()) == 0;
}
}  // namespace linkcrypto

using Bytes = std::vector<uint8_t>;

static Bytes nonce() { Bytes b(32); hal().random(b.data(), 32); return b; }
static std::string b64(const Bytes &b) { return b64_encode(b.data(), b.size()); }

namespace link {

// ---- UI-thread state ----
static std::vector<PairedPc> g_pcs;
static std::string g_active;
static LinkState g_state = LinkState::Off;
static std::string g_reason;
static std::vector<std::string> g_caps;

struct Pending { std::function<void(const Reply &)> done; uint32_t sent; };
static std::map<int, Pending> g_pending;
static int g_next_id = 1;

struct Transfer { std::vector<uint8_t> data; size_t size = 0; std::function<void(std::vector<uint8_t>)> done; uint32_t touched = 0; };
static std::map<uint32_t, Transfer> g_transfers;

// ---- shared with the link thread ----
struct Out { int id; std::string method, params; };
static std::mutex g_m;
static std::deque<Out> g_out;
static bool g_has_target = false;
static PairedPc g_target;
static std::atomic<uint32_t> g_generation{0};  // bumped to make the thread drop its connection
static std::atomic<bool> g_online{false};
static std::atomic<int> g_discovery_port{47810};

static void set_state(LinkState s, const std::string &reason) {
    if (g_state == s && g_reason == reason) return;
    g_state = s;
    g_reason = reason;
    if (s != LinkState::Online) {
        g_caps.clear();
        auto dead = std::move(g_pending);
        g_pending.clear();
        g_transfers.clear();
        for (auto &p : dead) {
            Reply r;
            r.code = "unavailable";
            r.msg = "Not connected to the computer";
            if (p.second.done) p.second.done(r);
        }
    }
    publish(Topic::Link);
}

LinkState state() { return g_state; }
const std::vector<PairedPc> &paired() { return g_pcs; }

const PairedPc *active() {
    for (auto &p : g_pcs) if (p.id == g_active) return &p;
    return nullptr;
}

std::string status_text() {
    switch (g_state) {
        case LinkState::Off: return "Link is off";
        case LinkState::NoPc: return "No computer paired";
        case LinkState::Connecting: return "Connecting";
        case LinkState::Online: return "Connected";
        case LinkState::Retrying: case LinkState::Rejected: return g_reason;
    }
    return "";
}

bool has_cap(const std::string &c) { return std::find(g_caps.begin(), g_caps.end(), c) != g_caps.end(); }

static void save_pcs() {
    Json list = Json::array();
    for (auto &p : g_pcs) {
        Json j, macs = Json::array();
        for (auto &m : p.macs) macs.push(m);
        j.set("id", p.id).set("name", p.name).set("os", p.os).set("host", p.host).set("port", p.port)
            .set("fp", p.fp).set("secret", p.secret).set("bc", p.broadcast).set("macs", std::move(macs));
        list.push(std::move(j));
    }
    if (!hal().kv_set("pair", "pcs", list.dump())) log(LogLevel::Error, "link", "could not save paired computers");
}

static void retarget() {
    const PairedPc *p = active();
    {
        std::lock_guard<std::mutex> l(g_m);
        g_has_target = p != nullptr;
        if (p) g_target = *p;
        g_out.clear();
    }
    g_generation++;
    set_state(p ? LinkState::Connecting : LinkState::NoPc, "");
}

void select(const std::string &id) {
    g_active = id;
    settings::set("active_pc", id);
    retarget();
}

void forget(const std::string &id) {
    g_pcs.erase(std::remove_if(g_pcs.begin(), g_pcs.end(), [&](const PairedPc &p) { return p.id == id; }), g_pcs.end());
    save_pcs();
    if (g_active == id) select(g_pcs.empty() ? "" : g_pcs[0].id);
    else publish(Topic::Link);
}

void set_address(const std::string &id, const std::string &host, int port) {
    for (auto &p : g_pcs) if (p.id == id) { p.host = host; p.port = port; }
    save_pcs();
    if (id == g_active) retarget();
}

void reconnect() { retarget(); }

// ---- requests ----
void request(const std::string &method, Json params, std::function<void(const Reply &)> done) {
    if (g_state != LinkState::Online) {
        if (done) ui_post([done] { Reply r; r.code = "unavailable"; r.msg = "Not connected to the computer"; done(r); });
        return;
    }
    int id = g_next_id++;
    g_pending[id] = {std::move(done), hal().ms()};
    std::lock_guard<std::mutex> l(g_m);
    g_out.push_back({id, method, params.dump()});
}

void send_input(const std::string &method, Json params) {
    if (!g_online) return;
    std::lock_guard<std::mutex> l(g_m);
    if (g_out.size() < 12) g_out.push_back({0, method, params.dump()});
}

static void try_deliver(uint32_t xfer) {
    auto it = g_transfers.find(xfer);
    if (it == g_transfers.end() || !it->second.done || !it->second.size || it->second.data.size() < it->second.size) return;
    Transfer t = std::move(it->second);
    g_transfers.erase(it);
    t.done(std::move(t.data));
}

void on_transfer(uint32_t xfer, size_t size, std::function<void(std::vector<uint8_t>)> done) {
    auto &t = g_transfers[xfer];
    t.size = size;
    t.done = std::move(done);
    t.touched = hal().ms();
    try_deliver(xfer);
}

static void ui_message(std::shared_ptr<Json> m) {
    std::string t = (*m)["t"].str();
    if (t == "res") {
        auto it = g_pending.find((int)(*m)["id"].num());
        if (it == g_pending.end()) return;
        auto done = std::move(it->second.done);
        g_pending.erase(it);
        if (!done) return;
        Reply r;
        r.ok = (*m)["ok"].boolean();
        r.data = (*m)["r"];
        r.code = (*m)["e"]["code"].str(r.ok ? "" : "internal");
        r.msg = clean_text((*m)["e"]["msg"].str(r.ok ? "" : "The computer reported an error"));
        done(r);
    } else if (t == "evt") {
        std::string n = (*m)["n"].str();
        if (n == "caps") {
            g_caps.clear();
            (*m)["p"]["caps"].each([](JsonRef c) { g_caps.push_back(c.str()); });
            publish(Topic::Link);
            return;
        }
        publish(Topic::LinkEvent, n, (*m)["p"]);
    }
}

static void ui_housekeeping() {
    uint32_t now = hal().ms();
    std::vector<std::function<void(const Reply &)>> late;
    for (auto it = g_pending.begin(); it != g_pending.end();) {
        if (now - it->second.sent > 15000) { late.push_back(std::move(it->second.done)); it = g_pending.erase(it); }
        else ++it;
    }
    for (auto it = g_transfers.begin(); it != g_transfers.end();)
        it = now - it->second.touched > 20000 ? g_transfers.erase(it) : std::next(it);
    Reply r;
    r.code = "timeout";
    r.msg = "The computer did not answer in time";
    for (auto &f : late) if (f) f(r);
}

// ---- link thread ----
static bool send_json(TlsClient &c, const Json &j) { return c.send_frame(1, j.dump()); }

// Waits for one JSON message, answering pings.
static bool recv_json(TlsClient &c, int timeout_ms, Json &out, std::string &err) {
    uint32_t start = hal().ms();
    while ((int)(hal().ms() - start) < timeout_ms) {
        uint8_t type;
        std::string p;
        int r = c.recv_frame(50, type, p);
        if (r < 0) { err = "Connection closed"; return false; }
        if (r == 0) continue;
        if (type != 1) { err = "Protocol error"; return false; }
        out = Json::parse(p);
        if (!out.valid()) { err = "Protocol error"; return false; }
        std::string t = out["t"].str();
        if (t == "ping") { Json pong; pong.set("t", "pong"); send_json(c, pong); continue; }
        if (t == "bye") {
            std::string code = out["code"].str();
            if (code == "auth") err = "This computer no longer trusts the device. Pair again.";
            else if (code == "version") err = "The companion app uses another protocol version";
            else if (code == "pair_closed") err = "Pairing is not open on the computer";
            else if (code == "pair_denied") err = "Pairing was declined on the computer";
            else if (code == "pair_timeout") err = "Pairing timed out";
            else if (code == "locked") err = "Too many failed attempts. Try again in a minute.";
            else err = clip(clean_text(out["msg"].str("Closed by the computer")), 120);
            return false;
        }
        return true;
    }
    err = "The computer did not answer";
    return false;
}

static Json hello() {
    Json j;
    HwInfo i = hal().info();
    j.set("t", "hello").set("v", 1).set("device_id", i.device_id).set("name", i.simulated ? "PocketOS Simulator" : "PocketOS")
        .set("model", i.simulated ? "simulator" : i.board).set("fw", kVersion);
    return j;
}

static bool is_computer(TlsClient &c, const PairedPc &pc) { return linkcrypto::same(b64(c.fingerprint()), pc.fp); }

enum class AuthResult { Ok, Retry, Rejected };

static AuthResult authenticate(TlsClient &c, const PairedPc &pc, std::vector<std::string> &caps, std::string &err) {
    if (!is_computer(c, pc)) {
        err = "The computer's identity changed. Connection refused.";
        return AuthResult::Rejected;
    }
    Json m;
    if (!send_json(c, hello()) || !recv_json(c, 5000, m, err)) return AuthResult::Retry;
    Bytes sn, secret;
    if (m["t"].str() != "hello" || !b64_decode(m["nonce"].str(), sn) || sn.size() != 32 || !b64_decode(pc.secret, secret)) {
        err = "Protocol error";
        return AuthResult::Retry;
    }
    std::string dev = hal().info().device_id;
    Bytes cn = nonce();
    Json a;
    a.set("t", "auth").set("cnonce", b64(cn)).set("mac", linkcrypto::auth_mac("pocketos-auth-v1 client", secret, dev, sn, cn, c.fingerprint()));
    if (!send_json(c, a)) return AuthResult::Retry;
    if (!recv_json(c, 5000, m, err)) return err.find("Pair again") != std::string::npos ? AuthResult::Rejected : AuthResult::Retry;
    if (m["t"].str() != "auth_ok" || !linkcrypto::same(m["mac"].str(), linkcrypto::auth_mac("pocketos-auth-v1 server", secret, dev, cn, sn, c.fingerprint()))) {
        err = "The computer could not prove its identity";
        return AuthResult::Rejected;
    }
    m["caps"].each([&](JsonRef x) { caps.push_back(x.str()); });
    return AuthResult::Ok;
}

static std::string session(TlsClient &c, uint32_t gen) {
    int64_t tx = 0, rx = 0;
    uint32_t last_rx = hal().ms(), last_ping = last_rx;
    while (g_generation == gen) {
        std::deque<Out> out;
        { std::lock_guard<std::mutex> l(g_m); out.swap(g_out); }
        for (auto &o : out) {
            std::string f = format("{\"t\":\"req\",\"id\":%d,\"seq\":%lld,\"m\":\"%s\",\"p\":", o.id, (long long)++tx, o.method.c_str()) + o.params + "}";
            if (!c.send_frame(1, f)) return "Connection lost";
        }
        uint8_t type;
        std::string p;
        int r = c.recv_frame(10, type, p);
        if (r < 0) return "Connection lost";
        uint32_t now = hal().ms();
        // Also while data keeps arriving: the companion drops a device it does not hear from.
        if (now - last_ping > 10000) { last_ping = now; if (!c.send_frame(1, "{\"t\":\"ping\"}")) return "Connection lost"; }
        if (r == 0) {
            if (now - last_rx > 30000) return "The computer stopped responding";
            continue;
        }
        last_rx = now;
        if (type == 2) {
            if (p.size() < 8) return "Protocol error";
            auto u32 = [&](int i) { return (uint32_t)(uint8_t)p[i] << 24 | (uint32_t)(uint8_t)p[i + 1] << 16 | (uint32_t)(uint8_t)p[i + 2] << 8 | (uint8_t)p[i + 3]; };
            uint32_t xfer = u32(0), off = u32(4);
            ui_post([gen, xfer, off, p] {
                if (g_generation != gen) return;
                if (g_transfers.size() > 4 && !g_transfers.count(xfer)) return;
                auto &t = g_transfers[xfer];
                if (off != t.data.size() || off + p.size() - 8 > 320 * 320 * 2) return;
                t.data.insert(t.data.end(), p.begin() + 8, p.end());
                t.touched = hal().ms();
                try_deliver(xfer);
            });
            continue;
        }
        auto m = std::make_shared<Json>(Json::parse(p));
        if (!m->valid()) return "Protocol error";
        std::string t = (*m)["t"].str();
        if (t == "ping") { if (!c.send_frame(1, "{\"t\":\"pong\"}")) return "Connection lost"; continue; }
        if (t == "pong") continue;
        if (t == "bye") return (*m)["code"].str() == "expired" ? "Session renewed" : clip(clean_text((*m)["msg"].str("Closed by the computer")), 120);
        if (t == "evt" && (*m)["seq"].i64() != ++rx) return "Protocol error";
        ui_post([gen, m] { if (g_generation == gen) ui_message(m); });  // never show one computer's data as another's
    }
    return "";
}

static bool parse_found(const std::string &from, const std::string &data, FoundPc &f) {
    Json j = Json::parse(data);
    if (!j.valid() || j["pocketos"].num() != 1) return false;
    f = {j["pc_id"].str(), clip(clean_text(j["name"].str("Computer")), 40), j["os"].str(), from, (int)j["port"].num(47811)};
    return f.port >= 1 && f.port <= 65535;
}

// The computer does not answer where it used to: the router may have given it
// another address. Anyone can answer a search, so an address counts only when the
// pinned certificate is there, and nothing is sent to one that has another.
static bool find_again(TlsClient &c, PairedPc &pc, uint32_t gen) {
    struct Search { const PairedPc &pc; std::vector<FoundPc> all; } s{pc, {}};
    udp_broadcast_query("POCKETOS?1", g_discovery_port, 2500, [](void *ctx, const std::string &from, const std::string &data) {
        auto &s = *(Search *)ctx;
        FoundPc f;
        if (s.all.size() >= 4 || !parse_found(from, data, f) || f.id != s.pc.id || (f.host == s.pc.host && f.port == s.pc.port)) return;
        for (auto &x : s.all) if (x.host == f.host && x.port == f.port) return;
        s.all.push_back(std::move(f));
    }, &s);
    for (auto &f : s.all) {
        std::string err;
        if (g_generation != gen) return false;
        if (!c.connect(f.host, f.port, 3000, err) || !is_computer(c, pc)) continue;
        pc.host = f.host;
        pc.port = f.port;
        return true;
    }
    c.close();
    return false;
}

static void keep_address(const PairedPc &pc, uint32_t gen) {
    {
        std::lock_guard<std::mutex> l(g_m);
        if (g_generation != gen) return;
        g_target.host = pc.host;
        g_target.port = pc.port;
    }
    log(LogLevel::Info, "link", "%s has a new address", pc.name.c_str());
    ui_post([id = pc.id, host = pc.host, port = pc.port, gen] {
        if (g_generation != gen) return;
        for (auto &p : g_pcs) if (p.id == id) { p.host = host; p.port = port; }
        save_pcs();
        publish(Topic::Link);
    });
}

static void thread_main() {
    int backoff = 1000;
    for (;;) {
        PairedPc pc;
        bool have;
        uint32_t gen = g_generation;
        { std::lock_guard<std::mutex> l(g_m); have = g_has_target; pc = g_target; }
        WifiStatus w = hal().wifi();
        if (!have || w.state != WifiState::Connected) {
            if (have) ui_post([gen] { if (g_generation == gen) set_state(LinkState::Retrying, "Waiting for Wi-Fi"); });
            for (int i = 0; i < 5 && g_generation == gen; i++) hal().sleep_ms(100);
            continue;
        }
        std::string err;
        std::vector<std::string> caps;
        AuthResult res = AuthResult::Retry;
        {
            TlsClient c;
            bool there = c.connect(pc.host, pc.port, 6000, err), moved = false;
            if (there) res = authenticate(c, pc, caps, err);
            if ((!there || !is_computer(c, pc)) && g_generation == gen && find_again(c, pc, gen)) {
                moved = true;
                res = authenticate(c, pc, caps, err);
            }
            if (res == AuthResult::Ok && g_generation == gen) {
                backoff = 1000;
                if (moved) keep_address(pc, gen);
                {
                    // Left over from the lost connection; their callers were already told they failed.
                    std::lock_guard<std::mutex> l(g_m);
                    g_out.clear();
                }
                g_online = true;
                log(LogLevel::Info, "link", "connected to %s", pc.name.c_str());
                ui_post([caps, gen] { if (g_generation == gen) { set_state(LinkState::Online, ""); g_caps = caps; publish(Topic::Link); } });
                err = session(c, gen);
                g_online = false;
            }
        }
        if (g_generation != gen) { backoff = 1000; continue; }
        log(LogLevel::Warn, "link", "%s", err.c_str());
        bool rejected = res == AuthResult::Rejected;
        ui_post([err, rejected, gen] { if (g_generation == gen) set_state(rejected ? LinkState::Rejected : LinkState::Retrying, err); });
        int wait = rejected ? 60000 : backoff;
        for (int i = 0; i < wait / 100 && g_generation == gen; i++) hal().sleep_ms(100);
        backoff = std::min(backoff * 2, 30000);
    }
}

void start() {
    g_pcs.clear();
    std::string raw;
    if (hal().kv_get("pair", "pcs", raw)) {
        Json j = Json::parse(raw);
        j.ref().each([](JsonRef p) {
            PairedPc x;
            x.id = p["id"].str(); x.name = p["name"].str(); x.os = p["os"].str(); x.host = p["host"].str();
            x.port = (int)p["port"].num(47811); x.fp = p["fp"].str(); x.secret = p["secret"].str(); x.broadcast = p["bc"].str();
            p["macs"].each([&](JsonRef m) { x.macs.push_back(m.str()); });
            g_pcs.push_back(std::move(x));
        });
    }
    g_active = settings::get("active_pc");
    if (!active()) g_active = g_pcs.empty() ? "" : g_pcs[0].id;
    retarget();
    static bool running = false;
    if (running) return;
    running = true;
    hal().spawn("link", 10240, 4, thread_main);
    static Timer keeper(1000, ui_housekeeping);
    static Subscription learn = subscribe(Topic::Link, [](const Event &) {
        static std::string asked;
        if (g_state != LinkState::Online) { asked.clear(); return; }
        if (asked == g_active) return;
        asked = g_active;
        std::string id = g_active;
        // Remember the network card addresses while the computer is on, for Wake-on-LAN later.
        request("pc.info", Json(), [id](const Reply &r) {
            if (!r.ok) return;
            for (auto &p : g_pcs) {
                if (p.id != id) continue;
                std::vector<std::string> macs;
                r.data["macs"].each([&](JsonRef m) { if (macs.size() < 3) macs.push_back(m.str()); });
                std::string bc = r.data["broadcast"].str(), name = clip(clean_text(r.data["name"].str(p.name.c_str())), 40);
                if (macs == p.macs && bc == p.broadcast && name == p.name) return;
                p.macs = macs; p.broadcast = bc; p.name = name;
                save_pcs();
                publish(Topic::Link);
            }
        });
    });
}

// ---- pairing ----
static std::atomic<int> g_pair_answer{0};  // 0 undecided, 1 match, -1 cancelled
static std::atomic<bool> g_pairing{false};

static std::string pair_thread(const std::string &host, int port, const std::function<void(const char *, std::string)> &stage) {
    TlsClient c;
    std::string err;
    if (!c.connect(host, port, 6000, err)) return err;
    Json m;
    if (!send_json(c, hello()) || !recv_json(c, 5000, m, err)) return err.empty() ? "Connection lost" : err;
    if (m["t"].str() != "hello") return "Protocol error";
    PairedPc pc;
    pc.id = m["pc_id"].str();
    pc.name = clip(clean_text(m["name"].str("Computer")), 40);
    pc.os = m["os"].str();
    pc.host = host;
    pc.port = port;
    pc.fp = b64(c.fingerprint());
    if (pc.id.empty()) return "Protocol error";
    std::string dev = hal().info().device_id;
    Bytes nd = nonce(), ns;
    Json b;
    b.set("t", "pair_begin").set("commit", linkcrypto::pair_commit(nd, dev, c.fingerprint()));
    if (!send_json(c, b) || !recv_json(c, 5000, m, err)) return err.empty() ? "Connection lost" : err;
    if (m["t"].str() != "pair_nonce" || !b64_decode(m["ns"].str(), ns) || ns.size() != 32) return "Protocol error";
    Json rv;
    rv.set("t", "pair_reveal").set("nd", b64(nd));
    if (!send_json(c, rv)) return "Connection lost";
    stage("code", linkcrypto::pair_code(c.fingerprint(), nd, ns, dev));

    uint32_t start = hal().ms();
    bool confirmed = false;
    while (hal().ms() - start < 120000) {
        if (g_pair_answer < 0) return "Pairing cancelled";
        if (g_pair_answer > 0 && !confirmed) {
            confirmed = true;
            Json ok;
            ok.set("t", "pair_confirm");
            if (!send_json(c, ok)) return "Connection lost";
            stage("waiting", pc.name);
        }
        err.clear();
        if (!recv_json(c, 200, m, err)) {
            if (err == "The computer did not answer") continue;
            return err;
        }
        if (m["t"].str() != "pair_ok") return "Protocol error";
        Bytes secret;
        // Never accept a credential before the user compared the codes here.
        if (!confirmed || !b64_decode(m["secret"].str(), secret) || secret.size() != 32) return "Protocol error";
        pc.secret = m["secret"].str();
        ui_post([pc] {
            g_pcs.erase(std::remove_if(g_pcs.begin(), g_pcs.end(), [&](const PairedPc &p) { return p.id == pc.id; }), g_pcs.end());
            if (g_pcs.size() >= 6) g_pcs.erase(g_pcs.begin());
            g_pcs.push_back(pc);
            save_pcs();
            select(pc.id);
        });
        stage("paired", pc.name);
        return "";
    }
    return "Pairing timed out";
}

void pair(const std::string &host, int port, PairCallback cb) {
    if (g_pairing.exchange(true)) { cb("failed", "Pairing is already running"); return; }
    g_pair_answer = 0;
    hal().spawn("pair", 10240, 4, [host, port, cb] {
        auto stage = [cb](const char *s, std::string v) { std::string n = s; ui_post([cb, n, v] { cb(n, v); }); };
        std::string err = pair_thread(host, port, stage);
        g_pairing = false;
        if (!err.empty()) stage("failed", err);
    });
}
void pair_confirm(bool match) { g_pair_answer = match ? 1 : -1; }
void pair_cancel() { g_pair_answer = -1; }

// ---- discovery and wake ----
void set_discovery_port(int port) { g_discovery_port = port; }

void discover(std::function<void(std::vector<FoundPc>)> done) {
    auto found = std::make_shared<std::vector<FoundPc>>();
    run_background([found] {
        udp_broadcast_query("POCKETOS?1", g_discovery_port, 2500, [](void *ctx, const std::string &from, const std::string &data) {
            auto &list = *(std::vector<FoundPc> *)ctx;
            FoundPc f;
            if (list.size() >= 12 || !parse_found(from, data, f)) return;
            for (auto &x : list) if (x.id == f.id) return;
            list.push_back(std::move(f));
        }, found.get());
    }, [found, done] { done(*found); });
}

bool wake(const PairedPc &pc, std::string &error) {
    if (pc.macs.empty()) { error = "No network card address known. Connect once first."; return false; }
    bool ok = false;
    for (auto &m : pc.macs) {
        unsigned v[6];
        if (sscanf(m.c_str(), "%2x:%2x:%2x:%2x:%2x:%2x", v, v + 1, v + 2, v + 3, v + 4, v + 5) != 6) continue;
        std::vector<uint8_t> pkt(6, 0xFF);
        for (int i = 0; i < 16; i++) for (int k = 0; k < 6; k++) pkt.push_back((uint8_t)v[k]);
        ok = udp_send_broadcast(pc.broadcast.empty() ? "255.255.255.255" : pc.broadcast, 9, pkt) || ok;
    }
    if (!ok) error = "The wake packet could not be sent";
    return ok;
}

}  // namespace link
}  // namespace pos
