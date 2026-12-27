# Troubleshooting

| Problem | Cause and fix |
|---|---|
| The device does not find the computer | Turn on LAN access: `pocketos-companion lan on`, restart it, and allow Python (or PocketOS Companion, if installed) through the Windows firewall for *private* networks. Or type the address by hand |
| "The computer's identity changed" | The companion got a new certificate, or another machine answers at that address. If you reinstalled the companion, forget the computer and pair again |
| "Pairing is not open" | Run `pocketos-companion pair` first; it stays open for two minutes |
| An icon has a lock | That permission is off: `pocketos-companion caps DEVICE +input.control` |
| Claude Code "Not signed in" | Run `claude auth login` on the computer |
| Codex unavailable | Run `codex login`. Its interface is experimental, so a new Codex version can break it |
| CPU temperature "Not available" | Windows gives it only to administrator programs. PocketOS does not ask for that |
| Restart does nothing | Dry run is on: `pocketos-companion dry-run off` |
| Media shows nothing | The player does not report to the system's media controls |
| The device starts in recovery | It restarted several times in a row. "Start normally" keeps everything, "Reset settings" clears settings only, "Erase everything" also removes pairings |
| Simulator: cmake or compiler not found | `pip install cmake ninja`, and the Visual Studio workload "Desktop development with C++" |
| Firmware build: ESP-IDF not found | Install ESP-IDF 5.5 in `~/esp/esp-idf`, or set `IDF_PATH` |

Logs: `pocketos-companion logs` on the computer, Settings > Diagnostics on the device.
