# Set up PocketOS Companion on a Mac

The companion lets your PocketOS device open apps, control the Mac and use your coding
agents. It is made for macOS 12 or newer.

> **Early version.** The app passes its automated checks on a Mac, but it has only been
> tried by hand on one MacBook. [PROGRESS.md](../PROGRESS.md) says what has been verified.

## 1. Download

Get `PocketOS-Companion-<version>-arm64.dmg` from the
[releases](https://github.com/pedrolimoes/pocketos/releases). It is for Macs with Apple silicon (M1 or
newer). For a Mac with an Intel processor, [build it yourself](#build-it-yourself).

## 2. Install

1. Open the downloaded file, drag **PocketOS Companion** onto **Applications**, then eject the disk image.
2. Open it from Applications. The first time, macOS blocks it, because it is not signed by a
   developer known to Apple. If you trust it, choose **Done**, then open **System Settings**,
   **Privacy & Security**, scroll down and choose **Open Anyway**. macOS asks this once per version.

Closing the window keeps it running, with an icon in the menu bar. **Quit** (Cmd+Q) also stops
the service. To keep the service, choose **Quit, keep the service running** from the menu bar icon.

## 3. Allow what you want to use

macOS asks for each of these by itself, and all of them are optional:

| For | Allow | Where |
|---|---|---|
| Touchpad and keyboard | Accessibility | Companion, **Settings**, **Allow** |
| Screen preview | Screen Recording | Companion, **Settings**, **Allow** |
| Switching apps, Music and Spotify, restart | Automation | macOS asks at the first use |
| Finding this Mac from the device | Local Network, and incoming connections if the firewall is on | macOS asks when it is needed |
| The key that protects your pairings | Keychain | Choose **Always Allow** if it asks |

After allowing Accessibility or Screen Recording, quit the companion and open it again.

## 4. Connect your device

1. In the companion, open **Devices** and turn on local network access. Skip this for the
   simulator on the same Mac.
2. Choose **Pair a device**. It waits for two minutes.
3. On the device, open **Settings**, **Computers**, then **Add computer** (or **+**), and choose this
   Mac. If it is not in the list, choose **Enter address** and type the address shown in the
   companion's **Settings**. In the simulator the address is `127.0.0.1`.
4. Both sides show six digits. Confirm on both, but only if they are the same.

A new device can see metrics, control media and volume, open approved apps, switch apps and use
agents. Mouse and keyboard, power, clipboard, screen, files, macros and answering what agents ask
are off until you turn them on for that device in **Devices**.

## 5. Coding agents (optional)

The companion uses the Claude Code and Codex you have installed, with your own sign-in. Sign in
once in Terminal, then look under **Agents**:

```sh
claude auth login
```

```sh
codex login
```

It finds them through the search path of your Terminal. If you install one later, quit the
companion and open it again.

## Start at sign-in

Turn **Start when I sign in** on or off in **Settings**. The companion then starts hidden. You can
also turn it off in **System Settings**, **General**, **Login Items**; the companion cannot see
that and still shows it as on.

## Update

Quit the companion, get the new version, and drag the new app over the old one. Devices and settings stay.
Without a paid Apple signature macOS sees every build as a new app, so it asks for the Keychain
again, and Accessibility and Screen Recording have to be allowed again: remove the old entry from
the list with **−** first.

## Build it yourself

It takes a few minutes and installs what it needs inside the project's folder only. An app you
built yourself opens without a warning.

1. Install [Python 3.13](https://www.python.org/downloads/macos/) from python.org. The Python
   that comes with Xcode is too old.
2. Open **Terminal** and get Apple's command line tools, if you do not have them:

```sh
xcode-select --install
```

3. Get PocketOS, then build and check the app:

```sh
git clone https://github.com/pedrolimoes/pocketos.git ~/pocketos
```

```sh
sh ~/pocketos/packaging/macos/build.sh
```

macOS may ask whether Terminal may control "System Events". The check works with either answer.
At the end a window opens with the app in it.

## Uninstall

1. Turn off **Start when I sign in**, then quit the companion.
2. Move **PocketOS Companion** from Applications to the Trash.
3. To remove your settings and pairings too, delete `~/Library/Application Support/PocketOS`, and
   `PocketOS Companion` in **Keychain Access**.

## Problems

| Problem | What to do |
|---|---|
| "The service is not running" | Choose **Start service**. If you refused the Keychain question, it asks again; choose **Always Allow**. Otherwise see `~/Library/Application Support/PocketOS/logs/companion.log` |
| The pointer does not move although it is allowed | The entry may belong to an older build. Remove it with **−**, choose **Allow** again, then quit and open the companion |
| The lock button only turns the screen off | In **System Settings**, **Lock Screen**, require the password immediately |
| No covers, and only some players | macOS offers no interface for this. Only Music and Spotify work |

More: [TROUBLESHOOTING.md](TROUBLESHOOTING.md).
