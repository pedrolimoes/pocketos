# Progress

Last update: 2026-12-28. Version 0.1.0, an early version.

**Phase:** 0 to 7 done, with parts still to be tried on a real Mac; 8 (physical board) waiting for
the hardware; 9 (release) started: the source and unsigned downloads for Windows and Mac are public.

## Status by area

| Area | Implemented | Simulator | Real companion | Compiled for ESP32-S3 | Physical board |
|---|---|---|---|---|---|
| Core services, home, lock, settings, keyboard | yes | tested | n/a | yes | no |
| Start screen and first-time setup | yes | tested (`tests/ui/setup.txt`), portrait and landscape | n/a | yes | no |
| Link: pinned TLS, pairing, reconnect | yes | tested | tested | yes | no |
| Background: built in, colors, picture from the computer | yes | tested | tested with the packaged Windows app from a test client, and by the user with the installed app and the simulator | yes | no |
| Agent Hub with Codex | yes | tested | **tested with real Codex** | yes | no |
| Agent Hub with Claude Code | yes | tested | **tested with real Claude Code** | yes | no |
| Assistant | yes | tested | tested, one real answer through Codex | yes | no |
| System Monitor | yes | tested | tested with real metrics | yes | no |
| Volume, window list, screen preview, files | yes | tested | tested on Windows; screen preview also confirmed by the user on a MacBook | yes | no |
| Touchpad, keyboard, macros, clipboard, media | yes | tested | touchpad and keyboard confirmed by the user from the simulator on a MacBook; the rest from the device against a fake desktop only | yes | no |
| Power | yes | tested | dry run only; never executed for real | yes | no |
| Wake-on-LAN | yes | not tested | not tested | yes | no |
| Games, clock, calendar, notes, calculator, flashlight | yes | tested | n/a | yes | no |
| Decks and SDK example | yes | tested | deck tested against a fake desktop | yes | no |
| Companion on Windows | yes | n/a | tested | n/a | n/a |
| Windows app and installer | yes | n/a | tested on one PC, also installed normally, and on GitHub's Windows | n/a | n/a |
| Companion on macOS | yes | n/a | automated tests on GitHub's Mac; the user confirmed mouse, keyboard and screen preview on a MacBook; **other functions not confirmed** | n/a | n/a |
| Mac app, menu bar icon, start at sign-in, disk image | yes | n/a | built and run hidden on GitHub's Mac; the public download was tried by the user on a MacBook | n/a | n/a |
| LAN access and discovery | yes | n/a | simulator on Windows paired with the Mac app over Wi-Fi by typed address; the search now finds that Mac too (pairing from a search result not tried) | yes | no |
| Firmware update | two slots with rollback | n/a | no download or signing yet | yes | no |

Real Claude Code run, 2026-12-27: CLI 2.1.261 on Windows with a signed-in account and
the Haiku model, from the simulator through the real service. An edit allowed on the
device changed the file; a denied command and a denied edit changed nothing; a
follow-up remembered its session; Stop ended a running task; sessions and usage opened.

"Compiled" means built and linked, never run on a chip.

"Fake desktop" means the real service over real TLS, with the last step (moving
the mouse, typing) replaced by a recorder, so tests do not disturb the computer.

## Build and test results (Windows 11)

| Check | Result |
|---|---|
| Simulator build, Windows, MSVC | pass |
| Simulator build, unit tests and UI scripts, macOS | pass on GitHub's Mac, [run 52184053380](https://github.com/pedrolimoes/pocketos/actions/runs/52184053380) |
| CI on Windows | pass, [run 52185140951](https://github.com/pedrolimoes/pocketos/actions/runs/52185140951) |
| Companion tests, macOS | pass on GitHub's Mac, [run 52190828073](https://github.com/pedrolimoes/pocketos/actions/runs/52190828073) |
| Mac app, build and check on GitHub's Mac | builds, all 17 checks pass, [run 52191927774](https://github.com/pedrolimoes/pocketos/actions/runs/52191927774) |
| Core unit tests | 130 checks, 0 failed |
| UI scripts (`tests/ui/run.py`) | 6 of 6 pass |
| Companion tests, Windows | 269 passed, 3 skipped |
| Simulator against companion | 6 of 6 pass, and 1 test of the script runner |
| Claude CLI against a scripted local model | 3 of 3 pass |
| Memory after about 190 changes of the background | unchanged after the first round |
| Leak check, 45 rounds of opening 18 apps | 71 bytes per opened app after warm-up |
| Windows app and installer checks | pass, 83 MB installed, 38 MB setup file |
| Firmware compile, ESP-IDF 5.5.7 | pass: 2,668,720 bytes, 51 % of the 5 MB slot; 139 KB of internal RAM used statically |

Skipped: the live desktop tests (they move the pointer), one file-link test that needs a
Windows permission, and the test of the Mac app's single window, which needs a Mac.

Windows app, checked on 2026-12-27 with `tests/e2e/windows_app.py --prompt` and
`tests/e2e/windows_installer.py`: hidden start, keyring, pairing, metrics, volume, windows,
media state, one real Haiku prompt, quit; install, upgrade and uninstall while it runs.
Normal installation, 2026-12-27: installed by the user on Windows 11 and reported working.
Its files, Start menu entry, running service and log were then checked: local network
access was turned on and pairing opened. Later that day the user
paired the simulator with it; `pocketos-companion devices` showed it connected.

Not tried in the packaged app: mouse and keyboard, clipboard, screen preview and power.
`windows_installer.py` cannot
run on this PC any more, because the app is now really installed here. The user ran that setup file over the normal installation on 2026-12-27. Afterwards
the service ran the new version, local network access was still on, and the paired simulator
connected again without pairing.
Background picture, same day: the user chose a picture in the installed companion, got it on
the simulator and reported that it works. The companion's log shows the picture being chosen.
The transfer itself is not logged. The user then removed the picture again.
Public installer, 2026-12-27: version 0.1.0 was built from its tag on GitHub's Windows and passed
`windows_app.py` and `windows_installer.py` there (install, upgrade, uninstall), [run 52196153246](https://github.com/pedrolimoes/pocketos/actions/runs/52196153246).
It was then downloaded from the release page; its checksum is the published one.
**Not verified:** start at a real sign-in, uninstalling the normal installation, a PC that
never had Python, the firewall question, and Windows 10.

Mac app, 2026-12-27: written on Windows, then built and started hidden on GitHub's Mac
([run 52191927774](https://github.com/pedrolimoes/pocketos/actions/runs/52191927774)). Passed there: signature, Keychain, one window, menu bar icon without
a window, pairing, metrics, processes, device background, a clean environment for started apps,
and quitting. **Not verified:** the look, the permission questions, mouse and keyboard,
start at a real sign-in, installing from the disk image, and agents (neither was installed there).
Public Mac download, 2026-12-28: version 0.1.0 for Apple silicon was built from its tag with
`packaging/macos/build.sh`. The app, copied out of the disk image, passed the same checks, and every file
in it was built for macOS 12 or older, [run 52198091881](https://github.com/pedrolimoes/pocketos/actions/runs/52198091881).
The user then tried the public download on their own MacBook and reported that it works. They did not
list what they tried, so the points under "Not verified" above stay open until each one is confirmed.

Two computers, 2026-12-27: the user paired the simulator on the Windows PC with the Mac app over Wi-Fi.
The simulator logged the connection and held an encrypted link to the Mac on port 47811. The Mac also
answered a search sent over the Wi-Fi adapter. The simulator's own search missed it, because Windows sent
it through a virtual network adapter. The user then tried it and reported "laggy but it works", without
naming the functions. The delay was the Wi-Fi: 17 to 20% of pings from the PC to the router and to the Mac
were lost, with averages of 255 to 273 ms. Without Wi-Fi, against the test service on the same PC, 378
touchpad movements went out every 22 ms (median, 35 ms at most) and the first one arrived after 36 to 74 ms.
Asked on 2026-12-28, the user confirmed that mouse, keyboard and screen preview all worked on the MacBook in
that try. This is the user's report; no automated run covers these three on a real Mac desktop.

Search, 2026-12-28: the simulator now asks on every network of its computer, three times in 2.5 seconds.
On the same PC, with five virtual adapters, 12 of 12 searches listed the Mac, and it showed on the
"Add computer" page. `test_search_uses_the_network_with_the_internet` failed before the change and
passes after it. The board has one network adapter, so there only the repeating is new; not tried on a board.

New address, 2026-12-28: a device that cannot reach its paired computer searches for it, checks the pinned
certificate and stores the new address. `test_finds_the_computer_at_its_new_address` covers a dead old address,
an old address now used by a stranger, and a stranger that answers the search: strangers received nothing.
With the real Mac, a hidden simulator that had been given a wrong address for it connected in 3 of 3 tries,
after 3 to 20 seconds. The router giving the Mac another address was not tried; neither was a board.

`packaging/macos/build.sh` builds it and runs `tests/e2e/mac_app.py` on a Mac.

## Known bugs and limits

- Codex is used through `codex app-server`, which OpenAI calls experimental. A
  Codex update can break it.
- Claude Code reads a lot per step: 37,000 tokens for a one-line answer and about 100,000
  for a one-line edit in the real run, cached ones included. The cause was not measured;
  the user's own plugins and connectors are loaded too.
- Claude Code does not report the tokens of a stopped task, so none are shown.
- CPU temperature is not available on Windows without administrator rights.
- The companion cannot control windows that run as administrator.
- On macOS, media control covers Music and Spotify only. Permissions have to be given again
  after every new build, because the app has no Apple signature.
- A running timer, stopwatch or snooze is lost when the device restarts.
- The first agent check can take more than 10 s on a very busy computer.
- Bluetooth is not used. Remote desktop streaming does not exist; "Screen" is a still picture.
- Calendar day cells are 34 px wide in portrait.
- The fix for requests queued during a lost connection has no test of its own.

## Not built yet

- Showing the computer's own notifications on the device. Only agent events are sent.
- OBS through its own interface. The sample deck only presses hotkeys.
- Remote desktop streaming, Bluetooth and signed releases.
- Downloading firmware or app packages over the network. Decks are copied to the SD card.

## Security concerns

See [docs/SECURITY.md](docs/SECURITY.md). Open: flash encryption and signed
updates are decisions for after the board is verified; no independent review.

Fixed on 2026-12-25 after a review: a settings reset in Recovery removed the PIN
while the pairings stayed, and a Codex run made Codex mark the project folder as
trusted. Both now have a regression test.

Fixed on 2026-12-27: a tap was lost when a screen rebuilt itself under the finger
(`test_a_rebuild_waits_for_the_finger`).

Fixed on 2026-12-27: forgetting a paired computer crashed the device software every time. Its page
was freed but still redrew itself (`test_forget_the_computer`).

## Hardware uncertainties

The exact board is unconfirmed, and public sources disagree about the amplifier
polarity and UART pins. Details: [docs/HARDWARE.md](docs/HARDWARE.md). What to do
on arrival: [docs/HARDWARE_BRINGUP.md](docs/HARDWARE_BRINGUP.md).

## Decisions

Listed with reasons in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Next steps

1. On the MacBook, confirm the open points one by one (start at sign-in, agents, volume, media,
   files) with the paired simulator.
2. When the board arrives: follow the bring-up list, then measure memory, frame
   rate and stability.
3. Then: signed updates over the air, flash encryption, signing.
