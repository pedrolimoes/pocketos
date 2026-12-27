"""pocketos-companion.exe: the command line."""

import sys

from pocketos_companion.launch import main

sys.exit(main(sys.argv[1:]))
