# Simulator

The same `core`, `ui` and `apps` code as the firmware, drawn in a desktop window
at exactly 240 × 320 and enlarged without changing the layout.

```powershell
build/sim/pocketos-sim.exe --scale 2
```

Mouse = finger. Keyboard types into an open text field, Esc = back, Home = home
screen. State is kept in `simulator/state` (or `--state DIR`); delete that folder
for a factory-new device. Its `sdcard` folder is the memory card.

`SIM` in the status bar marks that battery, Wi-Fi and device memory are simulated.
The connection to the companion is real, and so is everything it controls.

## Scripts

`--headless --fast --script FILE` runs without a window, faster than real time.
Do not use `--fast` together with a companion: network answers take real time.

| Command | Effect |
|---|---|
| `open ID`, `close ID`, `back`, `home` | Navigation |
| `tap X Y`, `hold X Y MS`, `drag X1 Y1 X2 Y2 MS` | Touch |
| `tap_text T`, `scroll_to T` | Find a visible text |
| `type T` | Type into the open field |
| `wait MS`, `wait_text MS T` | Wait |
| `expect T`, `expect_not T`, `expect_app ID`, `expect_setting K V` | Checks; a failure ends with exit code 1 |
| `set K V`, `apply` | Change a setting |
| `shot NAME` | PNG into the `--shots` folder |
| `dump`, `hit X Y`, `stats` | Debugging |

Python driver for longer tests: `tests/e2e/sim.py`.
