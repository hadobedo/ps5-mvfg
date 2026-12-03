#!/bin/bash
# Host check of the quality shader set (quality_ids_test.cpp) against the staged $G6_STAGE/lsfg-src (default /tmp).
# Stage first: G6_MULTIGEN=1 G6_INLINE=1 G6_LSFG_QUALITY=1 bash ../setup.sh
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
S="${G6_STAGE:-/tmp}"
grep -q "the game quality" "$S/lsfg-src"/lossless_dll.h || { echo "stage with G6_LSFG_QUALITY=1 first"; exit 1; }
g++ -std=c++20 -O1 -I"$S/lsfg-src" -I"$S/vkloader" -I"$HOME/build-328/3rdparty/vulkan/include" \
  -o "$S/quality_ids_test" "$HERE/quality_ids_test.cpp" "$S/lsfg-src"/lossless_dll.cpp "$S/lsfg-src"/lsfg_translate.cpp
"$S/quality_ids_test" "$@"
