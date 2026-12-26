# When the board arrives

Work through this list in order. Nothing in the repository flashes a board by
itself; every flash command below is one you type.

## 1. Identify it (before connecting anything)

1. Photograph both sides. Read the text on the metal module (expected
   `ESP32-S3-WROOM-1`, suffix `N16R8`) and on the board (expected `ES3C28P`).
2. Compare the connectors with the LCD wiki pictures linked in [HARDWARE.md](HARDWARE.md).
3. A different name means a different pin table. Stop and find that board's
   schematic first. Wrong pins on the backlight or amplifier can overheat parts.

## 2. Ask the chip (reads only)

Open the ESP-IDF terminal and replace `COM5` with the port that appeared.

```powershell
esptool.py --port COM5 flash_id
```

Expected: `ESP32-S3`, `Embedded PSRAM 8MB`, flash size `16MB`. With 8 MB flash
the partition table must shrink; with quad PSRAM change
`CONFIG_SPIRAM_MODE_OCT` to `CONFIG_SPIRAM_MODE_QUAD`.

## 3. Keep the factory firmware

It is the only known-good program for this board.

```powershell
esptool.py --port COM5 read_flash 0 0x1000000 factory-backup.bin
```

## 4. Flash PocketOS

```powershell
python scripts/build_firmware.py -p COM5 flash monitor
```

If the board does not enter download mode: hold BOOT, tap RESET, release BOOT.

## 5. Check each part

| Check | If it is wrong, change in "PocketOS board" |
|---|---|
| Backlight turns on | `POS_LCD_BL` |
| Picture appears | LCD pins, then lower `POS_LCD_MHZ` to 20 |
| Orange is orange, not blue | `POS_LCD_BGR` |
| Background is black, not white | `POS_LCD_INVERT` |
| Text is not mirrored | `POS_LCD_MIRROR_X`, `POS_LCD_MIRROR_Y` |
| Tapping an icon opens that icon | `POS_TOUCH_SWAP`, `POS_TOUCH_MIRROR_X/Y` |
| Tap sound is audible, silent when idle | `POS_AMP_ACTIVE_LOW` (sources disagree) |
| Settings > Storage shows the memory card | SD pins |
| Battery voltage matches a multimeter | `POS_BATTERY_DIVIDER_X100` |

Change settings with `python scripts/build_firmware.py menuconfig`, rebuild and
flash again. They are stored in `build/firmware/sdkconfig`, which a clean build
deletes: once a value is confirmed, copy its `CONFIG_POS_…` line into
`firmware/sdkconfig.defaults`.

## 6. Measure

Write the results into [PROGRESS.md](../PROGRESS.md); until then no number is claimed.

- Free internal RAM and PSRAM: System info, after opening and closing every app.
- Time from reset to home screen.
- Frame rate while scrolling Settings.
- An hour connected to the companion without a restart.
- Wi-Fi off and on during an agent run: the run must reappear complete.

When all rows pass, set `POS_BOARD_VERIFIED=y`. System info then stops showing
"Board profile not verified".

## Back to the factory firmware

```powershell
esptool.py --port COM5 write_flash 0 factory-backup.bin
```
