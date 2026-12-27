# PocketOS

A pocket controller for your computers and coding agents. It runs on an ESP32-S3
with a 2.8 inch touch display, and in a native simulator on your desktop.

**State:** version 0.1, developed in the simulator. No physical board has been
tested yet. [PROGRESS.md](PROGRESS.md) lists what was verified and how.

![Ten simulator screens at 240 × 320](docs/screenshots/overview.png)

Real simulator output. The metrics and the Codex run come from a real computer.

| Part | What it does |
|---|---|
| Agent Hub | Send prompts to Claude Code and Codex in approved folders, follow the output, answer permission requests |
| PC Connect | Launch apps, volume, touchpad, keyboard, windows, macros, power with confirmation |
| System Monitor | Live CPU, GPU, memory, temperature, disk and network of the connected computer |
| Media, Assistant, Files | Playback control, chat through your own agent CLI, read-only file browser |
| On the device | Six games, clock, calendar, notes, calculator, flashlight, Wi-Fi tools |

## Try it without hardware

Needs Python 3.12 and a C++ compiler. On Windows: Visual Studio with "Desktop
development with C++". On macOS: `xcode-select --install`.

```powershell
git clone https://github.com/pedrolimoes/pocketos.git
```

```powershell
cd pocketos
```

```powershell
python -m venv .venv
```

```powershell
.venv/Scripts/python -m pip install cmake ninja -e "./companion[test]"
```

```powershell
.venv/Scripts/python scripts/build_sim.py
```

```powershell
build/sim/pocketos-sim.exe
```

On macOS the programs are in `.venv/bin` instead of `.venv/Scripts`, and the
simulator is `build/sim/pocketos-sim`. It has not been built on a Mac yet.

The mouse is your finger. Swipe up to unlock.

## Connect it to your computer

You can install it as an app on [Windows](docs/SETUP_WINDOWS.md), or build one for the [Mac](docs/SETUP_MAC.md)
(not tried on a real Mac yet). From source: start the companion, then allow a folder for agents:

```powershell
.venv/Scripts/pocketos-companion run
```

```powershell
.venv/Scripts/pocketos-companion projects add C:\path\to\project
```

```powershell
.venv/Scripts/pocketos-companion pair
```

In PocketOS open **Devices**, choose the computer (address `127.0.0.1` for the
simulator), and compare the six digits on both sides. More:
[companion/README.md](companion/README.md).

## Build the firmware

Needs ESP-IDF 5.5. This compiles and does not touch any device:

```powershell
.venv/Scripts/python scripts/build_firmware.py
```

Read [docs/HARDWARE_BRINGUP.md](docs/HARDWARE_BRINGUP.md) before flashing: the
pin table is from public documents and unverified.

## Folders

| Folder | Contents |
|---|---|
| `core/` | Services: events, settings, storage, link client |
| `ui/` | Widgets, home screen, lock screen, keyboard, dialogs |
| `apps/` | All apps |
| `hardware/` | Hardware interface and its simulator version |
| `firmware/` | ESP-IDF project and the ESP32-S3 version of that interface |
| `simulator/` | Desktop window, screenshots, scripted input |
| `companion/` | Service for Windows and macOS |
| `packaging/` | Windows app and installer, Mac app and disk image |
| `protocol/` | Protocol description and shared test vectors |
| `sdk/` | Example app and decks |
| `tests/` | Unit, companion, UI script and end-to-end tests |

## Documentation

[Architecture](docs/ARCHITECTURE.md) · [Hardware](docs/HARDWARE.md) ·
[Security](docs/SECURITY.md) · [SDK](docs/SDK.md) ·
[Troubleshooting](docs/TROUBLESHOOTING.md) · [Protocol](protocol/PROTOCOL.md)

## License

Free for personal, educational and other noncommercial use: you may use, change and share it under
the [PolyForm Noncommercial License 1.0.0](LICENSE.md). Selling it or using it commercially is not
allowed. Third-party parts keep their own licenses, see [THIRD_PARTY.md](THIRD_PARTY.md).

Claude Code and Codex are products of Anthropic and OpenAI. PocketOS is not
affiliated with either; it runs the CLIs you installed, with your own sign-in.
