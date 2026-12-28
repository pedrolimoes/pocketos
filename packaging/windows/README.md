# Building the Windows app

Makes one setup file from the companion's source. It publishes and signs nothing.

1. Prepare the repository's environment once:

```powershell
.venv/Scripts/python -m pip install -e "./companion[test]" -r packaging/requirements.txt
```

2. Get [Inno Setup 7](https://jrsoftware.org/isinfo.php). Install it, or unpack it into `build/tools/innosetup`:

```powershell
.\innosetup-7.1.1-x64.exe /PORTABLE=1 /VERYSILENT /CURRENTUSER /DIR="$PWD\build\tools\innosetup"
```

3. Build:

```powershell
.venv/Scripts/python scripts/build_windows_app.py
```

The result is `build/windows-app/PocketOS-Companion-Setup-<version>.exe`.

| Check | What it does |
|---|---|
| `python tests/e2e/windows_app.py` | Starts the packaged app hidden, pairs, reads this computer, quits. `--prompt` sends one tiny prompt to Claude Code and costs quota |
| `python tests/e2e/windows_installer.py` | Installs into `build/`, upgrades and uninstalls. Refuses when the app is really installed |

For a release, make the tag and the release on GitHub, then run the workflow "Release" with that tag. It builds
the installer and the Mac disk image from the tag, checks them on clean computers and attaches them. The text of
the release is replaced by [release-notes.md](../release-notes.md) with the checksums.

The package has two programs: `PocketOS Companion.exe` (window, tray icon, service) and
`pocketos-companion.exe` (command line). It leaves out the copy of Claude Code that the
agent library carries, because that is not ours to pass on; the build fails if it is found.
Licences of everything inside are in its `licenses` folder.

Inno Setup is free, and asks companies that use it commercially to buy a licence.
