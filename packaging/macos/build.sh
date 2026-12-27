#!/bin/sh
# Builds and checks the Mac app in one step:  sh packaging/macos/build.sh
# Installs what it needs into the repository's .venv only. Publishes nothing.
set -eu
cd "$(dirname "$0")/../.."
if [ "$(uname)" != Darwin ]; then
    echo "This builds a Mac app and runs on a Mac only." >&2
    exit 1
fi

python=""
for version in 3.13 3.12 3.14; do
    for candidate in "/Library/Frameworks/Python.framework/Versions/$version/bin/python$version" "python$version"; do
        if [ -z "$python" ] && "$candidate" -c 'import tkinter; assert tkinter.TkVersion == 8.6' 2>/dev/null; then
            python=$candidate
        fi
    done
done
if [ -z "$python" ]; then
    echo "Python 3.12 or newer with Tk 8.6 was not found. Install it from https://www.python.org/downloads/macos/" >&2
    exit 1
fi

[ -x .venv/bin/python ] || "$python" -m venv .venv
.venv/bin/python -m pip install --quiet --disable-pip-version-check -e "./companion[test]" -r packaging/requirements.txt
.venv/bin/python scripts/build_mac_app.py
.venv/bin/python tests/e2e/mac_app.py
open build/mac-app/*.dmg
