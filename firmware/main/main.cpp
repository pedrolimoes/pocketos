// PocketOS on the ESP32-S3. Everything above the HAL is shared with the simulator.
#include "esp_event.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal_esp32.h"
#include "pos/app.h"

using namespace pos;

extern "C" void app_main() {
    static EspHal hw;
    set_hal(&hw);
    hw.begin();
    lv_init();
    lv_tick_set_cb([] { return hal().ms(); });
    if (!board::init_display()) {
        // Nothing can be shown, so say it where a person with a cable will look.
        for (;;) { ESP_LOGE("boot", "display init failed; check the pins in menuconfig > PocketOS board"); vTaskDelay(pdMS_TO_TICKS(5000)); }
    }
    board::init_i2c();
    hw.touch_ok = board::init_touch();
    hw.audio_ok = board::init_audio();
    board::init_sd();
    board::init_battery();
    hw.begin_network();
    os::start();
    esp_task_wdt_add(nullptr);
    for (;;) {
        os::tick();
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(os::asleep() ? 20 : 4));
    }
}
