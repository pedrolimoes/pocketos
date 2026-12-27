# Set up PocketOS Companion on Windows

The companion lets your PocketOS device open apps, control the computer and use your
coding agents. It needs Windows 10 (version 1809) or 11, 64-bit. It does not need Python
or administrator rights.

![The companion window](screenshots/companion-window.png)

## 1. Install

1. Get `PocketOS-Companion-Setup-<version>.exe` from the [releases](https://github.com/pedrolimoes/pocketos/releases), or
   [build it yourself](../packaging/windows/README.md).
2. Open it. Windows may say "Windows protected your PC", because the file is not signed.
   If you built it or trust where it came from, choose **More info**, then **Run anyway**.
3. Two boxes are optional and off: start at sign-in, and a desktop shortcut.

The app is installed for your account only. Find it in the Start menu as
**PocketOS Companion**. Closing its window keeps it running, with an icon next to the clock.

## 2. Let your device reach the computer

Skip this for the simulator on the same computer.

1. In the companion, open **Devices** and choose **Turn on** next to "Local network access is off".
2. If Windows Firewall asks, allow **private networks** only. This can need an administrator.
3. Connect the device to the same network. A guest Wi-Fi often keeps devices apart.

## 3. Pair

1. In the companion, choose **Devices**, then **Pair a device**. It waits for two minutes.
2. On the device, open **Settings**, **Computers**, then **Add computer** (or **+**), and choose this computer.
   If it is not in the list, choose **Enter address** and type the address shown in the
   companion's **Settings**. In the simulator the address is `127.0.0.1`.
3. Both sides show six digits. Confirm on both, but only if they are the same.

## 4. Choose what the device may do

A new device can see system metrics, control media and volume, open approved apps, switch
windows and use agents. The rest is off until you turn it on for that device in
**Devices**: mouse and keyboard, power, clipboard, screen, files, macros and answering what
agents ask.

- **Apps:** the device can only open apps listed under **Apps**. Add one, or use **Find installed apps**.
- **Projects:** agents only work in folders you add under **Projects**.
- **Power:** to try the power buttons safely, turn on **Simulate power actions** in **Settings** first.

## 5. Your own background (optional)

1. In the companion, open **Settings** and choose **Choose picture** under "Device background".
2. On the device, open **Settings**, **Appearance**, **Picture**, and choose **Get picture**.

The device keeps its copy, so it also works away from the computer. It gets only this
picture, cropped for its screen, without the file's name, place or camera data. For a
background without a picture, choose **Colors** on the same page of the device.

## 6. Coding agents (optional)

The companion uses the Claude Code and Codex you have installed, with your own sign-in.
Sign in once in a terminal, then look under **Agents**:

```powershell
claude auth login
```

```powershell
codex login
```

## Start at sign-in

Turn **Start when I sign in** on or off in **Settings**. The companion then starts hidden.
If it says "Turned off in Windows", allow it in Windows Settings, **Apps**, **Startup**.

## Update

Run the newer setup file. It closes the companion, replaces it, and keeps your devices and settings, including start at sign-in.

## Uninstall

Windows Settings, **Apps**, **Installed apps**, **PocketOS Companion**, **Uninstall**. Your
settings stay in case you install it again. To remove them too:

1. Delete the folder `%APPDATA%\PocketOS`.
2. Open **Credential Manager**, **Windows Credentials**, and remove `PocketOS Companion`.

Deleting them removes every pairing, so each device has to be paired again.

## Problems

| Problem | What to do |
|---|---|
| "The service is not running" | Choose **Start service**. If that does not help, see `%APPDATA%\PocketOS\logs\companion.log` |
| The device does not find the computer | Check step 2. In Windows Security, **Firewall**, **Allow an app**, PocketOS Companion needs **Private** |
| The mouse does nothing in one window | That program runs as administrator. Windows does not let the companion control it |
| Setup says the companion is still running | Right-click its icon next to the clock, choose **Stop service and quit**, and try again |

More: [TROUBLESHOOTING.md](TROUBLESHOOTING.md).
