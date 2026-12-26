// Peripherals of the board profile chosen in menuconfig. Written from vendor and
// community documentation; nothing here has run on the physical board yet.
#include <algorithm>
#include <atomic>
#include <cmath>

#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "driver/ledc.h"
#include "driver/sdmmc_host.h"
#include "driver/spi_master.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_heap_caps.h"
#include "esp_lcd_ili9341.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "hal_esp32.h"
#include "pos/app.h"
#include "sdkconfig.h"
#include "sdmmc_cmd.h"

namespace pos::board {
static const char *TAG = "board";
#define CHECK(x, ret) do { esp_err_t e_ = (x); if (e_ != ESP_OK) { ESP_LOGE(TAG, "%s: %s", #x, esp_err_to_name(e_)); return ret; } } while (0)

static i2c_master_bus_handle_t s_i2c;
static esp_lcd_panel_handle_t s_panel;
static lv_display_t *s_disp;
static bool s_landscape;

bool init_i2c() {
    i2c_master_bus_config_t c = {};
    c.i2c_port = I2C_NUM_0;
    c.sda_io_num = (gpio_num_t)CONFIG_POS_I2C_SDA;
    c.scl_io_num = (gpio_num_t)CONFIG_POS_I2C_SCL;
    c.clk_source = I2C_CLK_SRC_DEFAULT;
    c.glitch_ignore_cnt = 7;
    c.flags.enable_internal_pullup = true;
    CHECK(i2c_new_master_bus(&c, &s_i2c), false);
    return true;
}
i2c_master_bus_handle_t i2c() { return s_i2c; }

// ---- display ----
#ifdef CONFIG_POS_LCD_MIRROR_X
static constexpr bool kMirrorX = true;
#else
static constexpr bool kMirrorX = false;
#endif
#ifdef CONFIG_POS_LCD_MIRROR_Y
static constexpr bool kMirrorY = true;
#else
static constexpr bool kMirrorY = false;
#endif

static bool flushed(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *) {
    if (s_disp) lv_display_flush_ready(s_disp);
    return false;
}

bool init_display() {
    ledc_timer_config_t t = {};
    t.speed_mode = LEDC_LOW_SPEED_MODE;
    t.duty_resolution = LEDC_TIMER_10_BIT;
    t.timer_num = LEDC_TIMER_0;
    t.freq_hz = 5000;
    t.clk_cfg = LEDC_AUTO_CLK;
    CHECK(ledc_timer_config(&t), false);
    ledc_channel_config_t ch = {};
    ch.gpio_num = CONFIG_POS_LCD_BL;
    ch.speed_mode = LEDC_LOW_SPEED_MODE;
    ch.channel = LEDC_CHANNEL_0;
    ch.timer_sel = LEDC_TIMER_0;
    CHECK(ledc_channel_config(&ch), false);  // stays dark until the first frame

    constexpr int kLines = 40;
    constexpr size_t kBuf = 320 * kLines * 2;
    spi_bus_config_t bus = {};
    bus.sclk_io_num = CONFIG_POS_LCD_SCLK;
    bus.mosi_io_num = CONFIG_POS_LCD_MOSI;
    bus.miso_io_num = CONFIG_POS_LCD_MISO;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = kBuf + 16;
    CHECK(spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO), false);
    esp_lcd_panel_io_spi_config_t io = {};
    io.cs_gpio_num = (gpio_num_t)CONFIG_POS_LCD_CS;
    io.dc_gpio_num = (gpio_num_t)CONFIG_POS_LCD_DC;
    io.pclk_hz = CONFIG_POS_LCD_MHZ * 1000 * 1000;
    io.trans_queue_depth = 4;
    io.on_color_trans_done = flushed;
    io.lcd_cmd_bits = 8;
    io.lcd_param_bits = 8;
    esp_lcd_panel_io_handle_t ioh;
    CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI3_HOST, &io, &ioh), false);
    esp_lcd_panel_dev_config_t p = {};
    p.reset_gpio_num = (gpio_num_t)CONFIG_POS_LCD_RST;
#ifdef CONFIG_POS_LCD_BGR
    p.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR;
#else
    p.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
#endif
    p.bits_per_pixel = 16;
    CHECK(esp_lcd_new_panel_ili9341(ioh, &p, &s_panel), false);
    CHECK(esp_lcd_panel_reset(s_panel), false);
    CHECK(esp_lcd_panel_init(s_panel), false);
#ifdef CONFIG_POS_LCD_INVERT
    CHECK(esp_lcd_panel_invert_color(s_panel, true), false);
#endif
    CHECK(esp_lcd_panel_mirror(s_panel, kMirrorX, kMirrorY), false);
    CHECK(esp_lcd_panel_disp_on_off(s_panel, true), false);

    void *b1 = heap_caps_malloc(kBuf, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL), *b2 = heap_caps_malloc(kBuf, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!b1 || !b2) { ESP_LOGE(TAG, "no memory for the display buffers"); return false; }
    s_disp = lv_display_create(240, 320);
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(s_disp, b1, b2, kBuf, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(s_disp, [](lv_display_t *d, const lv_area_t *a, uint8_t *px) {
        lv_draw_sw_rgb565_swap(px, lv_area_get_size(a));  // the panel wants the high byte first
        if (esp_lcd_panel_draw_bitmap(s_panel, a->x1, a->y1, a->x2 + 1, a->y2 + 1, px) != ESP_OK) lv_display_flush_ready(d);
    });
    return true;
}

void backlight(int percent) {
    percent = std::clamp(percent, 0, 100);
    // Perceived brightness is roughly the square of the duty cycle's inverse.
    uint32_t duty = percent ? std::max(8, percent * percent * 1023 / 10000) : 0;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void landscape(bool on) {
    if (!s_disp || on == s_landscape) return;
    s_landscape = on;
    esp_lcd_panel_swap_xy(s_panel, on);
    esp_lcd_panel_mirror(s_panel, on ? !kMirrorX : kMirrorX, kMirrorY);
    lv_display_set_resolution(s_disp, on ? 320 : 240, on ? 240 : 320);
}

// ---- touch ----
#ifdef CONFIG_POS_TOUCH
static i2c_master_dev_handle_t s_touch;

static void read_touch(lv_indev_t *, lv_indev_data_t *d) {
    static lv_point_t last;
    d->point = last;
    d->state = LV_INDEV_STATE_RELEASED;
    uint8_t reg = 0x02, b[5];
    if (i2c_master_transmit_receive(s_touch, &reg, 1, b, 5, 10) != ESP_OK || (b[0] & 0x0F) == 0 || (b[0] & 0x0F) > 2) return;
    int x = (b[1] & 0x0F) << 8 | b[2], y = (b[3] & 0x0F) << 8 | b[4];
#ifdef CONFIG_POS_TOUCH_SWAP
    std::swap(x, y);
#endif
#ifdef CONFIG_POS_TOUCH_MIRROR_X
    x = 239 - x;
#endif
#ifdef CONFIG_POS_TOUCH_MIRROR_Y
    y = 319 - y;
#endif
    if (s_landscape) { int t = x; x = y; y = 239 - t; }
    last = {std::clamp(x, 0, s_landscape ? 319 : 239), std::clamp(y, 0, s_landscape ? 239 : 319)};
    d->point = last;
    d->state = LV_INDEV_STATE_PRESSED;
    os::user_activity();
}

bool init_touch() {
    if (!s_i2c) return false;
    if (CONFIG_POS_TOUCH_RST >= 0) {
        gpio_num_t r = (gpio_num_t)CONFIG_POS_TOUCH_RST;
        gpio_set_direction(r, GPIO_MODE_OUTPUT);
        gpio_set_level(r, 0);
        vTaskDelay(pdMS_TO_TICKS(10));
        gpio_set_level(r, 1);
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    CHECK(i2c_master_probe(s_i2c, CONFIG_POS_TOUCH_ADDR, 50), false);
    i2c_device_config_t c = {};
    c.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    c.device_address = CONFIG_POS_TOUCH_ADDR;
    c.scl_speed_hz = 400000;
    CHECK(i2c_master_bus_add_device(s_i2c, &c, &s_touch), false);
    uint8_t reg = 0xA3, id = 0;
    if (i2c_master_transmit_receive(s_touch, &reg, 1, &id, 1, 50) == ESP_OK) ESP_LOGI(TAG, "touch controller id 0x%02x", id);
    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, read_touch);
    lv_timer_set_period(lv_indev_get_read_timer(in), 10);
    return true;
}
#else
bool init_touch() { return false; }
#endif

// ---- sound ----
#ifdef CONFIG_POS_AUDIO
struct Tone { int hz, ms; };
static QueueHandle_t s_tones;
static esp_codec_dev_handle_t s_codec;
static std::atomic<int> s_volume{50};
static constexpr int kRate = 22050;

static void tone_task(void *) {
    static int16_t b[512];
    Tone t;
    int volume = -1;
    for (;;) {
        xQueueReceive(s_tones, &t, portMAX_DELAY);
        if (volume != s_volume) { volume = s_volume; esp_codec_dev_set_out_vol(s_codec, volume); }
        int total = kRate * t.ms / 1000;
        for (int i = 0; i < total;) {
            int n = std::min(512, total - i);
            for (int k = 0; k < n; k++) {
                int at = i + k;
                float env = std::min({1.0f, at / 60.0f, (total - at) / 200.0f});  // no clicks
                b[k] = (int16_t)(sinf(2 * (float)M_PI * t.hz * at / kRate) * 9000 * env);
            }
            esp_codec_dev_write(s_codec, b, n * 2);
            i += n;
        }
    }
}

bool init_audio() {
    if (!s_i2c || i2c_master_probe(s_i2c, ES8311_CODEC_DEFAULT_ADDR >> 1, 50) != ESP_OK) { ESP_LOGW(TAG, "ES8311 not found, sound is off"); return false; }
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.auto_clear = true;
    i2s_chan_handle_t tx;
    CHECK(i2s_new_channel(&cc, &tx, nullptr), false);
    i2s_std_config_t sc = {};
    sc.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kRate);
    sc.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
    sc.gpio_cfg.mclk = (gpio_num_t)CONFIG_POS_I2S_MCLK;
    sc.gpio_cfg.bclk = (gpio_num_t)CONFIG_POS_I2S_BCLK;
    sc.gpio_cfg.ws = (gpio_num_t)CONFIG_POS_I2S_WS;
    sc.gpio_cfg.dout = (gpio_num_t)CONFIG_POS_I2S_DOUT;
    sc.gpio_cfg.din = GPIO_NUM_NC;
    CHECK(i2s_channel_init_std_mode(tx, &sc), false);
    audio_codec_i2s_cfg_t dc = {};
    dc.port = I2S_NUM_0;
    dc.tx_handle = tx;
    audio_codec_i2c_cfg_t ic = {};
    ic.port = I2C_NUM_0;
    ic.addr = ES8311_CODEC_DEFAULT_ADDR;
    ic.bus_handle = s_i2c;
    es8311_codec_cfg_t es = {};
    es.ctrl_if = audio_codec_new_i2c_ctrl(&ic);
    es.gpio_if = audio_codec_new_gpio();
    es.codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC;
    es.pa_pin = CONFIG_POS_AMP_EN;
#ifdef CONFIG_POS_AMP_ACTIVE_LOW
    es.pa_reverted = true;
#endif
    es.use_mclk = true;
    es.hw_gain.pa_voltage = 5.0f;
    es.hw_gain.codec_dac_voltage = 3.3f;
    esp_codec_dev_cfg_t dev = {};
    dev.dev_type = ESP_CODEC_DEV_TYPE_OUT;
    dev.codec_if = es8311_codec_new(&es);
    dev.data_if = audio_codec_new_i2s_data(&dc);
    s_codec = dev.codec_if && dev.data_if ? esp_codec_dev_new(&dev) : nullptr;
    esp_codec_dev_sample_info_t fs = {};
    fs.sample_rate = kRate;
    fs.channel = 1;
    fs.bits_per_sample = 16;
    if (!s_codec || esp_codec_dev_open(s_codec, &fs) != ESP_CODEC_DEV_OK) { ESP_LOGE(TAG, "sound could not start"); return false; }
    s_tones = xQueueCreate(8, sizeof(Tone));
    return s_tones && xTaskCreate(tone_task, "tone", 4096, nullptr, 3, nullptr) == pdPASS;
}
void tone(int hz, int ms) { Tone t{hz, std::min(ms, 2000)}; if (s_tones) xQueueSend(s_tones, &t, 0); }
void volume(int p) { s_volume = std::clamp(p, 0, 100); }
#else
bool init_audio() { return false; }
void tone(int, int) {}
void volume(int) {}
#endif

// ---- memory card ----
#ifdef CONFIG_POS_SD
static bool s_sd;
bool init_sd() {
    sdmmc_host_t h = SDMMC_HOST_DEFAULT();
    h.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
    sdmmc_slot_config_t s = SDMMC_SLOT_CONFIG_DEFAULT();
    s.width = CONFIG_POS_SD_D1 >= 0 ? 4 : 1;
    s.clk = (gpio_num_t)CONFIG_POS_SD_CLK;
    s.cmd = (gpio_num_t)CONFIG_POS_SD_CMD;
    s.d0 = (gpio_num_t)CONFIG_POS_SD_D0;
    s.d1 = (gpio_num_t)CONFIG_POS_SD_D1;
    s.d2 = (gpio_num_t)CONFIG_POS_SD_D2;
    s.d3 = (gpio_num_t)CONFIG_POS_SD_D3;
    s.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    esp_vfs_fat_sdmmc_mount_config_t m = {};
    m.max_files = 4;
    sdmmc_card_t *card;
    esp_err_t e = esp_vfs_fat_sdmmc_mount("/sd", &h, &s, &m, &card);  // never formats the card
    s_sd = e == ESP_OK;
    if (!s_sd) ESP_LOGI(TAG, "no memory card (%s)", esp_err_to_name(e));
    return s_sd;
}
StorageInfo sd() {
    StorageInfo i;
    uint64_t total = 0, free = 0;
    i.path = "/sd";
    i.present = s_sd && esp_vfs_fat_info("/sd", &total, &free) == ESP_OK;
    i.total = total;
    i.used = total - free;
    return i;
}
#else
bool init_sd() { return false; }
StorageInfo sd() { return {}; }
#endif

// ---- battery ----
#ifdef CONFIG_POS_BATTERY
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static constexpr adc_channel_t kCh = (adc_channel_t)(CONFIG_POS_BATTERY_GPIO - 1);  // ADC1 on the S3: GPIO1..10 = channel 0..9

bool init_battery() {
    adc_oneshot_unit_init_cfg_t u = {};
    u.unit_id = ADC_UNIT_1;
    CHECK(adc_oneshot_new_unit(&u, &s_adc), false);
    adc_oneshot_chan_cfg_t c = {};
    c.atten = ADC_ATTEN_DB_12;
    c.bitwidth = ADC_BITWIDTH_DEFAULT;
    CHECK(adc_oneshot_config_channel(s_adc, kCh, &c), false);
    adc_cali_curve_fitting_config_t k = {};
    k.unit_id = ADC_UNIT_1;
    k.chan = kCh;
    k.atten = ADC_ATTEN_DB_12;
    k.bitwidth = ADC_BITWIDTH_DEFAULT;
    CHECK(adc_cali_create_scheme_curve_fitting(&k, &s_cali), false);
    return true;
}
Battery battery() {
    Battery b;
    if (!s_adc || !s_cali) return b;
    int sum = 0, n = 0;
    for (int i = 0; i < 8; i++) { int raw, mv; if (adc_oneshot_read(s_adc, kCh, &raw) == ESP_OK && adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) { sum += mv; n++; } }
    if (!n) return b;
    b.volts = sum / (float)n * CONFIG_POS_BATTERY_DIVIDER_X100 / 100000.0f;
    if (b.volts < 2.8f || b.volts > 4.6f) return b;  // no cell connected, or a wrong pin
    b.present = true;
    static const float curve[][2] = {{3.30f, 0}, {3.61f, 10}, {3.69f, 20}, {3.75f, 35}, {3.82f, 50}, {3.92f, 65}, {4.02f, 80}, {4.11f, 92}, {4.18f, 100}};
    b.percent = b.volts >= 4.18f ? 100 : 0;
    for (int i = 1; i < 9; i++)
        if (b.volts >= curve[i - 1][0] && b.volts < curve[i][0])
            b.percent = (int)(curve[i - 1][1] + (b.volts - curve[i - 1][0]) / (curve[i][0] - curve[i - 1][0]) * (curve[i][1] - curve[i - 1][1]));
    return b;  // the charger's status pin is not wired to the chip, so charging stays unknown
}
#else
bool init_battery() { return false; }
Battery battery() { return {}; }
#endif

}  // namespace pos::board
