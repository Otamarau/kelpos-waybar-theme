#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
cc -shared -fPIC -O2 -Wall -Wextra -Werror module.c -o spotify.so.new $(pkg-config --cflags --libs gtk+-3.0 gtk-layer-shell-0 json-glib-1.0 gio-unix-2.0)
mv spotify.so.new spotify.so
# Waybar does not dlclose CFFI modules on reload. A new pathname is needed
# for dlopen to pick up a changed binary in the same running process.
/usr/bin/python3 - <<'PY'
import hashlib
from pathlib import Path
import re
import shutil

binary = Path('spotify.so')
digest = hashlib.sha256(binary.read_bytes()).hexdigest()[:16]
versioned = binary.with_name(f'spotify-{digest}.so')
if not versioned.exists():
    shutil.copy2(binary, versioned)
config = Path('../config.jsonc')
text, count = re.subn(
    r'("cffi/spotify"\s*:\s*\{\s*"module_path"\s*:\s*)"[^"]+"',
    lambda match: match[1] + '"' + str(versioned.resolve()) + '"',
    config.read_text(),
)
if count != 1:
    raise SystemExit('Expected exactly one Spotify module configuration')
config.write_text(text)
print(f'Waybar will load {versioned.name}')
PY
