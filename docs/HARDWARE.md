# Hardware

**Status: no board has been connected to this project yet.** Everything on this
page comes from public documents. The firmware compiles against it; nothing here
is physically verified.

## The board that was ordered

Hosyond ESP32-S3 with a 2.8 inch IPS 240×320 capacitive touch display. The
seller's listing does not name the module in a way that can be checked, so the
exact board is **unconfirmed**.

The best match is the **LCDWIKI ES3C28P**: same chip, panel size, resolution and
touch type. One community repository (Leshoraa) uses that board description for a
Hosyond unit. That is a single, unofficial source. The sibling ES3N28P is the
same board *without* touch.

If the board turns out to be another one, only the menu "PocketOS board" in
`python scripts/build_firmware.py menuconfig` changes; see [HARDWARE_BRINGUP.md](HARDWARE_BRINGUP.md).

## ES3C28P as documented

| Part | Documented value | Confidence |
|---|---|---|
| Module | ESP32-S3 N16R8: 16 MB flash, 8 MB octal PSRAM | LCD wiki |
| Display | ILI9341V, SPI. CS 10, DC 46, SCK 12, MOSI 11, MISO 13, reset shared with EN | LCD wiki and ngttai BSP agree |
| Display mode | BGR, inversion on, mirrored X, 40 MHz | ngttai BSP |
| Backlight | GPIO 45, active high | both |
| Touch | FT6336G, I2C 0x38. SDA 16, SCL 15, RST 18, INT 17 | both |
| Audio codec | ES8311. MCLK 4, BCLK 5, LRCK 7, DOUT 8, DIN 6 | wiki and BSP header; the BSP README swaps two pins |
| Amplifier | FM8002E, enable GPIO 1, active **low** per wiki | **conflict**: the BSP treats it as active high |
| microSD | SDIO: CLK 38, CMD 40, D0 39, D1 41, D2 48, D3 47 | both |
| Battery | ADC GPIO 9 behind a 2:1 divider; charger TP4054 | BSP header only |
| RGB LED | WS2812B on GPIO 42 | LCD wiki; not used by PocketOS |
| UART0 | TX 43 / RX 44 | **conflict**: another README swaps them |
| Native USB | claimed by one repository | unverified |
| Free GPIO | 2, 3, 14, 21 | LCD wiki |

Not known: battery capacity, whether charging can be detected in software,
display tearing pin, real current draw, real Wi-Fi range.

The device can report battery *voltage* only. The percentage is an estimate from
a typical lithium discharge curve, and charging state is reported as unknown.

## Bluetooth

The ESP32-S3 has Bluetooth LE and no Bluetooth Classic, so it cannot be a
speaker or headset. PocketOS 0.1 does not use Bluetooth: the link to the
computer is Wi-Fi. Settings says so instead of showing a switch that does nothing.

## Sources

- https://www.lcdwiki.com/2.8inch_ESP32-S3_Display
- https://github.com/ngttai/esp32_s3_es3c28p
- https://github.com/Leshoraa/2.8_ESP32-S3Display
- https://lcdwizard.com/boards/lcdwiki-es3c28p
- https://github.com/justcallmekoko/ESP32Marauder/issues/1705
- https://components.espressif.com/components/espressif/esp_lvgl_port
