// Everything PocketOS needs from a board. Application code never includes a
// driver or an ESP-IDF header; it talks to this interface.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace pos {

struct HwInfo {
    bool simulated = false;
    std::string chip;            // read from the chip, or "Desktop simulator"
    std::string board;           // board profile name
    bool board_verified = false; // true only after the profile was checked on the physical board
    uint32_t flash_bytes = 0;    // 0 = unknown
    uint32_t psram_bytes = 0;
    std::string display;
    std::string touch;
    std::string audio;           // empty = no audio output
    std::string device_id;       // 32 hex characters, stable for this device
};

struct MemInfo {
    uint32_t heap_free = 0, heap_total = 0, heap_min_free = 0, heap_largest = 0;
    uint32_t psram_free = 0, psram_total = 0;
};

struct Battery {
    bool present = false;
    int percent = -1;
    float volts = 0;
    bool charging_known = false, charging = false;
};

struct WifiNetwork {
    std::string ssid;
    int rssi = -100;
    bool secured = true;
};

enum class WifiState { Off, Idle, Connecting, Connected, Failed };

struct WifiStatus {
    WifiState state = WifiState::Off;
    std::string ssid, ip, gateway, mac, error;
    int rssi = -100;
    int channel = 0;
};

struct StorageInfo {
    bool present = false;
    std::string path;
    uint64_t total = 0, used = 0;
};

class Hal {
public:
    virtual ~Hal() = default;

    virtual HwInfo info() = 0;
    virtual uint32_t ms() = 0;
    virtual void sleep_ms(uint32_t ms) = 0;
    virtual void random(uint8_t *out, size_t len) = 0;
    virtual void spawn(const char *name, size_t stack, int priority, std::function<void()> fn) = 0;
    virtual MemInfo memory() = 0;
    virtual void reboot() = 0;

    // Wall clock. time_valid() is false until NTP or the user has set it.
    virtual bool time_valid() = 0;
    virtual void set_time(int64_t unix_seconds) = 0;
    virtual void set_timezone(const std::string &posix_tz) = 0;

    // Display
    virtual void set_backlight(int percent) = 0;  // 0 turns the panel off
    virtual void set_landscape(bool landscape) = 0;

    // Persistent key/value store (NVS on the device). Values stay below 3900 bytes.
    virtual bool kv_get(const std::string &ns, const std::string &key, std::string &value) = 0;
    virtual bool kv_set(const std::string &ns, const std::string &key, const std::string &value) = 0;
    virtual void kv_erase(const std::string &ns, const std::string &key) = 0;
    virtual void kv_erase_all() = 0;

    // Files. data() is the internal writable partition, sd() the memory card.
    virtual StorageInfo data() = 0;
    virtual StorageInfo sd() = 0;

    // Sound. No-ops when info().audio is empty.
    virtual void tone(int hz, int ms) = 0;
    virtual void set_volume(int percent) = 0;

    virtual Battery battery() = 0;

    // Wi-Fi. All calls return at once; the state is polled through wifi().
    virtual bool wifi_supported() = 0;
    virtual void wifi_enable(bool on) = 0;
    virtual void wifi_scan(std::function<void(std::vector<WifiNetwork>)> done) = 0;  // any thread
    virtual void wifi_connect(const std::string &ssid, const std::string &password) = 0;
    virtual void wifi_disconnect() = 0;
    virtual WifiStatus wifi() = 0;

    // Firmware updates into the inactive slot. Unsupported boards return false from begin.
    virtual bool update_supported() = 0;
    virtual std::string update_slot() = 0;
    virtual void confirm_boot() = 0;  // cancels the automatic rollback after a good start
};

Hal &hal();
void set_hal(Hal *h);

}  // namespace pos
