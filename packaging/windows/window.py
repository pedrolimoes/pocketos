"""PocketOS Companion.exe: the window by default, or any command, without a console."""

import sys

from pocketos_companion.launch import main

sys.exit(main(sys.argv[1:] or ["gui"]))
