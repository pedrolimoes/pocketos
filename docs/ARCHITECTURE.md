# Architecture

```
        PocketOS device or simulator                       Your computer
 +-------------------------------------+        +-------------------------------+
 | apps/    Agent Hub, PC Connect, ... |        | companion service (Python)    |
 | ui/      widgets, shell, overlays   |  TLS   |  session  > capability check  |
 | core/    events, settings, link --- | <----> |  agents   > claude, codex     |
 | hardware/ Hal interface             | pinned |  platform > Windows, macOS    |
 +---------+---------------+-----------+  cert  |  monitor, media, files        |
           | hal_sim (SDL2)| hal_esp32 |        +-------------------------------+
```

The simulator and the firmware compile the same `core`, `ui` and `apps` sources.
Only the `Hal` implementation differs, so a screen that works in the simulator is
the screen that runs on the board. The simulator shows `SIM` in the status bar,
and its battery, Wi-Fi and memory values are labelled as simulated.

## Decisions

| Decision | Reason |
|---|---|
| LVGL 9.5 for both targets | Real embedded renderer; no browser, no second UI |
| C++17 without exceptions or RTTI | Smaller firmware, predictable failure paths |
| One UI thread owns all state | No locks in apps. Other threads hand over work with `ui_post` |
| Agent runs live in the companion | A lost Wi-Fi link does not stop or lose a run; the device replays events it missed |
| Agents through their documented interfaces | Claude through the Agent SDK, Codex through `codex app-server`. No terminal scraping |
| Numeric comparison pairing | No password to type on a small screen; detects a machine in the middle |
| Ids, never commands, on the wire | The device cannot ask for a program or path the user did not configure |
| No per-app sandbox | The chip cannot isolate native code, so downloadable native apps are not offered |
| Binary images as RGB565 | The computer scales and converts, the device only copies |

## Threads on the device

| Thread | Work |
|---|---|
| UI | LVGL, input, all app code, event bus |
| Link | TLS connection, reconnect with growing delays up to 30 s |
| Worker | `run_background`: file and flash work |

`ui_post` queues are drained once per UI loop. Nothing in the UI thread waits for
the network; every request has a timeout and reports `offline` as an error.

## Memory on the ESP32-S3

LVGL objects and large buffers go to PSRAM; display transfer buffers stay in
internal DMA memory. Screens are destroyed when left, so memory is bounded by the
deepest navigation path. Logs, notifications, agent output and image transfers
all have fixed upper limits.

## Storage

| Partition | Size | Use |
|---|---|---|
| nvs | 64 KB | Settings and pairing secrets |
| ota_0, ota_1 | 5 MB each | Two firmware slots with automatic rollback |
| storage | 4 MB LittleFS | Notes, high scores, history |
| coredump | 128 KB | Last crash |

Exact numbers: [partitions.csv](../firmware/partitions.csv).

## Life of a prompt

1. The device sends `agent.start` with a project **id** and the text.
2. The companion checks `agent.use`, the rate limit and the project list.
3. The adapter starts the user's own CLI in that folder, with the user's own
   permission rules.
4. Output becomes numbered events. The device shows them and remembers the last number.
5. When the agent asks for permission, the device or the computer answers. No
   answer within five minutes means no.
6. After a lost link the device calls `agent.attach` with that number and
   receives what it missed.

The protocol is described in [PROTOCOL.md](../protocol/PROTOCOL.md).

## Sources for the agent interfaces

- Claude Code: [Agent SDK overview](https://code.claude.com/docs/en/agent-sdk/overview.md),
  [Python reference](https://code.claude.com/docs/en/agent-sdk/python.md)
- Codex: [app-server](https://developers.openai.com/codex/app-server), marked experimental
