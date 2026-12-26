#include "hal_sim.h"

#include <SDL.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <random>
#include <thread>

#include "lvgl.h"
#include "pos/util.h"

namespace pos {
namespace fs = std::filesystem;

SimHal::SimHal(std::string dir, bool audio, bool vt) : dir_(std::move(dir)), virtual_(vt) {
    std::error_code ec;
    fs::create_directories(fs::path(dir_) / "data", ec);
    fs::create_directories(fs::path(dir_) / "sdcard", ec);
    fs::permissions(dir_, fs::perms::owner_all, ec);
    if (FILE *f = fopen((dir_ + "/nvs.json").c_str(), "rb")) {
        std::string s;
        char b[4096];
        size_t n;
        while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n);
        fclose(f);
        Json j = Json::parse(s);
        if (j.valid())
            for (const cJSON *c = j.ref().raw()->child; c; c = c->next)
                if (cJSON_IsString(c)) kv_[c->string] = c->valuestring;
    }
    if (audio && SDL_InitSubSystem(SDL_INIT_AUDIO) == 0) {
        SDL_AudioSpec want{};
        want.freq = 22050; want.format = AUDIO_S16SYS; want.channels = 1; want.samples = 512;
        audio_ = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
        if (audio_) SDL_PauseAudioDevice(audio_, 0);
    }
}

HwInfo SimHal::info() {
    static std::string id = [this] {
        std::string v;
        if (!kv_get("system", "device_id", v)) {
            uint8_t r[16];
            random(r, 16);
            v = hex_encode(r, 16);
            kv_set("system", "device_id", v);
        }
        return v;
    }();
    HwInfo i;
    i.simulated = true;
    i.chip = "Desktop simulator";
    i.board = "Simulated 240 x 320 panel";
    i.display = "240 x 320, RGB565";
    i.touch = "Mouse";
    i.audio = "Host speakers";
    i.device_id = id;
    return i;
}

uint32_t SimHal::ms() {
    if (virtual_) return virtual_ms_;
    static auto t0 = std::chrono::steady_clock::now();
    return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}
void SimHal::sleep_ms(uint32_t n) { std::this_thread::sleep_for(std::chrono::milliseconds(n)); }

void SimHal::random(uint8_t *out, size_t len) {
    std::random_device rd;  // CSPRNG on Windows, macOS and Linux
    for (size_t i = 0; i < len; i += 4) {
        uint32_t v = rd();
        memcpy(out + i, &v, len - i < 4 ? len - i : 4);
    }
}
void SimHal::spawn(const char *, size_t, int, std::function<void()> fn) { std::thread(std::move(fn)).detach(); }

MemInfo SimHal::memory() { return {}; }  // host memory says nothing about the ESP32

void SimHal::set_landscape(bool l) {
    lv_display_t *d = lv_display_get_default();
    if (d) lv_display_set_resolution(d, l ? 320 : 240, l ? 240 : 320);
}

bool SimHal::save_kv() {
    Json j;
    for (auto &p : kv_) j.set(p.first.c_str(), p.second);
    std::string s = j.dump(), path = dir_ + "/nvs.json", tmp = path + ".new";
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
    fclose(f);
    std::error_code ec;
    fs::rename(tmp, path, ec);
    return ok && !ec;
}
bool SimHal::kv_get(const std::string &ns, const std::string &k, std::string &v) {
    std::lock_guard<std::mutex> l(m_);
    auto it = kv_.find(ns + "/" + k);
    if (it == kv_.end()) return false;
    v = it->second;
    return true;
}
bool SimHal::kv_set(const std::string &ns, const std::string &k, const std::string &v) {
    if (v.size() > 3900) return false;  // same limit as NVS strings on the device
    std::lock_guard<std::mutex> l(m_);
    kv_[ns + "/" + k] = v;
    return save_kv();
}
void SimHal::kv_erase(const std::string &ns, const std::string &k) {
    std::lock_guard<std::mutex> l(m_);
    kv_.erase(ns + "/" + k);
    save_kv();
}
void SimHal::kv_erase_all() {
    std::lock_guard<std::mutex> l(m_);
    kv_.clear();
    save_kv();
    std::error_code ec;
    for (auto &e : fs::directory_iterator(dir_ + "/data", ec)) if (e.is_regular_file()) fs::remove(e.path(), ec);
}

static StorageInfo measure(const std::string &p, uint64_t total) {
    StorageInfo s;
    s.present = true;
    s.path = p;
    s.total = total;
    std::error_code ec;
    for (auto &e : fs::recursive_directory_iterator(p, ec)) if (e.is_regular_file(ec)) s.used += e.file_size(ec);
    return s;
}
StorageInfo SimHal::data() {
    static uint32_t at = 0;
    static StorageInfo cached;
    if (cached.path.empty() || ms() - at > 2000) { cached = measure(dir_ + "/data", 2u << 20); at = ms(); }
    return cached;
}
StorageInfo SimHal::sd() { return measure(dir_ + "/sdcard", 32ull << 30); }

void SimHal::tone(int hz, int len) {
    if (!audio_) return;
    int n = 22050 * len / 1000;
    std::vector<int16_t> b(n);
    double amp = 9000.0 * volume_ / 100;
    for (int i = 0; i < n; i++) {
        double env = std::min({1.0, i / 60.0, (n - i) / 200.0});
        b[i] = (int16_t)(std::sin(2 * 3.14159265 * hz * i / 22050) * amp * env);
    }
    if (SDL_GetQueuedAudioSize(audio_) < 44100) SDL_QueueAudio(audio_, b.data(), n * 2);
}

Battery SimHal::battery() {
    Battery b;
    b.present = true;
    b.percent = 72;
    b.volts = 3.9f;
    return b;
}

void SimHal::wifi_enable(bool on) {
    std::lock_guard<std::mutex> l(m_);
    wifi_ = {};
    wifi_.state = on ? WifiState::Connecting : WifiState::Off;
    wifi_.ssid = on ? "SIM-Host-Network" : "";
    wifi_since_ = ms();
}
void SimHal::wifi_scan(std::function<void(std::vector<WifiNetwork>)> done) {
    std::thread([done] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        done({{"SIM-Host-Network", -48, true}, {"SIM-Workshop", -63, true}, {"SIM-Guest", -71, false}, {"SIM-Far-Away", -86, true}});
    }).detach();
}
void SimHal::wifi_connect(const std::string &ssid, const std::string &) {
    std::lock_guard<std::mutex> l(m_);
    wifi_ = {};
    wifi_.state = WifiState::Connecting;
    wifi_.ssid = ssid;
    wifi_since_ = ms();
}
void SimHal::wifi_disconnect() {
    std::lock_guard<std::mutex> l(m_);
    wifi_ = {};
    wifi_.state = WifiState::Idle;
}
WifiStatus SimHal::wifi() {
    std::lock_guard<std::mutex> l(m_);
    if (wifi_.state == WifiState::Connecting && ms() - wifi_since_ > 400) {
        wifi_.state = WifiState::Connected;
        wifi_.ip = "127.0.0.1";
        wifi_.gateway = "simulated";
        wifi_.mac = "02:00:00:00:00:01";
        wifi_.rssi = -48;
        wifi_.channel = 6;
    }
    return wifi_;
}

}  // namespace pos
