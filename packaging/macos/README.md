# Building the Mac app

Makes one disk image from the companion's source. It publishes nothing.
The workflow "Release" uses it for the download, see [the Windows notes](../windows/README.md).

```sh
sh packaging/macos/build.sh
```

It needs a Mac, Apple's command line tools and Python 3.12 or newer from python.org (Tk 8.6).
These are its steps, if you prefer them one by one:

```sh
.venv/bin/python -m pip install -e "./companion[test]" -r packaging/requirements.txt
```

```sh
.venv/bin/python scripts/build_mac_app.py
```

```sh
.venv/bin/python tests/e2e/mac_app.py
```

The result is `build/mac-app/PocketOS-Companion-<version>-<processor>.dmg`. It only runs on the
kind of processor it was built on.

The app holds two programs in `Contents/MacOS`: `PocketOS Companion` is the window and the menu bar
icon, `pocketos-companion` is the service and the command line. The service is the second one
because the first gets an icon in the Dock.

**Signature.** The app has an "ad hoc" signature, which only shows that it was not changed.
Opening it on other Macs without a warning needs a paid Apple Developer account, signing and
notarization. That is not set up.

The copy of Claude Code that the agent library carries is left out, because it is not ours to pass
on; the build fails if it is found. Licences of everything inside are in the app's
`Contents/Resources/licenses`.
