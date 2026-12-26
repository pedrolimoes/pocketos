#include "hal_esp32.h"

#include <sys/time.h>

#include <algorithm>
#include <cstring>
#include <ctime>

#include "esp_chip_info.h"
#include "esp_event.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_ota_ops.h"
#include "esp_psram.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "pos/util.h"
#include "sdkconfig.h"

namespace pos {
static const char *TAG = "hal";
static constexpr const char *kStorage = "/data";

bool EspHal::begin() {
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "settings storage is unreadable (%s), starting clean", esp_err_to_name(e));
        nvs_flash_erase();
        e = nvs_flash_init();
    }
    esp_vfs_littlefs_conf_t c = {};
    c.base_path = kStorage;
    c.partition_label = "storage";
    c.format_if_mount_failed = true;
    esp_err_t f = esp_vfs_littlefs_register(&c);
    storage_ok_ = f == ESP_OK;
    if (f != ESP_OK) ESP_LOGE(TAG, "internal storage: %s", esp_err_to_name(f));
    return e == ESP_OK && storage_ok_;
}

HwInfo EspHal::info() {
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
    esp_chip_info_t c;
    esp_chip_info(&c);
    i.chip = format("ESP32-S3 rev %d.%d, %d cores", c.revision / 100, c.revision % 100, c.cores);
    i.board = CONFIG_POS_BOARD_NAME;
#if CONFIG_POS_BOARD_VERIFIED
    i.board_verified = true;
#endif
    uint32_t flash = 0;
    if (esp_flash_get_physical_size(nullptr, &flash) == ESP_OK) i.flash_bytes = flash;
    i.psram_bytes = esp_psram_is_initialized() ? esp_psram_get_size() : 0;
    i.display = "ILI9341, 240 x 320";
    i.touch = touch_ok ? "FT6336 family" : "Not responding";
    i.audio = audio_ok ? "ES8311" : "";
    i.device_id = id;
    return i;
}

uint32_t EspHal::ms() { return (uint32_t)(esp_timer_get_time() / 1000); }
void EspHal::sleep_ms(uint32_t n) { vTaskDelay(pdMS_TO_TICKS(n) ? pdMS_TO_TICKS(n) : 1); }
// Hardware generator; it is a true random source while the radio is on, which covers
// every use that matters (nonces are only made for network sessions).
void EspHal::random(uint8_t *out, size_t len) { esp_fill_random(out, len); }

void EspHal::spawn(const char *name, size_t stack, int priority, std::function<void()> fn) {
    auto *f = new std::function<void()>(std::move(fn));
    BaseType_t ok = xTaskCreatePinnedToCore([](void *p) {
        auto *f = (std::function<void()> *)p;
        (*f)();
        delete f;
        vTaskDelete(nullptr);
    }, name, stack, f, priority, nullptr, 0);  // the UI owns core 1
    if (ok != pdPASS) { ESP_LOGE(TAG, "no memory for task %s", name); delete f; }
}

MemInfo EspHal::memory() {
    MemInfo m;
    m.heap_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    m.heap_total = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
    m.heap_min_free = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    m.heap_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    m.psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    m.psram_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    return m;
}
void EspHal::reboot() { esp_restart(); }

bool EspHal::time_valid() { return time(nullptr) > 1700000000; }
void EspHal::set_time(int64_t t) { timeval v{(time_t)t, 0}; settimeofday(&v, nullptr); }
void EspHal::set_timezone(const std::string &tz) { setenv("TZ", tz.c_str(), 1); tzset(); }

// ---- key/value ----
bool EspHal::kv_get(const std::string &ns, const std::string &k, std::string &v) {
    nvs_handle_t h;
    if (nvs_open(ns.c_str(), NVS_READONLY, &h) != ESP_OK) return false;
    size_t n = 0;
    bool ok = nvs_get_str(h, k.c_str(), nullptr, &n) == ESP_OK && n > 0;
    if (ok) {
        v.resize(n);
        ok = nvs_get_str(h, k.c_str(), &v[0], &n) == ESP_OK;
        v.resize(ok ? n - 1 : 0);
    }
    nvs_close(h);
    return ok;
}
bool EspHal::kv_set(const std::string &ns, const std::string &k, const std::string &v) {
    nvs_handle_t h;
    if (v.size() > 3900 || nvs_open(ns.c_str(), NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t e = nvs_set_str(h, k.c_str(), v.c_str());
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    if (e != ESP_OK) ESP_LOGE(TAG, "saving %s/%s: %s", ns.c_str(), k.c_str(), esp_err_to_name(e));
    return e == ESP_OK;
}
void EspHal::kv_erase(const std::string &ns, const std::string &k) {
    nvs_handle_t h;
    if (nvs_open(ns.c_str(), NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_key(h, k.c_str());
    nvs_commit(h);
    nvs_close(h);
}
void EspHal::kv_erase_all() {
    if (wifi_ready_) { wifi_enable(false); esp_wifi_restore(); }
    nvs_flash_deinit();
    nvs_flash_erase();
    nvs_flash_init();
    if (storage_ok_) esp_littlefs_format("storage");
}

StorageInfo EspHal::data() {
    StorageInfo s;
    s.path = kStorage;
    size_t total = 0, used = 0;
    s.present = storage_ok_ && esp_littlefs_info("storage", &total, &used) == ESP_OK;
    s.total = total;
    s.used = used;
    return s;
}

// ---- Wi-Fi ----
void EspHal::begin_network() {
    if (esp_netif_init() != ESP_OK || esp_event_loop_create_default() != ESP_OK) return;
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t c = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t e = esp_wifi_init(&c);
    if (e != ESP_OK) { ESP_LOGE(TAG, "wifi: %s", esp_err_to_name(e)); return; }
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, this);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, this);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_timer_create_args_t t = {};
    t.callback = [](void *s) { ((EspHal *)s)->retry(); };
    t.arg = this;
    t.name = "wifi_retry";
    esp_timer_handle_t h = nullptr;
    esp_timer_create(&t, &h);
    retry_timer_ = h;
    esp_sntp_config_t n = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    n.start = false;
    esp_netif_sntp_init(&n);
    wifi_ready_ = true;
}

void EspHal::retry() {
    { std::lock_guard<std::mutex> l(m_); if (!on_ || !want_) return; st_.state = WifiState::Connecting; }
    esp_wifi_connect();
}

static std::string reason_text(int r) {
    switch (r) {
        case WIFI_REASON_AUTH_FAIL:
        case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_HANDSHAKE_TIMEOUT: return "Wrong password";
        case WIFI_REASON_NO_AP_FOUND: return "Network not found";
        case WIFI_REASON_BEACON_TIMEOUT: return "Signal lost";
        default: return format("Connection failed (code %d)", r);
    }
}

void EspHal::on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data) {
    auto *s = (EspHal *)arg;
    if (base == IP_EVENT) {
        auto *e = (ip_event_got_ip_t *)data;
        char ip[16], gw[16];
        esp_ip4addr_ntoa(&e->ip_info.ip, ip, sizeof ip);
        esp_ip4addr_ntoa(&e->ip_info.gw, gw, sizeof gw);
        {
            std::lock_guard<std::mutex> l(s->m_);
            s->st_.state = WifiState::Connected;
            s->st_.ip = ip;
            s->st_.gateway = gw;
            s->st_.error.clear();
            s->tries_ = 0;
        }
        static bool once = false;
        if (!once) { once = true; esp_netif_sntp_start(); }
        return;
    }
    if (id == WIFI_EVENT_STA_START) {
        wifi_config_t c;
        bool saved = esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK && c.sta.ssid[0];
        {
            std::lock_guard<std::mutex> l(s->m_);
            s->want_ = saved;
            s->st_.state = saved ? WifiState::Connecting : WifiState::Idle;
            if (saved) s->st_.ssid.assign((char *)c.sta.ssid, strnlen((char *)c.sta.ssid, 32));
        }
        if (saved) esp_wifi_connect();
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        auto *e = (wifi_event_sta_disconnected_t *)data;
        std::lock_guard<std::mutex> l(s->m_);
        s->st_.ip.clear();
        s->st_.gateway.clear();
        if (!s->on_) { s->st_.state = WifiState::Off; return; }
        if (!s->want_) { s->st_.state = WifiState::Idle; return; }
        s->st_.state = WifiState::Failed;
        s->st_.error = reason_text(e->reason);
        int wait = std::min(2 << std::min(s->tries_++, 5), 60);  // 2 s, doubling to one minute
        esp_timer_stop((esp_timer_handle_t)s->retry_timer_);
        esp_timer_start_once((esp_timer_handle_t)s->retry_timer_, wait * 1000000ull);
    } else if (id == WIFI_EVENT_SCAN_DONE) {
        uint16_t n = 0;
        esp_wifi_scan_get_ap_num(&n);
        n = std::min<uint16_t>(n, 24);
        std::vector<wifi_ap_record_t> r(n);
        esp_wifi_scan_get_ap_records(&n, r.data());
        std::vector<WifiNetwork> out;
        for (int i = 0; i < n; i++) {
            std::string ssid((char *)r[i].ssid, strnlen((char *)r[i].ssid, 32));
            bool dup = ssid.empty();
            for (auto &o : out) if (o.ssid == ssid) dup = true;  // the driver sorts by signal
            if (!dup) out.push_back({ssid, r[i].rssi, r[i].authmode != WIFI_AUTH_OPEN});
        }
        std::function<void(std::vector<WifiNetwork>)> cb;
        { std::lock_guard<std::mutex> l(s->m_); cb.swap(s->scan_done_); }
        if (cb) cb(std::move(out));
    }
}

void EspHal::wifi_enable(bool on) {
    if (!wifi_ready_) return;
    { std::lock_guard<std::mutex> l(m_); on_ = on; tries_ = 0; st_ = {}; st_.state = on ? WifiState::Idle : WifiState::Off; if (!on) want_ = false; }
    esp_timer_stop((esp_timer_handle_t)retry_timer_);
    if (on) esp_wifi_start(); else esp_wifi_stop();
}
void EspHal::wifi_scan(std::function<void(std::vector<WifiNetwork>)> done) {
    { std::lock_guard<std::mutex> l(m_); scan_done_ = std::move(done); }
    wifi_scan_config_t c = {};
    if (wifi_ready_ && esp_wifi_scan_start(&c, false) == ESP_OK) return;
    std::function<void(std::vector<WifiNetwork>)> cb;
    { std::lock_guard<std::mutex> l(m_); cb.swap(scan_done_); }
    if (cb) cb({});
}
void EspHal::wifi_connect(const std::string &ssid, const std::string &password) {
    if (!wifi_ready_) return;
    wifi_config_t c = {};
    memcpy(c.sta.ssid, ssid.data(), std::min<size_t>(ssid.size(), 32));
    memcpy(c.sta.password, password.data(), std::min<size_t>(password.size(), 64));
    c.sta.threshold.authmode = password.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    { std::lock_guard<std::mutex> l(m_); want_ = false; tries_ = 0; }
    esp_timer_stop((esp_timer_handle_t)retry_timer_);
    esp_wifi_disconnect();
    esp_err_t e = esp_wifi_set_config(WIFI_IF_STA, &c);  // the driver keeps it in NVS
    std::lock_guard<std::mutex> l(m_);
    st_ = {};
    st_.ssid = ssid;
    want_ = e == ESP_OK;
    st_.state = want_ ? WifiState::Connecting : WifiState::Failed;
    if (!want_) st_.error = esp_err_to_name(e);
    else esp_timer_start_once((esp_timer_handle_t)retry_timer_, 300000);  // lets the old connection close first
}
void EspHal::wifi_disconnect() {
    { std::lock_guard<std::mutex> l(m_); want_ = false; st_ = {}; st_.state = WifiState::Idle; }
    esp_timer_stop((esp_timer_handle_t)retry_timer_);
    wifi_config_t none = {};
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &none);
}
WifiStatus EspHal::wifi() {
    std::lock_guard<std::mutex> l(m_);
    if (st_.state == WifiState::Connected) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) { st_.rssi = ap.rssi; st_.channel = ap.primary; }
        uint8_t mac[6];
        if (st_.mac.empty() && esp_wifi_get_mac(WIFI_IF_STA, mac) == ESP_OK) st_.mac = format("%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
    return st_;
}

// ---- updates ----
bool EspHal::update_supported() { return esp_ota_get_next_update_partition(nullptr) != nullptr; }
std::string EspHal::update_slot() {
    const esp_partition_t *p = esp_ota_get_running_partition();
    return p ? p->label : "";
}
void EspHal::confirm_boot() { esp_ota_mark_app_valid_cancel_rollback(); }

}  // namespace pos
