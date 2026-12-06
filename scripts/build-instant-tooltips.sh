#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
read -r -a flags <<< "$(pkg-config --cflags --libs glib-2.0)"
cc -shared -fPIC -O2 -Wall -Wextra -Werror \
  "$root/cffi/instant-tooltips.c" -o "$root/cffi/instant-tooltips.so.new" "${flags[@]}"
mv "$root/cffi/instant-tooltips.so.new" "$root/cffi/instant-tooltips.so"
