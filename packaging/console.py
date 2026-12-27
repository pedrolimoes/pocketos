"""pocketos-companion: the command line. On macOS also the service."""

import sys

from pocketos_companion.launch import main

sys.exit(main(sys.argv[1:]))
