#!/bin/bash
# Host test of the pause and map menus' frame rate (native/m3b3/menu_fps.h).
#   bash native/m3b3/tests/run_menu_fps_test.sh
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CC=${CC:-cc}
B=$(mktemp -d); trap 'rm -rf "$B"' EXIT
"$CC" -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -o "$B/menu_fps_test" "$HERE/menu_fps_test.c"
"$B/menu_fps_test"
