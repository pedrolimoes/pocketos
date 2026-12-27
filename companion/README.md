# PocketOS Companion

The service that lets a paired PocketOS device control this computer and its coding
agents. The wire format is in [`../protocol/PROTOCOL.md`](../protocol/PROTOCOL.md).

The easy way is the app: [Windows](../docs/SETUP_WINDOWS.md), [Mac](../docs/SETUP_MAC.md). What follows
is for running it from source.

## Install

Python 3.12 or newer, from the repository's root:

    python -m venv .venv
    .venv/Scripts/python -m pip install -e "./companion[test]"     # Windows
    .venv/bin/python -m pip install -e "./companion[test]"         # macOS

Agents are optional. The companion uses the `claude` and `codex` programs you already
have, with your own sign-in (`claude auth login`, `codex login`).

## Run

    pocketos-companion run        # the service, in this terminal
    pocketos-companion gui        # window and tray icon; also starts the service
    pocketos-companion status
    pocketos-companion stop

Nothing starts when you sign in unless you turn it on, in the window's settings or with
`pocketos-companion autostart on`. `pocketos-companion quit` stops the service and closes the
window. In the Mac app this program is
`/Applications/PocketOS Companion.app/Contents/MacOS/pocketos-companion`.

## Pair a device

1. `pocketos-companion pair`, or "Pair a device" in the window. Pairing stays open for 120 seconds.
2. On the device, choose this computer. Both sides show a six-digit code.
3. Compare the codes. Confirm on both sides only if they are the same.

Scripts can use `pair --open` and later `pair --approve CODE`. The code read from the
device has to be named, so an approval is never blind, and a wrong code is refused.

A new device may read metrics, control media and volume, launch approved apps and use
agents. Everything else is off until you allow it:

    pocketos-companion devices
    pocketos-companion caps DEVICE                       # show
    pocketos-companion caps DEVICE +input.control -agent.use
    pocketos-companion revoke DEVICE

`DEVICE` can be the first characters of its id. Changes apply at once, also to a device
that is connected.

## Configure

    pocketos-companion projects add PATH      # agents only run in these folders
    pocketos-companion roots add PATH         # a device can only read these folders
    pocketos-companion apps add NAME PROGRAM [ARGS ...]
    pocketos-companion agents off codex
    pocketos-companion dry-run on             # confirm power actions without doing them
    pocketos-companion lan on                 # accept devices on the local network
    pocketos-companion logs
    pocketos-companion background PICTURE                # for the device; or --remove

The folder is `%APPDATA%\PocketOS` on Windows and `~/Library/Application Support/PocketOS`
on macOS. `--config-dir` or `POCKETOS_CONFIG_DIR` choose another one. `config.json` can be
edited while the service is stopped. Macros are only defined there:

    "macros": [{
      "id": "focus", "name": "Focus", "icon": "zap", "color": "#ff8a1e",
      "steps": [
        {"launch": "vscode"}, {"delay": 1500}, {"key": "p", "mods": ["ctrl"]},
        {"text": "notes"}, {"media": "pause"}, {"volume": 20}
      ]
    }]

`launch` takes the id of an app in the same file.

## Security

- **Reach.** Listens on 127.0.0.1 until `lan on`. Even then, addresses that are not private
  are dropped before TLS. The companion never changes the firewall.
- **Link.** TLS 1.2 or newer with a self-signed P-256 certificate, pinned by the device when
  pairing. The six-digit code covers both identities, so someone in the middle causes
  different codes. Afterwards each side proves that it knows the shared secret. Repeated
  failures lock an address out for a while.
- **Rights.** Every call is checked against the device's current rights. Devices name apps,
  macros and projects by id and can never send a command line or a path to run.
- **Files.** Read only, and confined to approved folders after links are resolved.
- **Agents.** Run only in approved projects and always with approval requests on. Claude uses
  its default permission mode, with your own allow and deny rules. Codex always uses
  `on-request` approvals or stricter, even when your own Codex configuration says `never`, and
  never full access. In a folder you have not trusted in Codex itself it can only read, and asks
  before every change; the companion never marks a folder as trusted for you. An unanswered request is denied after five minutes.
  An approval shows everything it allows: the whole command or change, every path and every
  option. A detail that is too long starts with how much is cut. Kinds of requests that the
  device cannot show are refused.
- **At rest.** Device secrets and the TLS key are encrypted with AES-GCM. The master key is in the
  system's keyring, under service `PocketOS Companion` and user `master-key`. Another
  configuration folder gets its own entry, `PocketOS Companion (<hash>)`. Without a keyring, or
  with `POCKETOS_KEYRING_SERVICE=off`, the key is in the file `master.key`, readable only by you.
- **Administration.** The command line and window use a second port on 127.0.0.1 with a random
  token from `admin.json`, readable only by you and new at every start.
- **Audit log.** `logs/` records pairing, failures, denied calls, launches, power, agent runs and
  approvals. Prompts appear only as a length. Typed text, clipboard contents and secrets never do.

Programs running under your account can read what you can, so the companion does not protect
against them.

## Platforms

| | Windows 11 | macOS |
|---|---|---|
| Status | Run and tested | **Implemented, never run on a Mac** |
| App | Installer, icon next to the clock | Disk image, menu bar icon |
| Start at sign-in | The user's Run key | A launch agent in `~/Library/LaunchAgents` |
| Pointer and keys | SendInput; not into elevated windows | Quartz; needs Accessibility |
| Volume | Core Audio | AppleScript |
| Media | Any player, with timeline and cover | Spotify and Music only, no cover |
| Windows | Titles and focus | One entry per app; needs Automation |
| Screenshot | Pillow | `screencapture`; needs Screen Recording |
| Power | Lock, sleep, restart, shut down | The same; lock depends on "require password immediately" |
| GPU | NVIDIA load and temperature | Load from `ioreg`, no temperature |
| CPU temperature | Not available without administrator rights or a driver | Not available |

A metric or feature that is missing is reported as unsupported with a reason, never as a
made-up value. Codex support is experimental, like the `codex app-server` it uses.

`python -m pocketos_companion_macos` prints what works on a Mac, as a first check.

## Tests

    python -m pytest tests/companion

These use a fake desktop and fake agents over real TLS on 127.0.0.1. More, on request:

| Command | What it does |
|---|---|
| `-m real_cli` | The installed `claude` with a scripted model on localhost. No account or quota. |
| `-m real_agent` | Tiny prompts to the signed-in agents. Costs quota. |
| `POCKETOS_LIVE_DESKTOP=1 ... -m desktop` | Moves the pointer, takes the focus and changes the volume, then undoes it. Not while someone uses the computer. |

Without a device, the reference client pairs and calls methods:

    python -m pocketos_companion.testclient --state client.json pair
    python -m pocketos_companion.testclient --state client.json call monitor.get
