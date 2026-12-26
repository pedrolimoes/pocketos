#pragma once
#include <mutex>

#include "driver/i2c_master.h"
#include "esp_event.h"
#include "lvgl.h"
#include "pos_hal.h"

namespace pos {

// board_io.cpp: panel, touch, sound, card, battery.
namespace board {
bool init_i2c();
i2c_master_bus_handle_t i2c();
bool init_display();   // creates the LVGL display
bool init_touch();     // creates the LVGL input device; false when the controller does not answer
bool init_audio();
bool init_sd();
bool init_battery();
void backlight(int percent);
void landscape(bool on);
void tone(int hz, int ms);
void volume(int percent);
Battery battery();
StorageInfo sd();
}  // namespace board

class EspHal : public Hal {
public:
    bool begin();  // NVS and storage; call before anything else
    void begin_network();
    bool touch_ok = false, audio_ok = false;

    HwInfo info() override;
    uint32_t ms() override;
    void sleep_ms(uint32_t ms) override;
    void random(uint8_t *out, size_t len) override;
    void spawn(const char *name, size_t stack, int priority, std::function<void()> fn) override;
    MemInfo memory() override;
    void reboot() override;
    bool time_valid() override;
    void set_time(int64_t t) override;
    void set_timezone(const std::string &tz) override;
    void set_backlight(int p) override { board::backlight(p); }
    void set_landscape(bool l) override { board::landscape(l); }
    bool kv_get(const std::string &ns, const std::string &k, std::string &v) override;
    bool kv_set(const std::string &ns, const std::string &k, const std::string &v) override;
    void kv_erase(const std::string &ns, const std::string &k) override;
    void kv_erase_all() override;
    StorageInfo data() override;
    StorageInfo sd() override { return board::sd(); }
    void tone(int hz, int ms) override { board::tone(hz, ms); }
    void set_volume(int p) override { board::volume(p); }
    Battery battery() override { return board::battery(); }
    bool wifi_supported() override { return wifi_ready_; }
    void wifi_enable(bool on) override;
    void wifi_scan(std::function<void(std::vector<WifiNetwork>)> done) override;
    void wifi_connect(const std::string &ssid, const std::string &password) override;
    void wifi_disconnect() override;
    WifiStatus wifi() override;
    bool update_supported() override;
    std::string update_slot() override;
    void confirm_boot() override;

private:
    static void on_wifi(void *self, esp_event_base_t base, int32_t id, void *data);
    void retry();
    std::mutex m_;
    WifiStatus st_;
    std::function<void(std::vector<WifiNetwork>)> scan_done_;
    bool wifi_ready_ = false, on_ = false, want_ = false, storage_ok_ = false;
    int tries_ = 0;
    void *retry_timer_ = nullptr;
};

}  // namespace pos
