// Unit tests of the shared core. No framework: CHECK prints and counts.
#define SDL_MAIN_HANDLED
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "../../apps/tools/calc_eval.h"
#include "hal_sim.h"
#include "lvgl.h"
#include "pos/link.h"
#include "pos/os.h"

using namespace pos;
static int g_checks, g_failed;
#define CHECK(x) do { g_checks++; if (!(x)) { g_failed++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); } } while (0)
static void eq(const std::string &a, const std::string &b, int line) {
    g_checks++;
    if (a != b) { g_failed++; printf("FAIL line %d  got '%s', expected '%s'\n", line, a.c_str(), b.c_str()); }
}
#define EQ(a, b) eq(a, b, __LINE__)
using Bytes = std::vector<uint8_t>;
static Bytes raw(JsonRef v) { Bytes b; CHECK(b64_decode(v["b64"].str(), b)); return b; }

static void test_handshake() {
    std::ifstream f(VECTORS);
    std::stringstream s;
    s << f.rdbuf();
    Json j = Json::parse(s.str());
    CHECK(j["auth"].size() >= 2);
    CHECK(j["pairing"].size() >= 4);
    j["auth"].each([](JsonRef v) {
        Bytes sec = raw(v["secret"]), sn = raw(v["snonce"]), cn = raw(v["cnonce"]), fp = raw(v["fp"]);
        std::string d = v["device_id"].str();
        EQ(linkcrypto::auth_mac("pocketos-auth-v1 client", sec, d, sn, cn, fp), v["client_mac"]["b64"].str());
        EQ(linkcrypto::auth_mac("pocketos-auth-v1 server", sec, d, cn, sn, fp), v["server_mac"]["b64"].str());
    });
    j["pairing"].each([](JsonRef v) {
        Bytes nd = raw(v["nd"]), ns = raw(v["ns"]), fp = raw(v["fp"]);
        std::string d = v["device_id"].str();
        EQ(linkcrypto::pair_commit(nd, d, fp), v["commit"]["b64"].str());
        EQ(linkcrypto::pair_code(fp, nd, ns, d), v["code"].str());
    });
}

static void test_text() {
    Bytes b;
    CHECK(b64_decode("", b) && b.empty());
    CHECK(!b64_decode("abc", b));
    CHECK(!b64_decode("ab=c", b));
    CHECK(!b64_decode("a===", b));
    CHECK(!b64_decode("ab*=", b));
    CHECK(b64_decode("aGk=", b) && b.size() == 2);
    for (int n = 0; n < 40; n++) {
        Bytes in(n), out;
        for (int i = 0; i < n; i++) in[i] = (uint8_t)(i * 37 + n);
        CHECK(b64_decode(b64_encode(in.data(), n), out) && out == in);
    }
    EQ(clip("hello", 5), "hello");
    EQ(clip("h\xC3\xA9llo", 2), "h\xE2\x80\xA6");  // never cuts inside a character
    EQ(clean_text("a\x1b[31mb\x07\r\nc"), "a[31mb\nc");
    EQ(clean_text("ok \xE2\x9C\x93"), "ok [ok]");
    EQ(clean_text("bad \xFF\xC3"), "bad ");
    EQ(clean_text("\xF0\x9F\x98\x80"), "\xC2\xB7");
    EQ(clean_text(std::string("x\0y", 3)), "xy");
    EQ(fmt_bytes(1536), "1.5 KB");
    EQ(fmt_duration(3725), "1h 02m");
    EQ(fmt_rate(125000), "1.0 Mbps");
    std::string big(5000, 'x');
    CHECK(format("%s", big.c_str()).size() == 5000);
}

static void test_json() {
    Json j = Json::parse("{\"a\":\"x\",\"n\":3,\"l\":[1,2],\"b\":true,\"z\":null}");
    EQ(j["n"].str("no"), "no");  // a wrong type reads as the fallback
    CHECK(j["a"].num(7) == 7);
    CHECK(!j["z"]);
    CHECK(!j["missing"]["deeper"]);
    CHECK(j["l"].size() == 2 && j["l"].at(9).num(-1) == -1);
    CHECK(!Json::parse("{\"a\":").valid());
    CHECK(!Json::parse("{\"a\":")["a"]);
    // A hostile peer must not be able to exhaust a small thread stack.
    CHECK(Json::parse(std::string(20, '[') + std::string(20, ']')).valid());
    CHECK(!Json::parse(std::string(200, '[') + std::string(200, ']')).valid());
}

static void test_calc() {
    using namespace calc;
    auto v = [](const char *e, double a = 0) { Result r = evaluate(e, a); return r.status == Status::Ok ? r.value : NAN; };
    CHECK(v("2+3*4") == 14);
    CHECK(v("(2+3)*4") == 20);
    CHECK(v("-3+5") == 2);
    CHECK(v("2(3+1") == 8);
    CHECK(std::fabs(v("200+10%") - 220) < 1e-9);
    CHECK(std::fabs(v("200*10%") - 20) < 1e-9);
    CHECK(v("A*2", 21) == 42);
    CHECK(evaluate("1/0").status == Status::DivideByZero);
    CHECK(evaluate("").status == Status::Empty);
    CHECK(evaluate("2+").status == Status::Incomplete);
    CHECK(evaluate("2..3").status != Status::Ok);
    CHECK(evaluate(std::string(20000, '(')).status != Status::Ok);  // no stack overflow
    EQ(format_number(v("0.1+0.2")), "0.3");
}

static void test_storage(const std::string &dir) {
    std::string s;
    CHECK(store::write("a.json", "one"));
    CHECK(store::write("a.json", "two"));
    CHECK(store::read("a.json", s) && s == "two");
    CHECK(!store::read("none.json", s));
    settings::set("k", "v");
    settings::set_int("n", 42);
    CHECK(!hal().kv_set("t", "big", std::string(4000, 'x')));  // same limit as NVS
    settings::load();
    EQ(settings::get("k"), "v");
    CHECK(settings::get_int("n", 0) == 42);
    SimHal other(dir, false, true);  // what a restart would read
    CHECK(other.kv_get("t", "missing", s) == false);
}

static void test_events() {
    int hits = 0;
    {
        Subscription a = subscribe(Topic::Apps, [&](const Event &) { hits++; });
        publish(Topic::Apps);
        publish(Topic::Clock);
        CHECK(hits == 1);
    }
    publish(Topic::Apps);
    CHECK(hits == 1);  // a destroyed subscription gets nothing
    // A subscriber may remove itself, or another one, during delivery.
    Subscription self, victim;
    int v = 0;
    self = subscribe(Topic::Apps, [&](const Event &) { hits++; self.reset(); victim.reset(); });
    victim = subscribe(Topic::Apps, [&](const Event &) { v++; });
    publish(Topic::Apps);
    publish(Topic::Apps);
    CHECK(hits == 2);
    CHECK(v == 0);
    bool ran = false;
    ui_post([&] { ran = true; });
    CHECK(!ran);
    ui_drain();
    CHECK(ran);
    for (int i = 0; i < 200; i++) notifications::push("t", std::to_string(i), "", "info");
    CHECK(notifications::all().size() <= 60);  // bounded
    EQ(notifications::all().front().title, "199");
    notifications::clear();
    CHECK(notifications::unread() == 0);
}

int main() {
    std::string dir = (std::filesystem::temp_directory_path() / "pocketos-core-tests").string();
    std::filesystem::remove_all(dir);
    static SimHal hw(dir, false, true);
    set_hal(&hw);
    lv_init();
    test_handshake();
    test_text();
    test_json();
    test_calc();
    test_storage(dir);
    test_events();
    std::filesystem::remove_all(dir);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    fflush(stdout);
    fflush(nullptr);
    std::_Exit(g_failed ? 1 : 0);
}
