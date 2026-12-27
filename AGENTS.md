# Guide for coding agents

PocketOS: C++17 + LVGL 9.5 core shared by a desktop simulator and ESP32-S3
firmware, plus a Python companion service. Read [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) first.

## Commands

| Task | Command |
|---|---|
| Build simulator and unit tests | `python scripts/build_sim.py` |
| Unit tests | `build/sim/tests/core/pocketos-tests` |
| UI scripts | `python tests/ui/run.py` |
| Companion tests | `python -m pytest tests/companion` |
| Windows app and installer | `python scripts/build_windows_app.py`, then `tests/e2e/windows_app.py` and `windows_installer.py` |
| Mac app and disk image (on a Mac) | `sh packaging/macos/build.sh` |
| Firmware (compile only) | `python scripts/build_firmware.py` |

Use the Python in `.venv`.

The tests in `tests/companion/test_simulator.py` are independent and slow: start
one `pytest FILE::TEST` process for each at the same time.

## Rules

- Never flash a board or run `esptool` writes unless the user asks for it now.
- Never show invented data. A value the source cannot supply is "Not available".
- Never add a remote shell, or a method that takes a command line or absolute path.
- Never weaken an agent's permission system. Approvals show the complete request.
- Do not mark something as verified in PROGRESS.md without naming the run that proves it.
- All widget and app state belongs to the UI thread; other threads use `ui_post`.
- Callbacks that can outlive a screen are wrapped with `screen->guard(...)`.
- No exceptions or RTTI in `core`, `ui`, `apps`, `firmware`.
- Text from the network or a file passes through `clean_text`.
- Touch targets are at least 36 px. Check changes at 240 × 320 with a screenshot.
- `protocol/PROTOCOL.md`, `core/src/net/link.cpp` and the companion change together.
  Regenerate vectors with `python protocol/vectors/generate.py`.
- Tests must not move the mouse, type, change volume or capture the user's desktop.

## Simulator scripting

`pocketos-sim --headless --fast --state DIR --script FILE --shots DIR`. Commands:
`open`, `tap_text`, `type`, `expect`, `expect_not`, `wait_text`, `drag`, `shot`,
`dump`, `stats`. See `simulator/main.cpp`.
