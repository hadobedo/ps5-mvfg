#!/bin/bash
# Host test of cave.inc (v0.7): the launch's layout, libc.prx's tail, the claim, other mods' reservations, the eboot
# padding layout - for the 40->120 payload and the 30->60 one (ONE_60: main's layout always).
#   bash native/one/tests/run_cave_inc_test.sh
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CC=${CC:-cc}
B=$(mktemp -d); trap 'rm -rf "$B"' EXIT
for v60 in 0 1; do
  "$CC" -std=c11 -O1 -g -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined -DONE_60=$v60 \
    -o "$B/cave_inc_test" "$HERE/cave_inc_test.c"
  "$B/cave_inc_test"
done
