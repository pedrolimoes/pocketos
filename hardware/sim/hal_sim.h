#pragma once
#include <atomic>
#include <map>
#include <mutex>
#include <string>

#include "pos_hal.h"

namespace pos {

// Desktop stand-in for the board. Networking is real (it uses the host's
// network); battery, Wi-Fi list, memory and flash figures are simulated.
class SimHal : public Hal {
public:
    SimHal(std::string state_dir, bool audio, bool virtual_time);

    HwInfo info() override;
    uint32_t ms() override;
    void sleep_ms(uint32_t ms) override;
    void random(uint8_t *out, size_t len) override;
    void spawn(const char *name, size_t stack, int priority, std::function<void()> fn) override;
    MemInfo memory() override;
    void reboot() override { reboot_requested = true; }
    bool time_valid() override { return true; }
    void set_time(int64_t) override {}
    void set_timezone(const std::string &) override {}
    void set_backlight(int p) override { backlight = p; }
    void set_landscape(bool l) override;
    bool kv_get(const std::string &ns, const std::string &k, std::string &v) override;
    bool kv_set(const std::string &ns, const std::string &k, const std::string &v) override;
    void kv_erase(const std::string &ns, const std::string &k) override;
    void kv_erase_all() override;
    StorageInfo data() override;
    StorageInfo sd() override;
    void tone(int hz, int ms) override;
    void set_volume(int p) override { volume_ = p; }
    Battery battery() override;
    bool wifi_supported() override { return true; }
    void wifi_enable(bool on) override;
    void wifi_scan(std::function<void(std::vector<WifiNetwork>)> done) override;
    void wifi_connect(const std::string &ssid, const std::string &password) override;
    void wifi_disconnect() override;
    WifiStatus wifi() override;
    bool update_supported() override { return false; }
    std::string update_slot() override { return ""; }
    void confirm_boot() override {}

    void advance(uint32_t ms) { virtual_ms_ += ms; }  // virtual time only
    std::atomic<int> backlight{80};
    std::atomic<bool> reboot_requested{false};

private:
    bool save_kv();
    std::string dir_;
    bool virtual_;
    std::atomic<uint32_t> virtual_ms_{0};
    std::mutex m_;
    std::map<std::string, std::string> kv_;
    WifiStatus wifi_;
    uint32_t wifi_since_ = 0;
    unsigned audio_ = 0;
    int volume_ = 50;
};

}  // namespace pos
