# Progress

Last update: 2026-12-25. Version 0.1.0, not released.

**Phase:** 0 to 6 done, 7 done except where noted below, 8 (physical board) waiting
for the hardware, 9 (release) not started.

## Status by area

| Area | Implemented | Simulator | Real companion | Compiled for ESP32-S3 | Physical board |
|---|---|---|---|---|---|
| Core services, home, lock, settings, keyboard | yes | tested | n/a | @FW@ | no |
| Link: pinned TLS, pairing, reconnect | yes | tested | tested | @FW@ | no |
| Agent Hub with Codex | yes | tested | **tested with real Codex** | @FW@ | no |
| Agent Hub with Claude Code | yes | tested with a fake agent | **blocked: CLI signed out** | @FW@ | no |
| Assistant | yes | tested | tested, one real answer through Codex | @FW@ | no |
| System Monitor | yes | tested | tested with real metrics | @FW@ | no |
| Volume, window list, screen preview, files | yes | tested | tested | @FW@ | no |
| Touchpad, keyboard, macros, clipboard, media | yes | tested | tested against a fake desktop only from the device | @FW@ | no |
| Power | yes | tested | dry run only; never executed for real | @FW@ | no |
| Wake-on-LAN | yes | not tested | not tested | @FW@ | no |
| Games, clock, calendar, notes, calculator, flashlight | yes | tested | n/a | @FW@ | no |
| Decks and SDK example | yes | tested | deck tested against a fake desktop | @FW@ | no |
| Companion on Windows | yes | n/a | tested | n/a | n/a |
| Companion on macOS | yes | n/a | **never run on a Mac** | n/a | n/a |
| LAN access and discovery | yes | n/a | **not tested across two machines** | @FW@ | no |
| Firmware update | two slots with rollback | n/a | no download or signing yet | @FW@ | no |

"Fake desktop" means the real service over real TLS, with the last step (moving
the mouse, typing) replaced by a recorder, so tests do not disturb the computer.

## Build and test results (Windows 11)

| Check | Result |
|---|---|
| Simulator build, MSVC | pass |
| Core unit tests | 130 checks, 0 failed |
| UI scripts (`tests/ui/run.py`) | 3 of 3 pass |
| Companion tests | 252 passed, 2 skipped |
| Simulator against companion | 4 of 4 pass |
| Claude CLI against a scripted local model | 3 of 3 pass |
| Leak check, 45 rounds of opening 18 apps | 71 bytes per opened app after warm-up |
| Firmware compile, ESP-IDF 5.5.7 | @FWRESULT@ |

Skipped: the live desktop tests (they move the pointer) and one file-link test
that needs a Windows permission.

## Known bugs and limits

- Codex is used through `codex app-server`, which OpenAI calls experimental. A
  Codex update can break it.
- CPU temperature is not available on Windows without administrator rights.
- The companion cannot control windows that run as administrator.
- On macOS, media control covers Music and Spotify only; there is no tray icon.
- A running timer, stopwatch or snooze is lost when the device restarts.
- The first agent check can take more than 10 s on a very busy computer.
- Bluetooth is not used. Remote desktop streaming does not exist; "Screen" is a still picture.
- Calendar day cells are 34 px wide in portrait.
- The fix for requests queued during a lost connection has no test of its own.

## Security concerns

See [docs/SECURITY.md](docs/SECURITY.md). Open: flash encryption and signed
updates are decisions for after the board is verified; no independent review.

## Hardware uncertainties

The exact board is unconfirmed, and public sources disagree about the amplifier
polarity and UART pins. Details: [docs/HARDWARE.md](docs/HARDWARE.md). What to do
on arrival: [docs/HARDWARE_BRINGUP.md](docs/HARDWARE_BRINGUP.md).

## Decisions

Listed with reasons in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Next steps

1. Sign in with `claude auth login` and send a first real prompt to Claude Code.
2. Run the companion on the MacBook and pair the simulator with it.
3. Turn on LAN access and test discovery between the two computers.
4. When the board arrives: follow the bring-up list, then measure memory, frame
   rate and stability.
5. Then: signed updates over the air, flash encryption, installers.
